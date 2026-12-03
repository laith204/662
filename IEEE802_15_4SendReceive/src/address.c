/* Cluster-head address allocation (the root and every other cluster head).
 * All storage is a fixed array; no heap.
 */

#include "address.h"

#include <errno.h>
#include <string.h>

#include "app_config.h"

void address_init(struct address_pool *pool, uint8_t network)
{
    memset(pool, 0, sizeof(*pool));
    pool->network = network;
}

unsigned int address_count(const struct address_pool *pool)
{
    unsigned int count = 0;
    for (size_t i = 0; i < ADDRESS_CAPACITY; i++) {
        if (pool->records[i].state != ADDRESS_FREE) {
            count++;
        }
    }
    return count;
}

bool address_pool_full(const struct address_pool *pool)
{
    return address_count(pool) >= NODE_CLUSTER_MAX_MEMBERS;
}

struct address_record *address_find(struct address_pool *pool, uint16_t address)
{
    if (pool->network == 0 || ADDRESS_NETWORK(address) != pool->network ||
        ADDRESS_NODE(address) < 1 || ADDRESS_NODE(address) > ADDRESS_CAPACITY) {
        return NULL;
    }
    struct address_record *record = &pool->records[(address & 0xffu) - 1u];
    return record->state == ADDRESS_FREE ? NULL : record;
}

struct address_record *address_find_uid(struct address_pool *pool, uint64_t uid)
{
    for (size_t i = 0; i < ADDRESS_CAPACITY; i++) {
        if (pool->records[i].state != ADDRESS_FREE && pool->records[i].uid == uid) {
            return &pool->records[i];
        }
    }
    return NULL;
}

void address_release(struct address_record *record)
{
    memset(record, 0, sizeof(*record));
}

bool address_owned_by(const struct address_record *record, const struct message *message)
{
    return record != NULL && record->state != ADDRESS_FREE &&
           record->uid == message->uid && record->session == message->session &&
           record->transaction == message->transaction;
}

/* 1. Same board, same boot, same join attempt -> duplicate, reuse the record.
 * 2. Same board, new attempt (rejoin or reboot) -> give it its old address again.
 * 3. New board -> lowest FREE address. A PENDING address is never handed out,
 *    so two boards joining at the same time always get different addresses.
 *    If the cluster already has NODE_CLUSTER_MAX_MEMBERS members it is full.
 */
int address_reserve(struct address_pool *pool, const struct message *request,
                    uint16_t next_hop, uint64_t now_ms,
                    struct address_record **record, bool *duplicate)
{
    struct address_record *slot = address_find_uid(pool, request->uid);
    uint16_t address = 0;

    *duplicate = false;
    if (slot != NULL && address_owned_by(slot, request)) {
        slot->next_hop = next_hop;
        *duplicate = true;
        *record = slot;
        return 0;
    }
    if (slot != NULL) {
        address = slot->address;
    } else if (address_pool_full(pool)) {
        return -ENOSPC;
    } else {
        for (size_t i = 0; i < ADDRESS_CAPACITY; i++) {
            if (pool->records[i].state == ADDRESS_FREE) {
                slot = &pool->records[i];
                address = MAKE_ADDRESS(pool->network, i + 1u);
                break;
            }
        }
        if (slot == NULL) {
            return -ENOSPC;
        }
    }

    memset(slot, 0, sizeof(*slot));
    slot->state = ADDRESS_PENDING;
    slot->address = address;
    slot->parent = request->parent;
    slot->next_hop = next_hop;
    slot->hop = request->hop;
    slot->uid = request->uid;
    slot->session = request->session;
    slot->transaction = request->transaction;
    slot->deadline_ms = now_ms + NODE_PENDING_MS;
    slot->next_response_ms = now_ms;
    slot->expected_sequence = 1;
    *record = slot;
    return 0;
}
