/* A cluster head's address table. The root is the cluster head of network 1;
 * every other cluster head N:254 has one too. Slot i holds address N:(i+1),
 * so N:1 .. N:253.
 *
 *   FREE  --JOIN_REQ-->  PENDING  --JOIN_ACK-->  ACTIVE
 *     ^                     |                       |
 *     +----- timeout -------+------ no DATA --------+
 */

#ifndef ADDRESS_H
#define ADDRESS_H

#include <stdbool.h>
#include <stdint.h>

#include "message.h"

#define ADDRESS_CAPACITY 253

enum address_state {
    ADDRESS_FREE = 0,  /* Zeroed memory is a free slot. */
    ADDRESS_PENDING,   /* Offered in a JOIN_RESP, waiting for JOIN_ACK. */
    ADDRESS_ACTIVE,    /* Acknowledged; node is part of the tree. */
};

struct address_record {
    enum address_state state;
    uint16_t address;
    uint16_t parent;          /* The node's parent in the tree. */
    uint16_t next_hop;        /* Radio hop to reach it (always broadcast: members are direct children). */
    uint8_t hop;              /* Its distance from the root. */
    uint64_t uid;             /* Which physical board owns this address. */
    uint32_t session;         /* Its boot session. */
    uint16_t transaction;     /* The join attempt this address was given for. */
    uint64_t deadline_ms;     /* PENDING: give up on the ACK. ACTIVE: no DATA since. */
    uint64_t next_response_ms;/* When to resend the JOIN_RESP while PENDING. */
    uint8_t responses;        /* How many JOIN_RESPs were sent. */
    int16_t request_rssi;     /* RSSI of its JOIN_REQ, sent back in the JOIN_RESP. */
    uint16_t expected_sequence; /* Next DATA sample number the root expects. */
    uint32_t received;        /* DATA samples received. */
    uint32_t missing;         /* DATA samples that never arrived. */
};

struct address_pool {
    uint8_t network;          /* Which network these addresses belong to (0 = none). */
    struct address_record records[ADDRESS_CAPACITY];
};

void address_init(struct address_pool *pool, uint8_t network);
/* PENDING + ACTIVE records, i.e. members of this cluster. */
unsigned int address_count(const struct address_pool *pool);
/* True when NODE_CLUSTER_MAX_MEMBERS members are already in the cluster. */
bool address_pool_full(const struct address_pool *pool);
struct address_record *address_find(struct address_pool *pool, uint16_t address);
struct address_record *address_find_uid(struct address_pool *pool, uint64_t uid);
/* Reserve an address for a JOIN_REQ. *duplicate is true when this is a retry
 * of a request already handled (same uid, session and transaction): the
 * original record is returned and nothing new is allocated.
 * Returns 0, or -ENOSPC when the cluster is full (NODE_CLUSTER_MAX_MEMBERS).
 */
int address_reserve(struct address_pool *pool, const struct message *request,
                    uint16_t next_hop, uint64_t now_ms,
                    struct address_record **record, bool *duplicate);
void address_release(struct address_record *record);
/* Does this message come from the board and join attempt that owns the record? */
bool address_owned_by(const struct address_record *record, const struct message *message);

#endif
