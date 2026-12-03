/* Board operations used by the protocol: send, address, power, and logging.
 * main.c carries out these requests through the radio and RTT interfaces.
 */

#ifndef PLATFORM_H
#define PLATFORM_H

#include <stddef.h>
#include <stdint.h>

struct node;

/* Send returns 0 for local TX completion, not root delivery. The nRF adapter
 * preserves -ENOMSG for a missing/invalid MAC ACK, distinct from local setup,
 * queue, and power-setting errors. A matched application reply is still needed.
 */
int platform_send(struct node *node, const uint8_t *data, size_t length,
                  uint16_t destination);
int platform_set_address(struct node *node, uint16_t address);
int platform_set_tx_power(struct node *node, int16_t dbm);
void platform_log(struct node *node, const char *line);
/* A random number (the board uses Zephyr's sys_rand32_get()). */
uint32_t platform_random(struct node *node);

#endif
