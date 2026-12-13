/* Discovery: listening for heartbeats, PROBE, choosing a parent and a power.
 *
 * Joining node                            Registered neighbors (root or nodes)
 *   listen 4 s  <---------------------    HEARTBEAT every ~1 s: parent, hop,
 *                                         flags (accepting, connected), own
 *                                         counter, transmit power
 *   window empty? next window starts
 *   with a PROBE at +8 dBm  ---------->   reply with HEARTBEAT, as loud as the
 *                                         probe, with the probe's RSSI
 *   pick the best neighbor heard, work out the uplink power, join (join.c)
 *
 * Why listen first? Registered boards already send heartbeats every second,
 * so a new board learns everything it needs without transmitting. The
 * heartbeat says how loud it was sent, so the path loss (sent - heard) tells
 * the joiner the lowest power that reaches the parent: the energy saving of a
 * power sweep in a single calculation.
 *
 * The same listening is used by a cluster head that lost its parent: it keeps
 * its network and members and looks for a new parent (local repair, node.c).
 */

#include "node_internal.h"

#include <errno.h>
#include <string.h>

static const int16_t levels[] = NODE_TX_POWER_LEVELS_DBM;
#define LEVEL_COUNT (sizeof(levels) / sizeof(levels[0]))
#define MAX_POWER_DBM (levels[LEVEL_COUNT - 1u])

/* ---------- Power ---------- */

/* Lowest allowed power that lands at NODE_TARGET_RSSI_DBM over this path
 * loss (rounded up to the next level), or full power if none does.
 */
int16_t uplink_power_for_loss(int loss_db)
{
    int needed = NODE_TARGET_RSSI_DBM + loss_db;

    for (size_t i = 0; i < LEVEL_COUNT; i++) {
        if (levels[i] >= needed) {
            return levels[i];
        }
    }
    return MAX_POWER_DBM;
}

static int16_t candidate_uplink(const struct parent_candidate *c)
{
    return c->rssi_known ? uplink_power_for_loss(c->loss_db) : MAX_POWER_DBM;
}

/* ---------- Joining-node side ---------- */

static void send_probe(struct node *node)
{
    struct message probe = new_message(node, MESSAGE_PROBE);

    probe.source = UNASSIGNED_ADDRESS;
    probe.destination = BROADCAST_ADDRESS;
    node_log(node, "DISCOVERY_PROBE power_dbm=%d seq=%u", (int)NODE_PROBE_POWER_DBM,
             (unsigned int)probe.sequence);
    (void)send_message(node, &probe, BROADCAST_ADDRESS);
}

/* Open a listen window. The first window is silent; a PROBE only goes out
 * when the previous window found no usable parent. (The test-7 build always
 * probes, so its invalid probes are sent even when a parent is heard.)
 */
void discovery_start(struct node *node)
{
    bool probe = node->empty_windows > 0 || NODE_TEST_INVALID_PROBES > 0;

    memset(node->heard, 0, sizeof(node->heard));
    node->listen_end_ms = node->now_ms + NODE_LISTEN_MS;
    node_log(node, "LISTEN_START window_ms=%u probe=%u%s", (unsigned int)NODE_LISTEN_MS,
             probe && !node->repairing ? 1u : 0u, node->repairing ? " repair=1" : "");
    if (probe && !node->repairing) {
        send_probe(node);
    }
}

/* A strong link reaches NODE_MIN_DISCOVERY_RSSI_DBM (-80) or better at full power. */
static bool strong_link(const struct parent_candidate *c)
{
    return c->rssi_known && MAX_POWER_DBM - c->loss_db >= NODE_MIN_DISCOVERY_RSSI_DBM;
}

/* What the link would read at normal power (0 dBm). */
static int normal_power_rssi(const struct parent_candidate *c)
{
    return c->rssi_known ? IEEE802154_TX_POWER_DBM - c->loss_db : -128;
}

/* Is the link to "preferred" good enough to take it over "other"?
 * Yes if it is better than NODE_HOP_RSSI_DBM at normal power, or if it
 * needs at most NODE_HOP_POWER_MARGIN_DB more transmit power than "other".
 */
static bool worth_taking(const struct parent_candidate *preferred,
                         const struct parent_candidate *other)
{
    int extra_db = candidate_uplink(preferred) - candidate_uplink(other);
    return normal_power_rssi(preferred) > NODE_HOP_RSSI_DBM ||
           extra_db <= NODE_HOP_POWER_MARGIN_DB;
}

/* The root (1:254) and every N:254 give out addresses. Joining anyone else
 * starts a new cluster.
 */
static bool is_clusterhead_address(uint16_t address)
{
    return ADDRESS_NODE(address) == CLUSTERHEAD_NODE;
}

/* Is a a better parent than b?
 *  1. A strong link beats a weak one (weak links are a last resort).
 *  2. A cluster head beats an ordinary member if its link is worth taking,
 *     because joining a member starts a new cluster. So a board next to an
 *     existing cluster joins it instead of making cluster heads everywhere.
 *  3. Fewer hops wins if its link is worth taking; otherwise we hop.
 *  4. Then lower uplink power, smaller path loss, lower address.
 */
static bool better_parent(const struct parent_candidate *a, const struct parent_candidate *b)
{
    if (b == NULL) {
        return true;
    }
    if (strong_link(a) != strong_link(b)) {
        return strong_link(a);
    }
    bool a_head = is_clusterhead_address(a->address);
    if (a_head != is_clusterhead_address(b->address)) {
        const struct parent_candidate *head = a_head ? a : b;
        const struct parent_candidate *member = a_head ? b : a;
        return (a == head) == worth_taking(head, member);
    }
    if (a->hop != b->hop) {
        const struct parent_candidate *nearer = a->hop < b->hop ? a : b;
        const struct parent_candidate *farther = a->hop < b->hop ? b : a;
        return (a == nearer) == worth_taking(nearer, farther);
    }
    if (candidate_uplink(a) != candidate_uplink(b)) {
        return candidate_uplink(a) < candidate_uplink(b);
    }
    if (a->rssi_known != b->rssi_known) {
        return a->rssi_known;
    }
    if (a->rssi_known && a->loss_db != b->loss_db) {
        return a->loss_db < b->loss_db;
    }
    return a->address < b->address;
}

/* Heard often enough? At least NODE_MIN_HEARTBEATS periodic heartbeats with
 * at most NODE_MAX_MISSED_HEARTBEATS gaps in their counter (3 of 4), or a
 * reply to our probe (a far node hears only the loud reply).
 */
static bool heard_enough(const struct parent_candidate *c)
{
    if (c->probe_reply) {
        return true;
    }
    unsigned int sent = (uint16_t)(c->last_sequence - c->first_sequence) + 1u;
    return c->heard >= NODE_MIN_HEARTBEATS && sent - c->heard <= NODE_MAX_MISSED_HEARTBEATS;
}

/* Can this neighbor be our parent? Logs why not, for the ones that are close. */
static bool usable(struct node *node, const struct parent_candidate *c)
{
    const char *reason = NULL;

    if (!heard_enough(c)) {
        reason = "LOSSY";
    } else if ((c->flags & MESSAGE_FLAG_CONNECTED) == 0) {
        reason = "NOT_CONNECTED";
    } else if (!node->repairing && (c->flags & MESSAGE_FLAG_ACCEPTING) == 0) {
        reason = "NOT_ACCEPTING";    /* A full cluster head (test 9). */
    } else if (c->address == node->refused_parent) {
        reason = "REFUSED_US";       /* Skipped once, then tried again. */
    } else if (c->parent == node->address || c->parent == node->old_address ||
               (node->repairing && ADDRESS_NETWORK(c->address) == ADDRESS_NETWORK(node->address))) {
        reason = "OUR_CHILD";        /* Would make a loop. */
    } else if (c->hop + 1u >= NODE_MAX_HOPS) {
        reason = "TOO_DEEP";
    }
    if (reason != NULL) {
        node_log(node, "SKIP_%s parent=%u:%u heard=%u", reason, c->address >> 8,
                 c->address & 0xffu, (unsigned int)c->heard);
        return false;
    }
    return true;
}

/* Use the chosen neighbor: either join it, or (repair) just move under it. */
static void use_parent(struct node *node, const struct parent_candidate *best)
{
    node->parent = best->address;
    node->hop = (uint8_t)(best->hop + 1u);
    node->uplink_power_dbm = candidate_uplink(best);
    node_log(node, "PARENT_SELECTED parent=%u:%u hop=%u loss_db=%d heard=%u probe_reply=%u "
             "uplink_dbm=%d",
             node->parent >> 8, node->parent & 0xffu, (unsigned int)node->hop,
             (int)best->loss_db, (unsigned int)best->heard, best->probe_reply ? 1u : 0u,
             (int)node->uplink_power_dbm);
    if (node->repairing) {
        repair_done(node);
    } else {
        join_start(node);
    }
}

/* Window closed: pick the best usable neighbor, or try again. */
static void finish_window(struct node *node)
{
    const struct parent_candidate *best = NULL;

    node->listen_end_ms = 0;
    for (size_t i = 0; i < NODE_CANDIDATE_CAPACITY; i++) {
        const struct parent_candidate *c = &node->heard[i];
        if (c->valid && usable(node, c) && better_parent(c, best)) {
            best = c;
        }
    }
    node->refused_parent = UNASSIGNED_ADDRESS; /* Only skipped for one choice. */
    if (best != NULL) {
        node->empty_windows = 0;
        use_parent(node, best);
        return;
    }
    if (node->empty_windows < UINT8_MAX) {
        node->empty_windows++;
    }
    node_log(node, "DISCOVERY_EMPTY windows=%u", (unsigned int)node->empty_windows);
    if (node->repairing && node->empty_windows >= NODE_REPAIR_WINDOWS) {
        rejoin(node, "no new parent found");
        return;
    }
    discovery_start(node);
}

void discovery_tick(struct node *node)
{
    if (node->listen_end_ms != 0 && node->now_ms >= node->listen_end_ms) {
        finish_window(node);
    }
}

/* Remember a heartbeat heard while listening. */
static int record_heartbeat(struct node *node, const struct message *message,
                            const struct node_rx *rx)
{
    struct parent_candidate *slot = NULL;
    bool reply = (message->flags & MESSAGE_FLAG_PROBE_REPLY) != 0;

    for (size_t i = 0; i < NODE_CANDIDATE_CAPACITY; i++) {
        if (node->heard[i].valid && node->heard[i].address == message->source) {
            slot = &node->heard[i];
            break;
        }
        if (!node->heard[i].valid && slot == NULL) {
            slot = &node->heard[i];
        }
    }
    if (slot == NULL) {
        return -ENOSPC;
    }
    if (!slot->valid) {
        memset(slot, 0, sizeof(*slot));
        slot->valid = true;
        slot->address = message->source;
    }
    slot->parent = message->parent;
    slot->hop = message->hop;
    slot->flags = message->flags & (MESSAGE_FLAG_ACCEPTING | MESSAGE_FLAG_CONNECTED);

    /* Path loss = how loud it was sent - how loud it arrived. Keep the worst,
     * and for a probe reply also the other direction (our probe, as it measured it).
     */
    if (rx->rssi_available) {
        int loss = message->tx_dbm - rx->rssi;
        if (!slot->rssi_known || loss > slot->loss_db) {
            slot->loss_db = (int16_t)loss;
        }
        slot->rssi_known = true;
    }
    if (reply) {
        slot->probe_reply = true;
        if (message->link_rssi != MESSAGE_RSSI_NONE) {
            int loss = NODE_PROBE_POWER_DBM - message->link_rssi;
            if (!slot->rssi_known || loss > slot->loss_db) {
                slot->loss_db = (int16_t)loss;
            }
            slot->rssi_known = true;
        }
        return 0;
    }
    if (slot->heard == 0) {
        slot->first_sequence = message->sequence;
        slot->last_sequence = message->sequence;
    } else {
        uint16_t ahead = (uint16_t)(message->sequence - slot->last_sequence);
        if (ahead == 0 || ahead >= 0x8000u) {
            return 0; /* Duplicate or old. */
        }
        slot->last_sequence = message->sequence;
    }
    if (slot->heard < UINT8_MAX) {
        slot->heard++;
    }
    return 0;
}

/* ---------- Registered-node side ---------- */

/* Flags we put in our heartbeats. */
static uint8_t heartbeat_flags(const struct node *node)
{
    uint8_t flags = 0;

    if (node->connected) {
        flags |= MESSAGE_FLAG_CONNECTED;
        /* A cluster head with room gives an address; a member can start a new
         * cluster. Too deep, and a child would pass NODE_MAX_HOPS.
         */
        bool room = !is_clusterhead(node) || !address_pool_full(&node->pool);
        if (room && node->hop + 2u < NODE_MAX_HOPS) {
            flags |= MESSAGE_FLAG_ACCEPTING;
        }
    }
    return flags;
}

/* A joining node is asking for parents: schedule a HEARTBEAT reply. */
int on_probe(struct node *node, const struct message *message, const struct node_rx *rx)
{
    if (!is_registered(node) || message->source != UNASSIGNED_ADDRESS ||
        message->destination != BROADCAST_ADDRESS || message->uid == node->uid) {
        return -EINVAL;
    }
    /* A full cluster head stays quiet, so the new board finds one of our
     * members instead, and that member starts a new cluster (test 9).
     * A board that is already one of our members still gets an answer.
     */
    if (is_clusterhead(node) && address_pool_full(&node->pool) &&
        address_find_uid(&node->pool, message->uid) == NULL) {
        node_log(node, "PROBE_IGNORED cluster_full members=%u uid=%016llx",
                 address_count(&node->pool), (unsigned long long)message->uid);
        return 0;
    }
    if (!node->connected) {
        return 0; /* No path to the root: we are no use as a parent. */
    }
    for (size_t i = 0; i < NODE_REPLY_CAPACITY; i++) {
        struct probe_reply *reply = &node->replies[i];
        if (!reply->used) {
            reply->used = true;
            reply->uid = message->uid;
            reply->rssi = rx->rssi_available ? rx->rssi : MESSAGE_RSSI_NONE;
            reply->power_dbm = message->tx_dbm;
            reply->due_ms = node->now_ms + jitter(node, 100);
            return 0;
        }
    }
    return -ENOSPC;
}

/* Send due probe replies and the periodic "I'm alive" broadcast. */
void heartbeat_tick(struct node *node)
{
    for (size_t i = 0; i < NODE_REPLY_CAPACITY; i++) {
        struct probe_reply *reply = &node->replies[i];
        if (reply->used && node->now_ms >= reply->due_ms) {
            struct message heartbeat = new_message(node, MESSAGE_HEARTBEAT);
            heartbeat.destination = UNASSIGNED_ADDRESS;
            heartbeat.flags = heartbeat_flags(node) | MESSAGE_FLAG_PROBE_REPLY;
            heartbeat.uid = reply->uid;           /* Names the node that probed. */
            heartbeat.link_rssi = reply->rssi;
            heartbeat.tx_dbm = (int8_t)reply->power_dbm; /* As loud as the probe. */
            (void)send_message(node, &heartbeat, BROADCAST_ADDRESS);
            reply->used = false;
        }
    }
    if (node->now_ms >= node->next_heartbeat_ms) {
        struct message heartbeat = new_message(node, MESSAGE_HEARTBEAT);
        heartbeat.destination = BROADCAST_ADDRESS;
        heartbeat.sequence = node->heartbeat_sequence++; /* Own counter: gaps = losses. */
        heartbeat.flags = heartbeat_flags(node);
        node->next_heartbeat_ms = node->now_ms + NODE_HEARTBEAT_MS + jitter(node, 100);
        (void)send_message(node, &heartbeat, BROADCAST_ADDRESS);
    }
}

/* Our parent's periodic heartbeat: follow its hop and connected state, and
 * notice when it rebooted or picked us as its own parent.
 */
static void parent_heartbeat(struct node *node, const struct message *message)
{
    if (message->parent == node->address) {
        rejoin(node, "parent picked us as its parent");
        return;
    }
    if (node->parent_session != 0 &&
        (message->session != node->parent_session ||
         message->transaction != node->parent_transaction)) {
        /* Parent rebooted or rejoined, so the tree above may no longer know us. */
        parent_lost(node, "parent rebooted or rejoined");
        return;
    }
    node->parent_session = message->session;
    node->parent_transaction = message->transaction;
    node->parent_seen_ms = node->now_ms;
    if (message->hop + 1u != node->hop) {
        if (message->hop + 1u >= NODE_MAX_HOPS) {
            rejoin(node, "too far from the root");
            return;
        }
        node_log(node, "HOP_CHANGED hop=%u -> %u", (unsigned int)node->hop,
                 (unsigned int)(message->hop + 1u));
        node->hop = (uint8_t)(message->hop + 1u);
    }
    bool connected = (message->flags & MESSAGE_FLAG_CONNECTED) != 0;
    if (connected != node->connected) {
        node_log(node, "CONNECTED %u -> %u (from parent)", node->connected ? 1u : 0u,
                 connected ? 1u : 0u);
        node->connected = connected;
    }
}

/* A HEARTBEAT is either a neighbor's periodic broadcast or a reply to our probe. */
int on_heartbeat(struct node *node, const struct message *message, const struct node_rx *rx)
{
    bool from_root = message->source == ROOT_ADDRESS;
    bool reply = (message->flags & MESSAGE_FLAG_PROBE_REPLY) != 0;

    if (!message_address_valid(message->source) || !message_address_valid(message->parent) ||
        message->hop >= NODE_MAX_HOPS || !came_from(rx, message->source) ||
        (from_root && message->hop != 0) || (!from_root && message->hop == 0)) {
        return -EINVAL;
    }
    if (reply && message->uid != node->uid) {
        return 0; /* Answer to someone else's probe. */
    }
    if (!reply && node->role == ROLE_NODE && is_registered(node) &&
        message->source == node->parent && !node->repairing) {
        parent_heartbeat(node, message);
        return 0;
    }
    bool listening = node->listen_end_ms != 0 &&
                     (node->state == NODE_PROBING || node->repairing);
    if (!listening) {
        return 0;
    }
    return record_heartbeat(node, message, rx);
}
