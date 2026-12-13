/* Sensor DATA and the root's bookkeeping.
 *
 * Each registered node (member, router or cluster head) sends DATA once per
 * second with sample numbers 1, 2, 3, ... Everyone passes it to their own
 * parent, so it always reaches the root, whatever cluster it started in.
 * The root checks the number: a jump forward means samples went missing, and
 * it says so. Network 1 boards are counted in the root's address table; boards
 * in other clusters in a second table the root fills from their DATA.
 */

#include "node_internal.h"

#include <errno.h>
#include <string.h>

/* ---------- Registered node ---------- */

void data_tick(struct node *node)
{
    if (node->now_ms < node->next_data_ms) {
        return;
    }
    struct message data = new_message(node, MESSAGE_DATA);
    data.sequence = node->data_sequence++;
    data.value = data.sequence; /* Test sensor: the value is the sample number. */
    node->next_data_ms = node->now_ms + NODE_DATA_MS;
    (void)send_message(node, &data, node->parent);
}

/* ---------- Root ---------- */

static void count_sample(struct node *node, struct address_record *record,
                         const struct message *message)
{
    /* Unsigned 16-bit difference, so 65535 -> 0 wraps correctly. */
    uint16_t ahead = (uint16_t)(message->sequence - record->expected_sequence);

    if (ahead >= 0x8000u) {
        node_log(node, "DATA_OLD address=%u:%u seq=%u (duplicate or late)",
                 record->address >> 8, record->address & 0xffu,
                 (unsigned int)message->sequence);
        return;
    }
    if (ahead != 0) {
        record->missing += ahead;
        node_log(node, "MISSING address=%u:%u first_seq=%u count=%u",
                 record->address >> 8, record->address & 0xffu,
                 (unsigned int)record->expected_sequence, (unsigned int)ahead);
    }
    record->expected_sequence = (uint16_t)(message->sequence + 1u);
    record->received++;
    node_log(node, "DATA_ROOT address=%u:%u seq=%u value=%u received=%u missing=%u "
             "uid=%016llx session=%u txn=%u",
             record->address >> 8, record->address & 0xffu,
             (unsigned int)message->sequence, (unsigned int)message->value,
             (unsigned int)record->received, (unsigned int)record->missing,
             (unsigned long long)record->uid, (unsigned int)record->session,
             (unsigned int)record->transaction);
}

static void release_silent(struct node *node, struct address_record *record)
{
    node_log(node, "RELEASE address=%u:%u state=ACTIVE uid=%016llx received=%u missing=%u",
             record->address >> 8, record->address & 0xffu,
             (unsigned long long)record->uid,
             (unsigned int)record->received, (unsigned int)record->missing);
    address_release(record);
}

/* Cluster heads: free the address of any ACTIVE member that has been silent
 * too long. The root also forgets silent boards in other clusters.
 */
void clusterhead_data_tick(struct node *node)
{
    for (size_t i = 0; i < ADDRESS_CAPACITY; i++) {
        struct address_record *record = &node->pool.records[i];
        if (record->state == ADDRESS_ACTIVE && node->now_ms >= record->deadline_ms) {
            release_silent(node, record);
        }
    }
    if (node->role != ROLE_ROOT) {
        return;
    }
    for (size_t i = 0; i < NODE_REMOTE_CAPACITY; i++) {
        struct address_record *record = &node->remote[i];
        if (record->state == ADDRESS_ACTIVE && node->now_ms >= record->deadline_ms) {
            release_silent(node, record);
        }
    }
}

/* Root: the record it counts DATA in for a board in another cluster. That
 * board's cluster head gave it its address, so the root learns who owns it
 * from the DATA itself. A new owner of the address starts a fresh record.
 */
static struct address_record *remote_record(struct node *node, const struct message *message)
{
    struct address_record *slot = NULL;

    for (size_t i = 0; i < NODE_REMOTE_CAPACITY; i++) {
        struct address_record *record = &node->remote[i];
        if (record->state != ADDRESS_FREE && record->address == message->source) {
            if (address_owned_by(record, message)) {
                return record;
            }
            slot = record; /* Address now belongs to another board or boot. */
            break;
        }
        if (record->state == ADDRESS_FREE && slot == NULL) {
            slot = record;
        }
    }
    if (slot == NULL) {
        return NULL;
    }
    memset(slot, 0, sizeof(*slot));
    slot->state = ADDRESS_ACTIVE;
    slot->address = message->source;
    slot->uid = message->uid;
    slot->session = message->session;
    slot->transaction = message->transaction;
    slot->expected_sequence = 1; /* Every board starts at sample 1 after joining. */
    node_log(node, "REMOTE_NODE address=%u:%u network=%u uid=%016llx",
             message->source >> 8, message->source & 0xffu,
             (unsigned int)ADDRESS_NETWORK(message->source), (unsigned long long)message->uid);
    return slot;
}

static const char *tree_role(const struct node *node, const struct address_record *record)
{
    if (ADDRESS_NODE(record->address) == CLUSTERHEAD_NODE) {
        return "CLUSTERHEAD";
    }
    for (size_t i = 0; i < NODE_NETWORK_CAPACITY; i++) {
        if (node->networks[i].state != ADDRESS_FREE && node->networks[i].router == record->address) {
            return "ROUTER";
        }
    }
    return "MEMBER";
}

static void print_tree_line(struct node *node, const struct address_record *record)
{
    uint64_t quiet = record->state == ADDRESS_ACTIVE
                         ? NODE_ACTIVE_TIMEOUT_MS - (record->deadline_ms - node->now_ms) : 0;
    node_log(node, "TREE address=%u:%u parent=%u:%u hop=%u state=%s uid=%016llx "
             "received=%u missing=%u quiet_ms=%u network=%u role=%s",
             record->address >> 8, record->address & 0xffu,
             record->parent >> 8, record->parent & 0xffu, (unsigned int)record->hop,
             record->state == ADDRESS_ACTIVE ? "ACTIVE" : "PENDING",
             (unsigned long long)record->uid, (unsigned int)record->received,
             (unsigned int)record->missing, (unsigned int)quiet,
             (unsigned int)ADDRESS_NETWORK(record->address), tree_role(node, record));
}

/* Every few seconds print a summary, one NETWORK line per cluster, and one
 * TREE line per board (network 1 and every other cluster), so the logs
 * always show the whole tree as the root sees it.
 */
void root_status_tick(struct node *node)
{
    unsigned int active = 0;
    unsigned int pending = 0;
    unsigned int remote = 0;
    unsigned int networks = 1; /* Network 1 is the root's own. */

    if (node->now_ms < node->next_status_ms) {
        return;
    }
    node->next_status_ms = node->now_ms + NODE_ROOT_STATUS_MS;
    for (size_t i = 0; i < ADDRESS_CAPACITY; i++) {
        struct address_record *record = &node->pool.records[i];
        if (record->state == ADDRESS_ACTIVE) {
            active++;
        } else if (record->state == ADDRESS_PENDING) {
            pending++;
        }
    }
    for (size_t i = 0; i < NODE_REMOTE_CAPACITY; i++) {
        remote += node->remote[i].state != ADDRESS_FREE;
    }
    for (size_t i = 0; i < NODE_NETWORK_CAPACITY; i++) {
        networks += node->networks[i].state != ADDRESS_FREE;
    }
    node_log(node, "ROOT_STATUS active_nodes=%u pending_joins=%u assigned_addresses=%u "
             "free_addresses=%u member_limit=%u networks=%u other_cluster_nodes=%u "
             "uid=%016llx session=%u",
             active, pending, active + pending,
             (unsigned int)ADDRESS_CAPACITY - active - pending,
             (unsigned int)NODE_CLUSTER_MAX_MEMBERS, networks, remote,
             (unsigned long long)node->uid, (unsigned int)node->session);
    for (size_t i = 0; i < NODE_NETWORK_CAPACITY; i++) {
        const struct network_record *record = &node->networks[i];
        if (record->state == ADDRESS_FREE) {
            continue;
        }
        node_log(node, "NETWORK id=%u clusterhead=%u:%u router=%u:%u hop=%u state=%s uid=%016llx",
                 (unsigned int)record->network, (unsigned int)record->network,
                 (unsigned int)CLUSTERHEAD_NODE, record->router >> 8, record->router & 0xffu,
                 (unsigned int)record->hop,
                 record->state == ADDRESS_ACTIVE ? "ACTIVE" : "PENDING",
                 (unsigned long long)record->uid);
    }
    for (size_t i = 0; i < ADDRESS_CAPACITY; i++) {
        if (node->pool.records[i].state != ADDRESS_FREE) {
            print_tree_line(node, &node->pool.records[i]);
        }
    }
    for (size_t i = 0; i < NODE_REMOTE_CAPACITY; i++) {
        if (node->remote[i].state != ADDRESS_FREE) {
            print_tree_line(node, &node->remote[i]);
        }
    }
}

/* ---------- Message handler (relay and root) ---------- */

/* Root, network 1: the member must own its address in our pool. */
static int root_member_data(struct node *node, const struct message *message)
{
    struct address_record *record = address_find(&node->pool, message->source);
    if (!address_owned_by(record, message)) {
        return -ESTALE; /* Not the board that currently owns this address. */
    }
    if (record->state == ADDRESS_PENDING) {
        /* The JOIN_ACK was lost but the node is clearly registered. */
        record->state = ADDRESS_ACTIVE;
        node_log(node, "ACTIVE address=%u:%u parent=%u:%u hop=%u uid=%016llx (by DATA)",
                 record->address >> 8, record->address & 0xffu,
                 record->parent >> 8, record->parent & 0xffu,
                 (unsigned int)record->hop, (unsigned long long)record->uid);
    }
    record->deadline_ms = node->now_ms + NODE_ACTIVE_TIMEOUT_MS;
    count_sample(node, record, message);
    return 0;
}

/* Root, other networks: the network ID must be live; then count the sample. */
static int root_remote_data(struct node *node, const struct message *message)
{
    if (network_heard(node, message) != 0) {
        return -ESTALE; /* Network ID not given out, or an old cluster head. */
    }
    struct address_record *record = remote_record(node, message);
    if (record == NULL) {
        node_log(node, "DROP remote_table_full address=%u:%u",
                 message->source >> 8, message->source & 0xffu);
        return -ENOSPC;
    }
    record->parent = message->parent;
    record->hop = message->hop;
    record->deadline_ms = node->now_ms + NODE_ACTIVE_TIMEOUT_MS;
    count_sample(node, record, message);
    return 0;
}

/* A cluster head passing on its own member's DATA keeps that member's address
 * alive (members are always its direct children).
 */
static void clusterhead_member_heard(struct node *node, const struct message *message)
{
    struct address_record *record = address_find(&node->pool, message->source);
    if (!address_owned_by(record, message)) {
        return;
    }
    if (record->state == ADDRESS_PENDING) {
        record->state = ADDRESS_ACTIVE;
        node_log(node, "ACTIVE address=%u:%u parent=%u:%u hop=%u uid=%016llx (by DATA)",
                 record->address >> 8, record->address & 0xffu,
                 record->parent >> 8, record->parent & 0xffu,
                 (unsigned int)record->hop, (unsigned long long)record->uid);
    }
    record->deadline_ms = node->now_ms + NODE_ACTIVE_TIMEOUT_MS;
}

int on_data(struct node *node, const struct message *message, const struct node_rx *rx)
{
    if (!is_registered(node) || message->destination != ROOT_ADDRESS ||
        !message_node_address_valid(message->source)) {
        return -EINVAL;
    }
    if (node->role != ROLE_ROOT) {
        if (is_clusterhead(node)) {
            clusterhead_member_heard(node, message);
        }
        if (ADDRESS_NODE(message->source) == CLUSTERHEAD_NODE && came_from(rx, message->source)) {
            clusterhead_confirmed(node, message); /* In case its JOIN_ACK was lost. */
        }
        if (node->repairing) {
            return -ENETUNREACH; /* No parent until the repair finds one. */
        }
        return forward_message(node, message, node->parent);
    }
    if (ADDRESS_NETWORK(message->source) == ROOT_NETWORK) {
        return root_member_data(node, message);
    }
    return root_remote_data(node, message);
}
