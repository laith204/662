/* Convert a struct message to and from the 37-byte radio payload.
 * Each field is written at a fixed offset, least-significant byte first,
 * so the layout never depends on how the compiler arranges the struct.
 *
 * Offset Size Field          Offset Size Field
 *  0     2    'O''Z' signature  16    2    transaction
 *  2     1    version (4)       18    2    value
 *  3     1    type              20    8    uid
 *  4     2    source            28    4    session
 *  6     2    destination       32    1    transmit power, dBm (signed)
 *  8     2    parent            33    1    status
 * 10     2    assigned          34    1    flags
 * 12     1    hop               35    2    link RSSI (signed)
 * 13     1    ttl
 * 14     2    sequence
 */

#include "message.h"

#include <errno.h>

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

/* Checks that apply to every message type. */
static bool fields_valid(const struct message *message)
{
    return message->type >= MESSAGE_PROBE && message->type <= MESSAGE_NETID_RESP &&
           message->status <= MESSAGE_INVALID_PARENT &&
           (message->flags & ~(MESSAGE_FLAG_RSSI_VALID | MESSAGE_FLAG_ADVERTISEMENT)) == 0 &&
           message->uid != 0 && message->session != 0 &&
           message->ttl > 0 && message->ttl <= MESSAGE_MAX_TTL;
}

int message_encode(const struct message *message, uint8_t *buffer, size_t capacity)
{
    if (message == NULL || buffer == NULL) {
        return -EINVAL;
    }
    if (capacity < MESSAGE_WIRE_SIZE) {
        return -EMSGSIZE;
    }
    if (!fields_valid(message)) {
        return -EINVAL;
    }
    buffer[0] = 'O';
    buffer[1] = 'Z';
    buffer[2] = MESSAGE_PROTOCOL_VERSION;
    buffer[3] = (uint8_t)message->type;
    put_le(message->source, &buffer[4], 2);
    put_le(message->destination, &buffer[6], 2);
    put_le(message->parent, &buffer[8], 2);
    put_le(message->assigned, &buffer[10], 2);
    buffer[12] = message->hop;
    buffer[13] = message->ttl;
    put_le(message->sequence, &buffer[14], 2);
    put_le(message->transaction, &buffer[16], 2);
    put_le(message->value, &buffer[18], 2);
    put_le(message->uid, &buffer[20], 8);
    put_le(message->session, &buffer[28], 4);
    buffer[32] = (uint8_t)message->tx_dbm;
    buffer[33] = (uint8_t)message->status;
    buffer[34] = message->flags;
    put_le((uint16_t)message->link_rssi, &buffer[35], 2);
    return 0;
}

/* Returns -EMSGSIZE (wrong length), -EINVAL (bad signature or field), or
 * -EPROTONOSUPPORT (wrong version). *message is only written on success.
 */
int message_decode(const uint8_t *buffer, size_t length, struct message *message)
{
    struct message decoded;

    if (buffer == NULL || message == NULL) {
        return -EINVAL;
    }
    if (length != MESSAGE_WIRE_SIZE) {
        return -EMSGSIZE;
    }
    if (buffer[0] != 'O' || buffer[1] != 'Z') {
        return -EINVAL;
    }
    if (buffer[2] != MESSAGE_PROTOCOL_VERSION) {
        return -EPROTONOSUPPORT;
    }
    decoded.type = (enum message_type)buffer[3];
    decoded.source = (uint16_t)get_le(&buffer[4], 2);
    decoded.destination = (uint16_t)get_le(&buffer[6], 2);
    decoded.parent = (uint16_t)get_le(&buffer[8], 2);
    decoded.assigned = (uint16_t)get_le(&buffer[10], 2);
    decoded.hop = buffer[12];
    decoded.ttl = buffer[13];
    decoded.sequence = (uint16_t)get_le(&buffer[14], 2);
    decoded.transaction = (uint16_t)get_le(&buffer[16], 2);
    decoded.value = (uint16_t)get_le(&buffer[18], 2);
    decoded.uid = get_le(&buffer[20], 8);
    decoded.session = (uint32_t)get_le(&buffer[28], 4);
    decoded.tx_dbm = (int8_t)buffer[32];
    decoded.status = (enum message_status)buffer[33];
    decoded.flags = buffer[34];
    decoded.link_rssi = (int16_t)(int32_t)(int16_t)(uint16_t)get_le(&buffer[35], 2);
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
