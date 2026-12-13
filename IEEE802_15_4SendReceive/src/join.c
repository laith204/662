/* Joining: JOIN_REQ -> JOIN_RESP -> JOIN_ACK, always between a joining board
 * and the parent it picked (one radio hop).
 *
 * Parent is a cluster head (the root, or N:254):
 *   joining node                     cluster head
 *   JOIN_REQ  ---------------------> reserve N:x (PENDING)
 *   JOIN_RESP <--------------------- send JOIN_RESP (resend every 1 s)
 *   apply N:x, REGISTERED
 *   JOIN_ACK  ---------------------> mark ACTIVE, stop resending
 *
 * Parent is an ordinary member: it cannot give addresses, so it asks the root
 * for a new network ID instead (cluster.c). The joiner then becomes cluster
 * head N:254 of the new network, and its parent becomes a ROUTER.
 *
 * The joining node has no address yet, so packets about it are matched by
 * uid + session + transaction (the same transaction on every retry).
 */

#include "node_internal.h"

#include <errno.h>
#include <string.h>

/* ---------- Joining node ---------- */

static void send_join_request(struct node *node)
{
    struct message request = new_message(node, MESSAGE_JOIN_REQ);

    request.source = UNASSIGNED_ADDRESS;
    request.destination = node->parent; /* The parent answers it (or asks the root). */
    request.sequence = node->transaction; /* Same on every retry -> root sees a duplicate. */
    node->join_attempts++;
    node->join_deadline_ms = node->now_ms + NODE_JOIN_RETRY_MS;
    (void)send_message(node, &request, node->parent);
}

/* Called by discovery once a parent is chosen. */
void join_start(struct node *node)
{
    node->transaction++; /* New join attempt; retries reuse it. */
    node->join_attempts = 0;
    set_state(node, NODE_WAITING_FOR_JOIN_RESPONSE);
    send_join_request(node);
}

void join_tick(struct node *node)
{
    if (node->now_ms < node->join_deadline_ms) {
        return;
    }
    if (node->join_attempts >= NODE_JOIN_ATTEMPTS) {
        rejoin(node, "join retry limit");
        return;
    }
    node_log(node, "RETRY_JOIN attempt=%u", (unsigned int)(node->join_attempts + 1u));
    send_join_request(node);
}

/* A member confirms to its cluster head (its parent). A new cluster head got
 * its network ID from the root, so it confirms to the root, through the router.
 */
static void send_join_ack(struct node *node)
{
    struct message ack = new_message(node, MESSAGE_JOIN_ACK);
    ack.destination = node->state == NODE_CLUSTERHEAD ? ROOT_ADDRESS : node->parent;
    (void)send_message(node, &ack, node->parent);
}

/* JOIN_RESP from our parent, addressed to us (matched by uid/session/transaction).
 * N:254 means "you are the cluster head of new network N"; anything else is a
 * member address in our parent's cluster.
 */
static int accept_join_response(struct node *node, const struct message *message)
{
    if (message->session != node->session || message->transaction != node->transaction ||
        message->hop != node->hop) {
        return -EINVAL; /* Belongs to an older join attempt. */
    }
    if (message->status != MESSAGE_OK) {
        node_log(node, "JOIN_REFUSED status=%u parent=%u:%u", (unsigned int)message->status,
                 node->parent >> 8, node->parent & 0xffu);
        if (node->state == NODE_WAITING_FOR_JOIN_RESPONSE) {
            node->refused_parent = node->parent; /* Skip it at the next parent choice. */
            rejoin(node, "join refused");
        }
        return -ECONNREFUSED;
    }
    if (!message_node_address_valid(message->assigned)) {
        return -EINVAL;
    }
    bool clusterhead = ADDRESS_NODE(message->assigned) == CLUSTERHEAD_NODE;
    if (is_registered(node)) {
        if (message->assigned != node->address) {
            return -EINVAL;
        }
        /* The response was resent, so our ACK was lost. Send it again. */
        node_log(node, "DUP_RESPONSE resend_ack");
        send_join_ack(node);
        return 0;
    }
    if (node->state != NODE_WAITING_FOR_JOIN_RESPONSE) {
        return -EINVAL;
    }
    int ret = change_address(node, message->assigned);
    if (ret != 0) {
        return ret; /* Retry timer will ask again. */
    }
    /* The parent measured our JOIN_REQ. If the uplink is weaker than the
     * heartbeats suggested (links are not always symmetric), go louder.
     */
    if (message->link_rssi != MESSAGE_RSSI_NONE) {
        int16_t needed = uplink_power_for_loss(node->uplink_power_dbm - message->link_rssi);
        if (needed > node->uplink_power_dbm) {
            node_log(node, "UPLINK_RAISED from_dbm=%d to_dbm=%d parent_rssi=%d",
                     (int)node->uplink_power_dbm, (int)needed, (int)message->link_rssi);
            node->uplink_power_dbm = needed;
        }
    }
    if (clusterhead) {
        address_init(&node->pool, ADDRESS_NETWORK(message->assigned));
        node_log(node, "CLUSTERHEAD network=%u address=%u:%u router=%u:%u hop=%u uid=%016llx",
                 (unsigned int)ADDRESS_NETWORK(message->assigned),
                 message->assigned >> 8, message->assigned & 0xffu,
                 node->parent >> 8, node->parent & 0xffu, (unsigned int)node->hop,
                 (unsigned long long)node->uid);
        set_state(node, NODE_CLUSTERHEAD);
    } else {
        set_state(node, NODE_REGISTERED);
    }
    node->send_failures = 0;
    node->connected = true;
    node->old_address = UNASSIGNED_ADDRESS;
    node->parent_seen_ms = node->now_ms;
    node->parent_session = 0; /* Learned from the parent's next heartbeat. */
    node->data_sequence = 1;
    node->next_data_ms = node->now_ms + NODE_DATA_MS;
    node->next_heartbeat_ms = node->now_ms + NODE_HEARTBEAT_MS;
    send_join_ack(node);
    return 0;
}

/* ---------- Routes for answers to a board that has no address yet ---------- */

struct join_route *find_route(struct node *node, const struct message *message)
{
    for (size_t i = 0; i < NODE_ROUTE_CAPACITY; i++) {
        struct join_route *route = &node->routes[i];
        if (route->used && route->expires_ms > node->now_ms && route->uid == message->uid &&
            route->session == message->session && route->transaction == message->transaction) {
            return route;
        }
    }
    return NULL;
}

bool remember_route(struct node *node, const struct message *request, uint16_t next_hop)
{
    struct join_route *route = find_route(node, request);

    for (size_t i = 0; route == NULL && i < NODE_ROUTE_CAPACITY; i++) {
        if (!node->routes[i].used || node->routes[i].expires_ms <= node->now_ms) {
            route = &node->routes[i];
        }
    }
    if (route == NULL) {
        return false;
    }
    route->used = true;
    route->uid = request->uid;
    route->session = request->session;
    route->transaction = request->transaction;
    route->next_hop = next_hop;
    route->expires_ms = node->now_ms + NODE_ROUTE_MS;
    return true;
}

/* ---------- Cluster head (the root, or any N:254) ---------- */

/* The joiner has no address yet, so JOIN_RESP is broadcast; the joiner picks
 * it out by its uid, session and transaction.
 */
static void send_join_response(struct node *node, struct address_record *record)
{
    struct message response = new_message(node, MESSAGE_JOIN_RESP);

    response.destination = record->address;
    response.assigned = record->address;
    response.hop = record->hop;
    response.link_rssi = record->request_rssi; /* So the joiner can check its uplink power. */
    response.sequence = record->transaction;
    response.transaction = record->transaction;
    response.uid = record->uid;
    response.session = record->session;
    record->responses++;
    record->next_response_ms = node->now_ms + NODE_RESPONSE_RETRY_MS;
    (void)send_message(node, &response, BROADCAST_ADDRESS);
}

/* Refuse a join (cluster full, or no network ID left). Also used by routers. */
int send_join_failure(struct node *node, const struct message *request,
                      uint16_t next_hop, enum message_status status)
{
    struct message response = *request;

    response.type = MESSAGE_JOIN_RESP;
    response.source = node->address;
    response.destination = UNASSIGNED_ADDRESS;
    response.assigned = UNASSIGNED_ADDRESS;
    response.ttl = MESSAGE_MAX_TTL;
    response.status = status;
    node_log(node, "JOIN_FAILURE uid=%016llx status=%u",
             (unsigned long long)request->uid, (unsigned int)status);
    return send_message(node, &response, next_hop);
}

/* Resend JOIN_RESP while waiting for the ACK; free the address if it never comes. */
void clusterhead_join_tick(struct node *node)
{
    for (size_t i = 0; i < ADDRESS_CAPACITY; i++) {
        struct address_record *record = &node->pool.records[i];
        if (record->state != ADDRESS_PENDING) {
            continue;
        }
        if (node->now_ms >= record->deadline_ms) {
            node_log(node, "RELEASE address=%u:%u state=PENDING uid=%016llx received=0 missing=0",
                     record->address >> 8, record->address & 0xffu,
                     (unsigned long long)record->uid);
            address_release(record);
        } else if (node->now_ms >= record->next_response_ms &&
                   record->responses < NODE_RESPONSE_ATTEMPTS) {
            send_join_response(node, record);
        }
    }
}

static int give_member_address(struct node *node, const struct message *message,
                               const struct node_rx *rx)
{
    struct address_record *record;
    bool duplicate;

    if (address_reserve(&node->pool, message, BROADCAST_ADDRESS, node->now_ms,
                        &record, &duplicate) != 0) {
        node_log(node, "CLUSTER_FULL network=%u members=%u limit=%u",
                 (unsigned int)node->pool.network, address_count(&node->pool),
                 (unsigned int)NODE_CLUSTER_MAX_MEMBERS);
        (void)send_join_failure(node, message, BROADCAST_ADDRESS, MESSAGE_ADDRESS_EXHAUSTED);
        return -ENOSPC;
    }
    record->request_rssi = rx->rssi_available ? rx->rssi : MESSAGE_RSSI_NONE;
    node_log(node, "%s address=%u:%u parent=%u:%u uid=%016llx session=%u txn=%u",
             duplicate ? "DUP_JOIN" : "RESERVE",
             record->address >> 8, record->address & 0xffu,
             record->parent >> 8, record->parent & 0xffu,
             (unsigned long long)record->uid, (unsigned int)record->session,
             (unsigned int)record->transaction);
    send_join_response(node, record); /* A duplicate gets the same answer again. */
    return 0;
}

/* ---------- Message handlers (all roles) ---------- */

/* A board picked us as its parent. A cluster head gives it an address; any
 * other registered board starts a new cluster for it (cluster.c).
 */
int on_join_request(struct node *node, const struct message *message, const struct node_rx *rx)
{
    if (!is_registered(node) || message->source != UNASSIGNED_ADDRESS ||
        message->destination != node->address || message->uid == node->uid) {
        return -EINVAL; /* It picked someone else. */
    }
    if (message->hop != node->hop + 1u || message->hop > NODE_MAX_HOPS) {
        return -EINVAL; /* Its hop count is wrong (our hop changed since its window). */
    }
    if (is_clusterhead(node)) {
        return give_member_address(node, message, rx);
    }
    return start_new_cluster(node, message, rx);
}

int on_join_response(struct node *node, const struct message *message, const struct node_rx *rx)
{
    if (node->role != ROLE_NODE || message->uid != node->uid) {
        return 0; /* Broadcast for another board: not ours, nothing to do. */
    }
    if (message->source != node->parent || !came_from(rx, node->parent)) {
        return -EINVAL;
    }
    return accept_join_response(node, message);
}

/* A member's ACK goes to its cluster head; a new cluster head's ACK goes to
 * the root. Everyone in between passes it up.
 */
int on_join_ack(struct node *node, const struct message *message, const struct node_rx *rx)
{
    if (!is_registered(node) || !message_node_address_valid(message->source)) {
        return -EINVAL;
    }
    if (message->destination != node->address) {
        if (node->role == ROLE_ROOT) {
            return -EINVAL;
        }
        if (ADDRESS_NODE(message->source) == CLUSTERHEAD_NODE && came_from(rx, message->source)) {
            clusterhead_confirmed(node, message); /* Our child is a new cluster head. */
        }
        return forward_message(node, message, node->parent);
    }
    if (ADDRESS_NODE(message->source) == CLUSTERHEAD_NODE) {
        if (node->role != ROLE_ROOT) {
            return -EINVAL;
        }
        return network_heard(node, message); /* A new cluster head confirms. */
    }
    struct address_record *record = address_find(&node->pool, message->source);
    if (!address_owned_by(record, message)) {
        return -ESTALE;
    }
    if (record->state == ADDRESS_PENDING) {
        record->state = ADDRESS_ACTIVE;
        record->deadline_ms = node->now_ms + NODE_ACTIVE_TIMEOUT_MS;
        node_log(node, "ACTIVE address=%u:%u parent=%u:%u hop=%u uid=%016llx",
                 record->address >> 8, record->address & 0xffu,
                 record->parent >> 8, record->parent & 0xffu,
                 (unsigned int)record->hop, (unsigned long long)record->uid);
    } else {
        node_log(node, "DUP_ACK address=%u:%u", record->address >> 8, record->address & 0xffu);
    }
    return 0;
}
