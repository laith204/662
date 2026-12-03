/* Boundary between the protocol and the Zephyr radio implementation.
 * Call these functions from the application thread. Receive callbacks are
 * internal to radio.c and hand data over through its bounded queue.
 */

#ifndef RADIO_H
#define RADIO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Receive-buffer capacity; usable payload depends on MAC framing. */
#define RADIO_FRAME_CAPACITY 127

struct radio_frame {
    uint8_t data[RADIO_FRAME_CAPACITY]; /* Copied application bytes, not a retained net_pkt pointer. */
    size_t length; /* Number of valid bytes in data[]. */
    uint16_t mac_source; /* Immediate sender's short MAC, when available. */
    bool mac_source_available; /* False for extended-source frames before assignment. */
    int16_t rssi_dbm; /* Signal strength measured by this receiving radio. */
    bool rssi_available; /* False means unknown; do not interpret zero as measured. */
};

/* Status returns use 0 or negative errno values. radio_receive() can time out
 * normally without receiving a frame. Payload bytes are opaque to the radio.
 */
/* Every node sends and receives; initialization always prepares both. */
int radio_init(uint16_t short_address);
int radio_send(const uint8_t *data, size_t length, uint16_t destination);
int radio_receive(struct radio_frame *frame, uint32_t timeout_ms);
/* Recreate endpoint bindings after the interface changes address format. */
int radio_set_address(uint16_t short_address);
/* Apply runtime dBm without disassociating/rebinding; rejects an in-flight TX. */
int radio_set_tx_power(int16_t dbm);
void radio_close(void);

#endif /* RADIO_H */
