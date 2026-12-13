/* All tunable settings in one place: radio, discovery, timers, table sizes. */

#ifndef APP_CONFIG_H
#define APP_CONFIG_H

/* ---- Radio (every board must match, and the sniffer too) ---- */
#define IEEE802154_CHANNEL 15
#define IEEE802154_PAN_ID 0x1234
#ifndef IEEE802154_TX_POWER_DBM
#define IEEE802154_TX_POWER_DBM 0 /* Normal power: heartbeats, replies, root. */
#endif

/* ---- Listen-first discovery ----
 * A node that needs a parent listens for NODE_LISTEN_MS. Every registered
 * board broadcasts a HEARTBEAT about once a second, so it hears each
 * neighbor about 4 times. A neighbor is a candidate if we heard at least
 * NODE_MIN_HEARTBEATS of its heartbeats with at most NODE_MAX_MISSED_HEARTBEATS
 * missing in between (heartbeats carry their own counter), i.e. 3 of 4.
 * Only if a whole window found nobody does the node send a PROBE, at
 * NODE_PROBE_POWER_DBM (full power) so a far node is heard; neighbors answer
 * just as loud. Every later window starts with a probe again.
 */
#define NODE_LISTEN_MS 4000
#define NODE_MIN_HEARTBEATS 3
#define NODE_MAX_MISSED_HEARTBEATS 1
#define NODE_PROBE_POWER_DBM 8   /* The nRF52840's maximum. */

/* Uplink power: no sweep, one calculation.
 *   path loss = power the heartbeat was sent at - RSSI we heard it at
 *   needed    = NODE_TARGET_RSSI_DBM + path loss
 * rounded UP to the next level in NODE_TX_POWER_LEVELS_DBM (the settings we
 * allow the radio), so the parent hears us at about -70 dBm. The JOIN_RESP
 * carries the RSSI the parent measured on our JOIN_REQ; if that shows the
 * uplink is worse than estimated, we go louder.
 */
#ifndef NODE_TX_POWER_LEVELS_DBM
#define NODE_TX_POWER_LEVELS_DBM {-20, -16, -12, -8, -4, 0, 4, 8}
#endif
#define NODE_TARGET_RSSI_DBM (-70)

/* Parent ranking (discovery.c, better_parent):
 * - a "strong" link reaches at least NODE_MIN_DISCOVERY_RSSI_DBM at full power;
 * - when to hop instead of taking the neighbor with fewer hops (usually the root):
 *   its link is better than NODE_HOP_RSSI_DBM at normal power: take it;
 *   otherwise take it unless it needs more than NODE_HOP_POWER_MARGIN_DB extra
 *   transmit power.
 */
#define NODE_MIN_DISCOVERY_RSSI_DBM (-80)
#ifndef NODE_HOP_RSSI_DBM
#define NODE_HOP_RSSI_DBM (-60)
#endif
#ifndef NODE_HOP_POWER_MARGIN_DB
#define NODE_HOP_POWER_MARGIN_DB 5
#endif
#define NODE_CANDIDATE_CAPACITY 16  /* Neighbors remembered during one window. */

/* Local repair: a cluster head whose parent is lost keeps its network and
 * members and listens for a new parent for up to NODE_REPAIR_WINDOWS windows;
 * only then does it give everything up and join from scratch.
 */
#define NODE_REPAIR_WINDOWS 2

/* ---- Joining ---- */
#define NODE_JOIN_RETRY_MS 1000     /* Resend JOIN_REQ if no JOIN_RESP by then. */
#define NODE_JOIN_ATTEMPTS 6        /* Then give up and listen again. */
#define NODE_PENDING_MS 10000       /* Cluster head (or root, for a network ID) frees an un-ACKed one. */
#define NODE_RESPONSE_RETRY_MS 1000 /* JOIN_RESP / NETID_RESP resent while waiting for ACK. */
#define NODE_RESPONSE_ATTEMPTS 8

/* ---- Registered operation ---- */
#define NODE_DATA_MS 1000           /* Sensor reading period. */
#define NODE_HEARTBEAT_MS 1000      /* Parent "I'm alive" broadcast period. */
#define NODE_PARENT_TIMEOUT_MS 4500 /* No heartbeat from parent this long -> rejoin. */
#define NODE_LOUD_CHILD_MS 5000  /* Parent stays loud this long after a loud child's packet. */
#define NODE_SEND_FAILURE_LIMIT 3   /* This many unACKed sends to the parent -> rejoin. */
#define NODE_ACTIVE_TIMEOUT_MS 16000 /* Address / network ID freed with no DATA this long. */
#define NODE_ROOT_STATUS_MS 5000    /* Root prints its table this often. */

/* ---- Limits ---- */
#define NODE_MAX_HOPS 16
#define NODE_ROUTE_CAPACITY 16      /* Routers and relays: pending NETID requests. */
#define NODE_ROUTE_MS 20000
#define NODE_NETWORK_CAPACITY 16    /* Root: network IDs 2..17 it can give to cluster heads. */
#define NODE_NETWORK_ROUTE_CAPACITY 16 /* "Network N is down this way" entries. */
#define NODE_REMOTE_CAPACITY 32     /* Root: nodes in other clusters it tracks DATA for. */
#define NODE_REPLY_CAPACITY 8       /* Probe replies waiting for their jitter delay. */
#define NODE_LOOP_MS 20             /* Main loop waits this long for a packet. */
#define RX_QUEUE_DEPTH 16

/* ---- Clusters ----
 * A cluster head (the root, or any N:254) takes at most this many members.
 * When full it clears the "accepting" flag in its heartbeats, stops answering
 * probes and refuses JOIN_REQs, so new boards join through a member, which
 * then asks the root for a new network ID.
 * Test 9 builds with NODE_TEST_CLUSTER_LIMIT=2.
 */
#ifndef NODE_TEST_CLUSTER_LIMIT
#define NODE_TEST_CLUSTER_LIMIT 0
#endif
#if NODE_TEST_CLUSTER_LIMIT > 0
#define NODE_CLUSTER_MAX_MEMBERS NODE_TEST_CLUSTER_LIMIT
#else
#define NODE_CLUSTER_MAX_MEMBERS 253
#endif

/* ---- Fault injection for the required tests (0 = off) ----
 * NODE_TEST_DROP_TYPE/COUNT: pretend the first COUNT sends of that type were lost.
 * NODE_TEST_INVALID_PROBES: send this many probes with a bad signature/version first
 *   (this build always probes, even when it already heard a parent).
 * NODE_TEST_HIDE_ROOT: ignore the root's radio so this node must use a relay.
 * NODE_TEST_CLUSTER_LIMIT: see "Clusters" above.
 */
#ifndef NODE_TEST_DROP_TYPE
#define NODE_TEST_DROP_TYPE 0
#endif
#ifndef NODE_TEST_DROP_COUNT
#define NODE_TEST_DROP_COUNT 0
#endif
#ifndef NODE_TEST_INVALID_PROBES
#define NODE_TEST_INVALID_PROBES 0
#endif
#ifndef NODE_TEST_HIDE_ROOT
#define NODE_TEST_HIDE_ROOT 0
#endif

#endif
