/* New clusters: NETID_REQ -> NETID_RESP.
 *
 * A board X picked an ordinary member R (not a cluster head) as its parent.
 * R cannot give addresses, so it asks the root for a new network ID:
 *
 *   X (joining)        R (member)                 relays          root
 *   JOIN_REQ --------> remember "X is my child"
 *                      NETID_REQ ----------------> remember child -> reserve network N
 *                      NETID_RESP <--------------- follow route  <- (resend every 1 s)
 *                      "N via X"                   "N via child"
 *   JOIN_RESP <------- assigned N:254
 *   becomes CLUSTERHEAD of network N
 *   JOIN_ACK --------> becomes ROUTER, forward ---> forward ------> network N ACTIVE
 *
 * From then on X gives N:1 .. N:253 to boards that join it, exactly as the root
 * does for network 1. Upward traffic (DATA, ACKs) always goes to the parent,
 * so only the root needs to know about networks: it keeps one record per
 * network ID, keyed by the cluster head's uid.
 *
 * The NETID packets carry the joiner's uid, session and transaction, so every
 * retry of X's JOIN_REQ produces the same NETID_REQ, and the root answers a
 * duplicate with the same network ID instead of a new one.
 */

#include "node_internal.h"

#include <errno.h>
#include <string.h>

/* Network ID n lives in networks[n - 2]; network 1 is the root's own. */
#define FIRST_NETWORK 2

/* ---------- Routing table: which neighbor leads to network N ---------- */

static void remember_network_route(struct node *node, uint8_t network, uint16_t next_hop)
{
    struct network_route *slot = NULL;

    for (size_t i = 0; i < NODE_NETWORK_ROUTE_CAPACITY; i++) {
        struct network_route *route = &node->network_routes[i];
        if (route->used && route->network == network) {
            slot = route;
            break;
        }
        if (!route->used && slot == NULL) {
            slot = route;
        }
    }
    if (slot == NULL) {
        node_log(node, "DROP network_route_table_full network=%u", (unsigned int)network);
        return;
    }
    if (!slot->used || slot->next_hop != next_hop) {
        node_log(node, "NETWORK_ROUTE network=%u via=%u:%u", (unsigned int)network,
                 next_hop >> 8, next_hop & 0xffu);
    }
    slot->used = true;
    slot->network = network;
    slot->next_hop = next_hop;
}

/* ---------- Router side (an ordinary member that got a JOIN_REQ) ---------- */

/* Called by on_join_request() when we are not a cluster head. */
int start_new_cluster(struct node *node, const struct message *join_request,
                      const struct node_rx *rx)
{
    struct message request = *join_request;

    if (!remember_route(node, join_request, BROADCAST_ADDRESS)) {
        node_log(node, "DROP route_table_full");
        return -ENOSPC;
    }
    /* Kept for the JOIN_RESP we send the joiner later. */
    find_route(node, join_request)->request_rssi =
        rx->rssi_available ? rx->rssi : MESSAGE_RSSI_NONE;
    request.type = MESSAGE_NETID_REQ;
    request.source = node->address;      /* The future router (the new head's parent). */
    request.destination = ROOT_ADDRESS;
    request.ttl = MESSAGE_MAX_TTL;
    /* hop, sequence, uid, session, transaction stay the joiner's. */
    node_log(node, "NETID_REQUEST joiner_uid=%016llx router=%u:%u hop=%u txn=%u",
             (unsigned long long)request.uid, node->address >> 8, node->address & 0xffu,
             (unsigned int)request.hop, (unsigned int)request.transaction);
    return send_message(node, &request, node->parent);
}

/* The root gave us network N for our joining child: tell the child. */
static int finish_new_cluster(struct node *node, const struct message *message)
{
    struct join_route *route = find_route(node, message);

    if (route == NULL || route->next_hop != BROADCAST_ADDRESS) {
        return -ENOENT; /* Not a joiner of ours (or the route expired). */
    }
    if (message->status != MESSAGE_OK) {
        node_log(node, "NETID_REFUSED status=%u joiner_uid=%016llx",
                 (unsigned int)message->status, (unsigned long long)message->uid);
        return send_join_failure(node, message, BROADCAST_ADDRESS,
                                 (enum message_status)message->status);
    }
    uint8_t network = ADDRESS_NETWORK(message->assigned);
    if (ADDRESS_NODE(message->assigned) != CLUSTERHEAD_NODE || network < FIRST_NETWORK ||
        network == ADDRESS_NETWORK(node->address)) {
        return -EINVAL;
    }
    node_log(node, "NETID_RECEIVED network=%u clusterhead=%u:%u joiner_uid=%016llx",
             (unsigned int)network, message->assigned >> 8, message->assigned & 0xffu,
             (unsigned long long)message->uid);
    remember_network_route(node, network, message->assigned); /* Its head is our child. */

    struct message response = new_message(node, MESSAGE_JOIN_RESP);
    response.destination = message->assigned;
    response.assigned = message->assigned;
    response.hop = message->hop;
    response.link_rssi = route->request_rssi;
    response.sequence = message->transaction;
    response.transaction = message->transaction;
    response.uid = message->uid;
    response.session = message->session;
    return send_message(node, &response, BROADCAST_ADDRESS);
}

/* A cluster head of another network sent us its JOIN_ACK or DATA directly:
 * it is our child, so we are the router between the two networks. This
 * happens when a new cluster starts through us, and when a cluster head that
 * lost its parent re-attaches to us (local repair).
 */
void clusterhead_confirmed(struct node *node, const struct message *message)
{
    uint8_t network = ADDRESS_NETWORK(message->source);

    if (network == ADDRESS_NETWORK(node->address)) {
        return;
    }
    remember_network_route(node, network, message->source);
    if (node->state == NODE_REGISTERED) {
        node_log(node, "ROUTER between network=%u and network=%u uid=%016llx",
                 (unsigned int)ADDRESS_NETWORK(node->address), (unsigned int)network,
                 (unsigned long long)node->uid);
        set_state(node, NODE_ROUTER);
    }
}

/* ---------- Root side ---------- */

struct network_record *network_find(struct node *node, uint8_t network)
{
    if (network < FIRST_NETWORK || network - FIRST_NETWORK >= NODE_NETWORK_CAPACITY) {
        return NULL;
    }
    struct network_record *record = &node->networks[network - FIRST_NETWORK];
    return record->state == ADDRESS_FREE ? NULL : record;
}

static bool network_owned_by(const struct network_record *record, const struct message *message)
{
    return record != NULL && record->uid == message->uid &&
           record->session == message->session && record->transaction == message->transaction;
}

static void send_netid_response(struct node *node, struct network_record *record)
{
    struct message response = new_message(node, MESSAGE_NETID_RESP);

    response.destination = record->router;
    response.assigned = MAKE_ADDRESS(record->network, CLUSTERHEAD_NODE);
    response.hop = record->hop;
    response.sequence = record->transaction;
    response.transaction = record->transaction;
    response.uid = record->uid;
    response.session = record->session;
    record->responses++;
    record->next_response_ms = node->now_ms + NODE_RESPONSE_RETRY_MS;
    (void)send_message(node, &response, record->next_hop);
}

static void send_netid_failure(struct node *node, const struct message *request,
                               uint16_t next_hop)
{
    struct message response = *request;

    response.type = MESSAGE_NETID_RESP;
    response.source = ROOT_ADDRESS;
    response.destination = request->source;
    response.assigned = UNASSIGNED_ADDRESS;
    response.ttl = MESSAGE_MAX_TTL;
    response.status = MESSAGE_ADDRESS_EXHAUSTED;
    node_log(node, "NETWORK_EXHAUSTED joiner_uid=%016llx capacity=%u",
             (unsigned long long)request->uid, (unsigned int)NODE_NETWORK_CAPACITY);
    (void)send_message(node, &response, next_hop);
}

/* Same rules as addresses:
 * 1. Same board, boot and join attempt -> duplicate, answer again.
 * 2. Same board, new attempt -> its old network ID again.
 * 3. New board -> lowest FREE network ID; a PENDING one is never reused.
 */
static int root_give_network(struct node *node, const struct message *request,
                             uint16_t next_hop)
{
    struct network_record *record = NULL;
    bool duplicate = false;

    for (size_t i = 0; i < NODE_NETWORK_CAPACITY; i++) {
        if (node->networks[i].state != ADDRESS_FREE && node->networks[i].uid == request->uid) {
            record = &node->networks[i];
            duplicate = network_owned_by(record, request);
            break;
        }
    }
    for (size_t i = 0; record == NULL && i < NODE_NETWORK_CAPACITY; i++) {
        if (node->networks[i].state == ADDRESS_FREE) {
            record = &node->networks[i];
            record->network = (uint8_t)(FIRST_NETWORK + i);
        }
    }
    if (record == NULL) {
        send_netid_failure(node, request, next_hop);
        return -ENOSPC;
    }
    if (!duplicate) {
        uint8_t network = record->network;
        memset(record, 0, sizeof(*record));
        record->network = network;
        record->state = ADDRESS_PENDING;
        record->uid = request->uid;
        record->session = request->session;
        record->transaction = request->transaction;
        record->deadline_ms = node->now_ms + NODE_PENDING_MS;
    }
    record->router = request->source;
    record->next_hop = next_hop;
    record->hop = request->hop;
    node_log(node, "%s network=%u clusterhead=%u:%u router=%u:%u uid=%016llx session=%u txn=%u",
             duplicate ? "DUP_NETID" : "NETWORK_RESERVE", (unsigned int)record->network,
             (unsigned int)record->network, (unsigned int)CLUSTERHEAD_NODE,
             record->router >> 8, record->router & 0xffu,
             (unsigned long long)record->uid, (unsigned int)record->session,
             (unsigned int)record->transaction);
    send_netid_response(node, record);
    return 0;
}

/* The root has no record of network N, but its cluster head is sending DATA:
 * the root rebooted (or freed the ID) while that cluster kept running, e.g.
 * after a local repair. If the ID is free, take the cluster back as it is.
 */
static struct network_record *adopt_network(struct node *node, const struct message *data)
{
    uint8_t network = ADDRESS_NETWORK(data->source);

    if (network < FIRST_NETWORK || network - FIRST_NETWORK >= NODE_NETWORK_CAPACITY) {
        return NULL;
    }
    struct network_record *record = &node->networks[network - FIRST_NETWORK];
    memset(record, 0, sizeof(*record));
    record->network = network;
    record->state = ADDRESS_ACTIVE;
    record->uid = data->uid;
    record->session = data->session;
    record->transaction = data->transaction;
    record->router = data->parent;
    record->next_hop = BROADCAST_ADDRESS; /* Only used for NETID_RESP, already done. */
    record->hop = data->hop;
    node_log(node, "NETWORK_ADOPTED network=%u clusterhead=%u:%u router=%u:%u hop=%u uid=%016llx",
             (unsigned int)network, (unsigned int)network, (unsigned int)CLUSTERHEAD_NODE,
             record->router >> 8, record->router & 0xffu, (unsigned int)record->hop,
             (unsigned long long)record->uid);
    return record;
}

/* A JOIN_ACK or DATA from network N arrived at the root.
 * The cluster head's ACK (or its first DATA, if the ACK was lost) makes the
 * network ACTIVE; DATA from anyone in the network keeps it alive. The cluster
 * head's DATA also says who its parent is now, so the root follows a cluster
 * that moved (local repair).
 */
int network_heard(struct node *node, const struct message *message)
{
    struct network_record *record = network_find(node, ADDRESS_NETWORK(message->source));
    bool from_head = ADDRESS_NODE(message->source) == CLUSTERHEAD_NODE;

    if (record == NULL && from_head && message->type == MESSAGE_DATA) {
        record = adopt_network(node, message);
    }
    if (record == NULL || (from_head && !network_owned_by(record, message))) {
        return -ESTALE;
    }
    if (from_head && message->type == MESSAGE_DATA &&
        (record->router != message->parent || record->hop != message->hop)) {
        node_log(node, "NETWORK_MOVED network=%u router=%u:%u -> %u:%u hop=%u",
                 (unsigned int)record->network, record->router >> 8, record->router & 0xffu,
                 message->parent >> 8, message->parent & 0xffu, (unsigned int)message->hop);
        record->router = message->parent;
        record->hop = message->hop;
    }
    if (record->state == ADDRESS_PENDING) {
        if (!from_head) {
            return -ESTALE;
        }
        record->state = ADDRESS_ACTIVE;
        node_log(node, "NETWORK_ACTIVE network=%u clusterhead=%u:%u router=%u:%u hop=%u "
                 "uid=%016llx%s",
                 (unsigned int)record->network, (unsigned int)record->network,
                 (unsigned int)CLUSTERHEAD_NODE, record->router >> 8, record->router & 0xffu,
                 (unsigned int)record->hop, (unsigned long long)record->uid,
                 message->type == MESSAGE_DATA ? " (by DATA)" : "");
    } else if (message->type == MESSAGE_JOIN_ACK) {
        node_log(node, "DUP_ACK address=%u:%u", message->source >> 8, message->source & 0xffu);
    }
    record->deadline_ms = node->now_ms + NODE_ACTIVE_TIMEOUT_MS;
    return 0;
}

/* Resend NETID_RESP until the new cluster head's ACK arrives, and free a
 * network ID that never got going or whose cluster went silent.
 */
void root_network_tick(struct node *node)
{
    for (size_t i = 0; i < NODE_NETWORK_CAPACITY; i++) {
        struct network_record *record = &node->networks[i];
        if (record->state == ADDRESS_FREE) {
            continue;
        }
        if (node->now_ms >= record->deadline_ms) {
            node_log(node, "RELEASE_NETWORK network=%u state=%s uid=%016llx",
                     (unsigned int)record->network,
                     record->state == ADDRESS_ACTIVE ? "ACTIVE" : "PENDING",
                     (unsigned long long)record->uid);
            memset(record, 0, sizeof(*record));
        } else if (record->state == ADDRESS_PENDING && node->now_ms >= record->next_response_ms &&
                   record->responses < NODE_RESPONSE_ATTEMPTS) {
            send_netid_response(node, record);
        }
    }
}

/* ---------- Message handlers ---------- */

/* Travels up from the router to the root. Each relay remembers which child it
 * came from, so the answer can come back down.
 */
int on_netid_request(struct node *node, const struct message *message, const struct node_rx *rx)
{
    if (!is_registered(node) || message->destination != ROOT_ADDRESS ||
        !message_node_address_valid(message->source) || message->hop < 2 ||
        message->hop > NODE_MAX_HOPS || !rx->mac_source_available ||
        !message_node_address_valid(rx->mac_source) || rx->mac_source == node->parent) {
        return -EINVAL;
    }
    if (node->role != ROLE_ROOT) {
        if (!remember_route(node, message, rx->mac_source)) {
            node_log(node, "DROP route_table_full");
            return -ENOSPC;
        }
        return forward_message(node, message, node->parent);
    }
    node_log(node, "NETID_REQ_ROOT router=%u:%u joiner_uid=%016llx hop=%u txn=%u",
             message->source >> 8, message->source & 0xffu,
             (unsigned long long)message->uid, (unsigned int)message->hop,
             (unsigned int)message->transaction);
    return root_give_network(node, message, rx->mac_source);
}

/* Travels down from the root to the router, along the remembered route. */
int on_netid_response(struct node *node, const struct message *message, const struct node_rx *rx)
{
    if (node->role != ROLE_NODE || !is_registered(node) || message->source != ROOT_ADDRESS ||
        !came_from(rx, node->parent)) {
        return -EINVAL;
    }
    if (message->destination == node->address) {
        return finish_new_cluster(node, message);
    }
    struct join_route *route = find_route(node, message);
    if (route == NULL || route->next_hop == BROADCAST_ADDRESS) {
        return -ENOENT;
    }
    if (message->status == MESSAGE_OK) {
        remember_network_route(node, ADDRESS_NETWORK(message->assigned), route->next_hop);
    }
    return forward_message(node, message, route->next_hop);
}
