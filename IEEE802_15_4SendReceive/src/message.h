/* The application packet: message types, addresses, and the wire format
 * (a 12-byte common header plus a body that depends on the type).
 * Every board uses message_encode()/message_decode() so all of them agree on
 * the same byte layout. The full table is in docs/PROTOCOL.md.
 */

#ifndef MESSAGE_H
#define MESSAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Message type numbers from the assignment. Do not renumber. */
enum message_type {
    MESSAGE_PROBE = 1,         /* Unregistered node: "is anyone there?" */
    MESSAGE_HEARTBEAT = 2,     /* Probe reply, or a parent's "I'm alive" broadcast. */
    MESSAGE_JOIN_REQ = 3,      /* Node asks the root (through a parent) for an address. */
    MESSAGE_JOIN_RESP = 4,     /* Root assigns an address (or refuses). */
    MESSAGE_JOIN_ACK = 5,      /* Node confirms it applied the address. */
    MESSAGE_DATA = 6,          /* Sensor reading travelling to the root. */
    MESSAGE_NETID_REQ = 7,     /* Router asks the root for a new network ID (new cluster). */
    MESSAGE_NETID_RESP = 8,    /* Root gives out the network ID (or refuses). */
};

/* Result carried in a JOIN_RESP. */
enum message_status {
    MESSAGE_OK = 0,
    MESSAGE_ADDRESS_EXHAUSTED = 1, /* Cluster full, or the root has no network IDs left. */
    MESSAGE_INVALID_PARENT = 2,    /* The parent named in the request cannot be used. */
};

/* HEARTBEAT flag bits. */
#define MESSAGE_FLAG_ACCEPTING 1   /* A joiner may pick us: a cluster head with room, or a member. */
#define MESSAGE_FLAG_CONNECTED 2   /* We have a working path to the root. */
#define MESSAGE_FLAG_PROBE_REPLY 4 /* Answer to one PROBE (adds the prober's uid and its RSSI). */
#define MESSAGE_FLAG_ALL (MESSAGE_FLAG_ACCEPTING | MESSAGE_FLAG_CONNECTED | MESSAGE_FLAG_PROBE_REPLY)

/* link_rssi value that means "not measured". */
#define MESSAGE_RSSI_NONE 127

/* Address = network:node packed into 16 bits, e.g. 1:254 is 0x01FE.
 * Node 254 of every network is its cluster head: 1:254 is the root (cluster
 * head of network 1), 2:254 the cluster head of network 2, and so on.
 * Members of network N get N:1 .. N:253 from their cluster head.
 */
#define MAKE_ADDRESS(network, node) \
    ((uint16_t)((((uint16_t)(network) & 0xffu) << 8) | ((uint16_t)(node) & 0xffu)))
#define ADDRESS_NETWORK(address) ((uint8_t)((address) >> 8))
#define ADDRESS_NODE(address) ((uint8_t)((address) & 0xffu))
#define CLUSTERHEAD_NODE 254
#define ROOT_NETWORK 1
#define ROOT_ADDRESS MAKE_ADDRESS(ROOT_NETWORK, CLUSTERHEAD_NODE)
#define BROADCAST_ADDRESS 0xffffu  /* 255:255 */
#define UNASSIGNED_ADDRESS 0xfffeu /* 255:254, used before the root assigns one. */

#define MESSAGE_PROTOCOL_VERSION 5
#define MESSAGE_HEADER_SIZE 12
#define MESSAGE_MAX_SIZE 31   /* Largest packet (HEARTBEAT probe reply, JOIN_RESP, DATA). */
#define MESSAGE_MAX_TTL 16

/* One C struct for every type keeps the protocol code simple. Only some
 * fields travel in each type (see message.c); the decoder sets the others
 * to 0, or to UNASSIGNED_ADDRESS for addresses.
 *
 * Common header (every type): type, source, destination, sequence, ttl, tx_dbm.
 */
struct message {
    enum message_type type;
    uint16_t source;       /* Who created the message (kept when relayed). */
    uint16_t destination;  /* Final destination (not the next radio hop). */
    uint16_t sequence;     /* Duplicate detection; DATA: sample number; periodic HEARTBEAT: its own counter. */
    uint8_t ttl;           /* Hops left before a relayed message is dropped. */
    int8_t tx_dbm;         /* Transmit power this packet was sent at (filled in by send_message). */

    /* Body fields, depending on the type. */
    uint16_t parent;       /* HEARTBEAT, DATA: sender's parent. JOIN_REQ: the chosen parent (= destination). */
    uint16_t assigned;     /* JOIN_RESP: address given. NETID_RESP: the new cluster head N:254. */
    uint8_t hop;           /* Distance from the root (root = 0) of the board the message is about. */
    uint16_t transaction;  /* Same number on every retry of one join attempt. */
    uint16_t value;        /* DATA: sensor value. */
    uint64_t uid;          /* Hardware ID of the board the message is about (probe reply: the prober). */
    uint32_t session;      /* Random number picked at boot; tells reboots apart. */
    enum message_status status; /* JOIN_RESP, NETID_RESP. */
    uint8_t flags;         /* HEARTBEAT: MESSAGE_FLAG_*. */
    int16_t link_rssi;     /* Probe reply: RSSI of the probe. JOIN_RESP: RSSI of the JOIN_REQ. */
};

/* Returns the number of bytes written (> 0), or a negative error. */
int message_encode(const struct message *message, uint8_t *buffer, size_t capacity);
/* Wire size of a message of this type (flags matter for HEARTBEAT); 0 if unknown. */
size_t message_size(enum message_type type, uint8_t flags);
int message_decode(const uint8_t *buffer, size_t length, struct message *message);
const char *message_type_name(enum message_type type);
/* True for any address a non-root board can be given: N:1 .. N:253 (members)
 * and N:254 for N >= 2 (cluster heads), with N from 1 to 254.
 */
bool message_node_address_valid(uint16_t address);
/* True for the root or an assignable node address. */
bool message_address_valid(uint16_t address);

#endif
