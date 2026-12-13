/* Convert a struct message to and from the radio payload.
 * Each field is written at a fixed offset, least-significant byte first,
 * so the layout never depends on how the compiler arranges the struct.
 *
 * Common header, every type (12 bytes):
 *   Offset Size Field
 *    0     2    'O''Z' signature
 *    2     1    version (5)
 *    3     1    type
 *    4     2    source
 *    6     2    destination
 *    8     2    sequence
 *   10     1    ttl
 *   11     1    transmit power, dBm (signed)
 *
 * Body, from offset 12 (sizes in bytes):
 *   PROBE       uid 8, session 4                                       -> 24
 *   HEARTBEAT   parent 2, hop 1, flags 1, session 4, transaction 2     -> 22
 *               probe reply also: prober uid 8, probe RSSI 1           -> 31
 *   JOIN_REQ    hop 1, uid 8, session 4, transaction 2                 -> 27
 *   JOIN_RESP   assigned 2, hop 1, status 1, RSSI 1,                   -> 31
 *   NETID_RESP  uid 8, session 4, transaction 2
 *   JOIN_ACK    hop 1, uid 8, session 4, transaction 2                 -> 27
 *   NETID_REQ
 *   DATA        parent 2, hop 1, value 2, uid 8, session 4, transaction 2 -> 31
 */

#include "message.h"

#include <errno.h>
#include <string.h>

static void put_le(uint64_t value, uint8_t *buffer, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        buffer[i] = (uint8_t)(value >> (8u * i));
    }
}

static uint64_t get_le(const uint8_t *buffer, size_t count)
{
    uint64_t value = 0;
    for (size_t i = 0; i < count; i++) {
        value |= (uint64_t)buffer[i] << (8u * i);
    }
    return value;
}

/* RSSI travels as one signed byte; MESSAGE_RSSI_NONE (127) = not measured. */
static uint8_t rssi_byte(int16_t rssi)
{
    if (rssi >= MESSAGE_RSSI_NONE) {
        return (uint8_t)MESSAGE_RSSI_NONE;
    }
    if (rssi < -128) {
        rssi = -128;
    }
    return (uint8_t)(int8_t)rssi;
}

bool message_node_address_valid(uint16_t address)
{
    uint8_t network = ADDRESS_NETWORK(address);
    uint8_t node = ADDRESS_NODE(address);
    return network >= 1 && network <= 254 && node >= 1 && node <= CLUSTERHEAD_NODE &&
           address != ROOT_ADDRESS;
}

bool message_address_valid(uint16_t address)
{
    return address == ROOT_ADDRESS || message_node_address_valid(address);
}

size_t message_size(enum message_type type, uint8_t flags)
{
    switch (type) {
    case MESSAGE_PROBE:
        return MESSAGE_HEADER_SIZE + 12u;
    case MESSAGE_HEARTBEAT:
        return MESSAGE_HEADER_SIZE + 10u + ((flags & MESSAGE_FLAG_PROBE_REPLY) != 0 ? 9u : 0u);
    case MESSAGE_JOIN_REQ:
    case MESSAGE_JOIN_ACK:
    case MESSAGE_NETID_REQ:
        return MESSAGE_HEADER_SIZE + 15u;
    case MESSAGE_JOIN_RESP:
    case MESSAGE_NETID_RESP:
        return MESSAGE_HEADER_SIZE + 19u;
    case MESSAGE_DATA:
        return MESSAGE_HEADER_SIZE + 19u;
    default:
        return 0;
    }
}

/* Checks that apply to every message type. */
static bool fields_valid(const struct message *message)
{
    bool has_uid = message->type != MESSAGE_HEARTBEAT ||
                   (message->flags & MESSAGE_FLAG_PROBE_REPLY) != 0;

    return message->type >= MESSAGE_PROBE && message->type <= MESSAGE_NETID_RESP &&
           message->status <= MESSAGE_INVALID_PARENT &&
           (message->flags & ~MESSAGE_FLAG_ALL) == 0 &&
           (!has_uid || message->uid != 0) && message->session != 0 &&
           message->ttl > 0 && message->ttl <= MESSAGE_MAX_TTL;
}

/* The uid, session and transaction block used by the JOIN and NETID types. */
static void put_identity(const struct message *message, uint8_t *body)
{
    put_le(message->uid, &body[0], 8);
    put_le(message->session, &body[8], 4);
    put_le(message->transaction, &body[12], 2);
}

static void get_identity(const uint8_t *body, struct message *message)
{
    message->uid = get_le(&body[0], 8);
    message->session = (uint32_t)get_le(&body[8], 4);
    message->transaction = (uint16_t)get_le(&body[12], 2);
}

int message_encode(const struct message *message, uint8_t *buffer, size_t capacity)
{
    if (message == NULL || buffer == NULL) {
        return -EINVAL;
    }
    if (!fields_valid(message)) {
        return -EINVAL;
    }
    size_t size = message_size(message->type, message->flags);
    if (capacity < size) {
        return -EMSGSIZE;
    }
    uint8_t *body = &buffer[MESSAGE_HEADER_SIZE];

    buffer[0] = 'O';
    buffer[1] = 'Z';
    buffer[2] = MESSAGE_PROTOCOL_VERSION;
    buffer[3] = (uint8_t)message->type;
    put_le(message->source, &buffer[4], 2);
    put_le(message->destination, &buffer[6], 2);
    put_le(message->sequence, &buffer[8], 2);
    buffer[10] = message->ttl;
    buffer[11] = (uint8_t)message->tx_dbm;

    switch (message->type) {
    case MESSAGE_PROBE:
        put_le(message->uid, &body[0], 8);
        put_le(message->session, &body[8], 4);
        break;
    case MESSAGE_HEARTBEAT:
        put_le(message->parent, &body[0], 2);
        body[2] = message->hop;
        body[3] = message->flags;
        put_le(message->session, &body[4], 4);
        put_le(message->transaction, &body[8], 2);
        if ((message->flags & MESSAGE_FLAG_PROBE_REPLY) != 0) {
            put_le(message->uid, &body[10], 8);
            body[18] = rssi_byte(message->link_rssi);
        }
        break;
    case MESSAGE_JOIN_REQ:
    case MESSAGE_JOIN_ACK:
    case MESSAGE_NETID_REQ:
        body[0] = message->hop;
        put_identity(message, &body[1]);
        break;
    case MESSAGE_JOIN_RESP:
    case MESSAGE_NETID_RESP:
        put_le(message->assigned, &body[0], 2);
        body[2] = message->hop;
        body[3] = (uint8_t)message->status;
        body[4] = rssi_byte(message->link_rssi);
        put_identity(message, &body[5]);
        break;
    case MESSAGE_DATA:
        put_le(message->parent, &body[0], 2);
        body[2] = message->hop;
        put_le(message->value, &body[3], 2);
        put_identity(message, &body[5]);
        break;
    }
    return (int)size;
}

/* Returns -EMSGSIZE (wrong length for its type), -EINVAL (bad signature,
 * type or field), or -EPROTONOSUPPORT (wrong version).
 * *message is only written on success.
 */
int message_decode(const uint8_t *buffer, size_t length, struct message *message)
{
    struct message decoded;

    if (buffer == NULL || message == NULL) {
        return -EINVAL;
    }
    if (length < MESSAGE_HEADER_SIZE) {
        return -EMSGSIZE;
    }
    if (buffer[0] != 'O' || buffer[1] != 'Z') {
        return -EINVAL;
    }
    if (buffer[2] != MESSAGE_PROTOCOL_VERSION) {
        return -EPROTONOSUPPORT;
    }
    memset(&decoded, 0, sizeof(decoded));
    decoded.type = (enum message_type)buffer[3];
    decoded.source = (uint16_t)get_le(&buffer[4], 2);
    decoded.destination = (uint16_t)get_le(&buffer[6], 2);
    decoded.sequence = (uint16_t)get_le(&buffer[8], 2);
    decoded.ttl = buffer[10];
    decoded.tx_dbm = (int8_t)buffer[11];
    decoded.parent = UNASSIGNED_ADDRESS;
    decoded.assigned = UNASSIGNED_ADDRESS;
    decoded.status = MESSAGE_OK;
    decoded.link_rssi = MESSAGE_RSSI_NONE;

    /* HEARTBEAT size depends on its flags byte (offset 15). */
    uint8_t flags = length > MESSAGE_HEADER_SIZE + 3u ? buffer[MESSAGE_HEADER_SIZE + 3u] : 0;
    size_t size = message_size(decoded.type, flags);
    if (size == 0) {
        return -EINVAL; /* Unknown type. */
    }
    if (length != size) {
        return -EMSGSIZE;
    }
    const uint8_t *body = &buffer[MESSAGE_HEADER_SIZE];

    switch (decoded.type) {
    case MESSAGE_PROBE:
        decoded.uid = get_le(&body[0], 8);
        decoded.session = (uint32_t)get_le(&body[8], 4);
        break;
    case MESSAGE_HEARTBEAT:
        decoded.parent = (uint16_t)get_le(&body[0], 2);
        decoded.hop = body[2];
        decoded.flags = body[3];
        decoded.session = (uint32_t)get_le(&body[4], 4);
        decoded.transaction = (uint16_t)get_le(&body[8], 2);
        if ((decoded.flags & MESSAGE_FLAG_PROBE_REPLY) != 0) {
            decoded.uid = get_le(&body[10], 8);
            decoded.link_rssi = (int8_t)body[18];
        }
        break;
    case MESSAGE_JOIN_REQ:
    case MESSAGE_JOIN_ACK:
    case MESSAGE_NETID_REQ:
        decoded.hop = body[0];
        get_identity(&body[1], &decoded);
        if (decoded.type == MESSAGE_JOIN_REQ) {
            decoded.parent = decoded.destination; /* A joiner sends it to the parent it chose. */
        }
        break;
    case MESSAGE_JOIN_RESP:
    case MESSAGE_NETID_RESP:
        decoded.assigned = (uint16_t)get_le(&body[0], 2);
        decoded.hop = body[2];
        decoded.status = (enum message_status)body[3];
        decoded.link_rssi = (int8_t)body[4];
        get_identity(&body[5], &decoded);
        break;
    case MESSAGE_DATA:
        decoded.parent = (uint16_t)get_le(&body[0], 2);
        decoded.hop = body[2];
        decoded.value = (uint16_t)get_le(&body[3], 2);
        get_identity(&body[5], &decoded);
        break;
    }
    if (!fields_valid(&decoded)) {
        return -EINVAL;
    }
    *message = decoded;
    return 0;
}

const char *message_type_name(enum message_type type)
{
    switch (type) {
    case MESSAGE_PROBE: return "PROBE";
    case MESSAGE_HEARTBEAT: return "HEARTBEAT";
    case MESSAGE_JOIN_REQ: return "JOIN_REQ";
    case MESSAGE_JOIN_RESP: return "JOIN_RESP";
    case MESSAGE_JOIN_ACK: return "JOIN_ACK";
    case MESSAGE_DATA: return "DATA";
    case MESSAGE_NETID_REQ: return "NETID_REQ";
    case MESSAGE_NETID_RESP: return "NETID_RESP";
    default: return "UNKNOWN";
    }
}
