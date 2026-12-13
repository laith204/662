/* Functions shared between node.c, discovery.c, join.c, cluster.c and data.c.
 * main.c only uses node.h.
 */

#ifndef NODE_INTERNAL_H
#define NODE_INTERNAL_H

#include "node.h"

/* node.c */
void node_log(struct node *node, const char *format, ...);
void set_state(struct node *node, enum node_state next);
uint32_t jitter(struct node *node, uint32_t maximum);
struct message new_message(struct node *node, enum message_type type);
int16_t listening_power(const struct node *node);
int send_message(struct node *node, const struct message *message, uint16_t mac_destination);
int forward_message(struct node *node, const struct message *message, uint16_t next_hop);
int change_address(struct node *node, uint16_t address);
void rejoin(struct node *node, const char *reason);
void parent_lost(struct node *node, const char *reason);
void repair_done(struct node *node);
bool is_registered(const struct node *node);
bool is_clusterhead(const struct node *node);
bool came_from(const struct node_rx *rx, uint16_t address);

/* discovery.c */
int16_t uplink_power_for_loss(int loss_db);
void discovery_start(struct node *node);
void discovery_tick(struct node *node);
void heartbeat_tick(struct node *node);
int on_probe(struct node *node, const struct message *message, const struct node_rx *rx);
int on_heartbeat(struct node *node, const struct message *message, const struct node_rx *rx);

/* join.c */
void join_start(struct node *node);
void join_tick(struct node *node);
void clusterhead_join_tick(struct node *node);
int send_join_failure(struct node *node, const struct message *request,
                      uint16_t next_hop, enum message_status status);
struct join_route *find_route(struct node *node, const struct message *message);
bool remember_route(struct node *node, const struct message *request, uint16_t next_hop);
int on_join_request(struct node *node, const struct message *message, const struct node_rx *rx);
int on_join_response(struct node *node, const struct message *message, const struct node_rx *rx);
int on_join_ack(struct node *node, const struct message *message, const struct node_rx *rx);

/* cluster.c */
int start_new_cluster(struct node *node, const struct message *join_request,
                      const struct node_rx *rx);
void clusterhead_confirmed(struct node *node, const struct message *ack);
void root_network_tick(struct node *node);
int network_heard(struct node *node, const struct message *message);
struct network_record *network_find(struct node *node, uint8_t network);
int on_netid_request(struct node *node, const struct message *message, const struct node_rx *rx);
int on_netid_response(struct node *node, const struct message *message, const struct node_rx *rx);

/* data.c */
void data_tick(struct node *node);
void clusterhead_data_tick(struct node *node);
void root_status_tick(struct node *node);
int on_data(struct node *node, const struct message *message, const struct node_rx *rx);

#endif
