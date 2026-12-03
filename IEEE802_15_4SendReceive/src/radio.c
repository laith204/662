/* Zephyr-specific radio I/O. This module does not interpret OZ messages.
 * TX and RX use separate endpoints. RX callbacks copy packets into a queue;
 * main.c removes those copies and passes them to the state machine.
 * Keep SDK address/association handling here instead of mixing it into node.c.
 */

#include "radio.h"

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/ethernet.h>
#include <zephyr/net/ieee802154.h>
#include <zephyr/net/ieee802154_mgmt.h>
#include <zephyr/net/ieee802154_radio.h>
#include <zephyr/net/ieee802154_pkt.h>
#include <zephyr/net/net_context.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_mgmt.h>
#include <zephyr/net/net_pkt.h>
#include <zephyr/net/socket.h>
#include <zephyr/sys/byteorder.h>

#include "app_config.h"

LOG_MODULE_REGISTER(radio, LOG_LEVEL_INF);

/* Private module state: static here gives these variables file scope and
 * storage for the lifetime of the program. The protocol sees only radio.h.
 */
static struct net_if *iface; /* Zephyr's network interface for our radio. NULL when closed. */
static struct net_context *receive_context; /* Owns the receive callback binding. */
static struct net_context *transmit_context; /* Separate, TX-only endpoint. */
static int transmit_status; /* Result published by the latest TX callback. */
/* idle: one TX slot. done: completion notification for the waiting sender.
 * The callback can release a semaphore even though it runs on another thread.
 */
K_SEM_DEFINE(transmit_idle, 1, 1);
K_SEM_DEFINE(transmit_done, 0, 1);
static uint16_t current_address; /* Last init/rebind address, used for rollback. */
static int16_t current_power_dbm = IEEE802154_TX_POWER_DBM;

/* Queue whole copies so Zephyr can release the original packet immediately. */
K_MSGQ_DEFINE(receive_queue, sizeof(struct radio_frame), RX_QUEUE_DEPTH, 4);

/* Ask the radio driver to set transmit power in dBm.
 * Also used when Zephyr's network-management request cannot change power.
 */
static int apply_tx_power(int16_t dbm)
{
    /* Find the hardware device and the IEEE 802.15.4 operations its driver provides. */
    const struct device *device = net_if_get_device(iface);
    if (device == NULL || device->api == NULL) {
        return -ENODEV;
    }
    const struct ieee802154_radio_api *api =
        (const struct ieee802154_radio_api *)device->api;
    if (api->set_txpower == NULL) {
        return -ENOTSUP;
    }
    return api->set_txpower(device, dbm);
}

/* Runtime management changes are locked by PAN association in the pinned SDK.
 * Use the same direct driver API as startup, while holding the idle-TX slot.
 * Never change power underneath a queued frame after a completion timeout.
 */
int radio_set_tx_power(int16_t dbm)
{
    int ret;

    if (iface == NULL) {
        return -ENOTCONN;
    }
    if (!net_if_is_up(iface)) {
        return -ENETDOWN;
    }
    if (k_sem_take(&transmit_idle, K_NO_WAIT) != 0) {
        return -EBUSY;
    }
    ret = apply_tx_power(dbm);
    if (ret == 0) {
        current_power_dbm = dbm;
    }
    k_sem_give(&transmit_idle);
    return ret;
}

/* Configure a stopped interface in SDK-safe order: disassociate, set channel/PAN/
 * power, assign the requested short address, then start the radio.
 */
static int configure_interface(uint16_t short_address)
{
    uint16_t value;
    int16_t power = current_power_dbm;
    int ret;

    /* Stop an active interface before changing its radio settings. */
    if (net_if_is_up(iface)) {
        ret = net_if_down(iface);
        if (ret != 0) {
            return ret;
        }
    }

    /* Clear association so Zephyr permits configuration changes; stopping alone
     * is insufficient, even with address 0xfffe. Restore the cleared PAN ID below.
     */
    value = IEEE802154_SHORT_ADDRESS_NOT_ASSOCIATED;
    ret = net_mgmt(NET_REQUEST_IEEE802154_SET_SHORT_ADDR, iface,
                   &value, sizeof(value));
    if (ret != 0) {
        LOG_ERR("Clear association failed: %d", ret);
        return ret;
    }

    /* net_mgmt applies settings to this interface; this request selects the radio channel. */
    value = IEEE802154_CHANNEL;
    ret = net_mgmt(NET_REQUEST_IEEE802154_SET_CHANNEL, iface,
                   &value, sizeof(value));
    if (ret != 0) {
        LOG_ERR("SET_CHANNEL failed: %d", ret);
        return ret;
    }

    /* The PAN ID identifies our network; communicating nodes must use the same ID. */
    value = IEEE802154_PAN_ID;
    ret = net_mgmt(NET_REQUEST_IEEE802154_SET_PAN_ID, iface,
                   &value, sizeof(value));
    if (ret != 0) {
        LOG_ERR("SET_PAN_ID failed: %d", ret);
        return ret;
    }

    /* Setting a short address associates with the PAN and locks subsequent
     * management parameter changes, so configure power before that step.
     */
    ret = net_mgmt(NET_REQUEST_IEEE802154_SET_TX_POWER, iface,
                   &power, sizeof(power));
    if (ret != 0) {
        LOG_WRN("SET_TX_POWER management failed: %d; trying radio API", ret);
        ret = apply_tx_power(power);
        if (ret != 0) {
            return ret;
        }
    }

    /* Set this node's own MAC short address, used to recognize incoming unicasts. */
    value = short_address;
    ret = net_mgmt(NET_REQUEST_IEEE802154_SET_SHORT_ADDR, iface,
                   &value, sizeof(value));
    if (ret != 0) {
        LOG_ERR("SET_SHORT_ADDR failed: %d", ret);
        return ret;
    }

    /* Start the interface, then reapply the requested power after radio startup. */
    ret = net_if_up(iface);
    if (ret == 0) {
        ret = apply_tx_power(power);
    }
    if (ret == 0) {
        LOG_INF("Interface UP: channel=%u PAN=0x%04X address=0x%04X TX=%d dBm",
                (unsigned int)IEEE802154_CHANNEL,
                (unsigned int)IEEE802154_PAN_ID,
                (unsigned int)short_address, (int)power);
    }
    return ret;
}

/* Describe a link-layer endpoint: which packet family, protocol, and interface.
 * This address structure is for Zephyr; it is not part of our OZ message payload.
 */
static void local_socket_address(struct sockaddr_ll *address)
{
    memset(address, 0, sizeof(*address));
    address->sll_family = AF_PACKET; /* Use link-layer addressing rather than IP. */
    address->sll_protocol = htons(ETH_P_IEEE802154); /* Protocol ID in network byte order. */
    address->sll_ifindex = net_if_get_by_iface(iface); /* Index of our radio interface. */
}

/* Allocate a software endpoint for sending through our radio.
 * Protocol zero keeps incoming packet copies out of this TX-only endpoint.
 */
static int create_transmit_context(void)
{
    struct sockaddr_ll local;
    int ret;

    /* AF_PACKET selects link-layer packets; SOCK_DGRAM lets Zephyr build MAC headers.
     * net_context_get allocates an endpoint and stores its handle in transmit_context.
     */
    ret = net_context_get(AF_PACKET, SOCK_DGRAM, 0, &transmit_context);
    if (ret != 0) {
        return ret;
    }
    local_socket_address(&local);
    local.sll_protocol = 0;
    /* Bind this endpoint to our radio interface; each send supplies its destination. */
    return net_context_bind(transmit_context,
                            (const struct sockaddr *)&local, sizeof(local));
}

/* Network-stack callback: publish completion status and release the in-flight slot.
 */
static void transmit_complete(struct net_context *context, int status,
                               void *user_data)
{
    ARG_UNUSED(context);
    ARG_UNUSED(user_data);
    transmit_status = status;
    k_sem_give(&transmit_done);
    k_sem_give(&transmit_idle);
}

/* Network-stack callback: copy payload and available link metadata into our queue.
 * Always release Zephyr's packet afterward; the application must use the copy,
 * not retain a packet pointer or mutate protocol state from this callback.
 */
static void packet_receive_callback(struct net_context *context,
                                    struct net_pkt *pkt,
                                    union net_ip_header *ip_hdr,
                                    union net_proto_header *proto_hdr,
                                    int status, void *user_data)
{
    struct radio_frame frame = {0};
    struct net_linkaddr *source;
    size_t length;

    ARG_UNUSED(context);
    ARG_UNUSED(ip_hdr);
    ARG_UNUSED(proto_hdr);
    ARG_UNUSED(user_data);

    if (status != 0 || pkt == NULL) {
        if (pkt != NULL) {
            net_pkt_unref(pkt);
        }
        return;
    }

    /* Read signal strength and the immediate sender from Zephyr's packet metadata. */
    frame.mac_source = 0xffff;
    frame.rssi_dbm = net_pkt_ieee802154_rssi_dbm(pkt);
    frame.rssi_available =
        frame.rssi_dbm != IEEE802154_MAC_RSSI_DBM_UNDEFINED;

    source = net_pkt_lladdr_src(pkt);
    if (source != NULL && source->len == IEEE802154_SHORT_ADDR_LENGTH) {
        frame.mac_source = sys_get_be16(source->addr);
        frame.mac_source_available = true;
    }

    length = net_pkt_get_len(pkt);
    if (length > sizeof(frame.data)) {
        LOG_WRN("Oversized frame dropped: %u bytes", (unsigned int)length);
        net_pkt_unref(pkt);
        return;
    }

    /* Copy the payload into our queue without waiting; main.c processes it later. */
    net_pkt_cursor_init(pkt);
    if (net_pkt_read(pkt, frame.data, length) == 0) {
        frame.length = length;
        if (k_msgq_put(&receive_queue, &frame, K_NO_WAIT) != 0) {
            LOG_WRN("RX queue full; frame dropped");
        }
    }
    /* Release Zephyr's packet storage, including when copying or queueing failed. */
    net_pkt_unref(pkt);
}

/* Prepare a software endpoint for incoming IEEE 802.15.4 payloads.
 * Zephyr calls packet_receive_callback when a packet arrives on this endpoint.
 */
static int create_receive_context(void)
{
    struct sockaddr_ll local;
    int ret;

    /* Allocate an endpoint that accepts IEEE 802.15.4 packets from the link layer. */
    ret = net_context_get(AF_PACKET, SOCK_DGRAM, ETH_P_IEEE802154,
                          &receive_context);
    if (ret != 0) {
        return ret;
    }

    /* Register the receive handler. K_NO_WAIT returns without waiting for a packet. */
    ret = net_context_recv(receive_context, packet_receive_callback,
                           K_NO_WAIT, NULL);
    if (ret != 0) {
        return ret;
    }

    local_socket_address(&local);
    /* Attach reception to our radio interface and the protocol in local. */
    ret = net_context_bind(receive_context,
                           (const struct sockaddr *)&local, sizeof(local));
    if (ret != 0) {
        return ret;
    }

    /* Register again after binding, retaining the working receive-setup sequence. */
    return net_context_recv(receive_context, packet_receive_callback,
                            K_NO_WAIT, NULL);
}

/* Release endpoints and queued RX copies once no transmit is in flight.
 * If completion is still pending, disable the interface and defer cleanup.
 */
void radio_close(void)
{
    /* Do not recycle a context while an in-flight frame still refers to it. */
    if (k_sem_take(&transmit_idle, K_MSEC(300)) != 0) {
        if (iface != NULL && net_if_is_up(iface)) {
            net_if_down(iface);
        }
        LOG_ERR("TX completion pending; radio disabled, cleanup deferred");
        return;
    }
    if (receive_context != NULL) {
        net_context_put(receive_context);
        receive_context = NULL;
    }
    if (transmit_context != NULL) {
        net_context_put(transmit_context);
        transmit_context = NULL;
    }
    if (iface != NULL && net_if_is_up(iface)) {
        net_if_down(iface);
    }
    iface = NULL;
    k_msgq_purge(&receive_queue);
    k_sem_reset(&transmit_done);
    k_sem_give(&transmit_idle);
}

/* Configure the default interface and prepare both sending and receiving.
 * On failure, unwind partial setup instead of leaving a half-open radio.
 */
int radio_init(uint16_t short_address)
{
    int ret;

    if (iface != NULL) {
        return -EALREADY;
    }

    current_address = short_address;
    /* Get Zephyr's existing default network interface: our IEEE 802.15.4 radio. */
    iface = net_if_get_default();
    if (iface == NULL) {
        /* ENODEV means no device/interface was available. */
        return -ENODEV;
    }

    /* Apply channel, PAN ID, power, and our MAC address, then start the interface. */
    ret = configure_interface(short_address);
    /* Zero means success: prepare each endpoint only if the previous step worked. */
    if (ret == 0) {
        ret = create_transmit_context();
    }
    if (ret == 0) {
        ret = create_receive_context();
    }
    if (ret != 0) {
        /* Release anything already created if setup stopped partway through. */
        radio_close();
    }
    return ret;
}

/* Send one application payload to a MAC next hop and await completion.
 * The 300 ms wait serializes destination changes; only the callback releases
 * an in-flight slot after a timeout. It is not an end-to-end delivery receipt.
 */
int radio_send(const uint8_t *data, size_t length, uint16_t destination)
{
    struct sockaddr_ll address;
    int sent;
    int ret;

    if (data == NULL || length == 0 || length > RADIO_FRAME_CAPACITY) {
        return -EINVAL;
    }
    if (transmit_context == NULL || iface == NULL) {
        return -ENOTCONN;
    }
    if (!net_if_is_up(iface)) {
        return -ENETDOWN;
    }
    if (k_sem_take(&transmit_idle, K_NO_WAIT) != 0) {
        return -EAGAIN;
    }
    k_sem_reset(&transmit_done);
    local_socket_address(&address);
    address.sll_halen = IEEE802154_SHORT_ADDR_LENGTH;
    sys_put_be16(destination, address.sll_addr);

    /* This SDK's L2 consults context->remote when a queued frame is built.
     * Waiting for TX completion prevents a later send from changing that
     * destination while the earlier frame is still queued.
     */
    sent = net_context_sendto(transmit_context, data, length,
                               (const struct sockaddr *)&address,
                               sizeof(address), transmit_complete,
                               K_MSEC(300), NULL);
    if (sent < 0) {
        k_sem_give(&transmit_idle);
        return sent;
    }
    ret = k_sem_take(&transmit_done, K_MSEC(300));
    if (ret != 0) {
        /* The callback, not this timeout, releases the in-flight slot. */
        return -ETIMEDOUT;
    }
    if ((size_t)sent != length) {
        return -EIO;
    }
    /* The pinned net_if callback reports nonnegative transmitted byte counts. */
    return transmit_status < 0 ? transmit_status : 0;
}

/* Remove a copied frame from the queue, waiting up to timeout_ms.
 * -EAGAIN/-ENOMSG means nothing arrived during that wait; it is normal when idle.
 */
int radio_receive(struct radio_frame *frame, uint32_t timeout_ms)
{
    int ret;

    if (frame == NULL) {
        return -EINVAL;
    }
    if (receive_context == NULL) {
        return -ENOTCONN;
    }
    /* No per-frame log here: node.c already logs every RX, and doubling the
     * RTT output makes the log buffer drop lines. */
    ret = k_msgq_get(&receive_queue, frame, K_MSEC(timeout_ms));
    return ret;
}

/* Rebind endpoints when moving between extended-source and short-source modes.
 * Try restoring the old configuration if the new address cannot be applied.
 */
int radio_set_address(uint16_t short_address)
{
    uint16_t previous_address = current_address;
    int ret;

    if (iface == NULL) {
        return -ENOTCONN;
    }
    if (short_address == current_address && net_if_is_up(iface)) {
        return 0;
    }
    /* Short address 0xfffe selects an extended source address in this SDK.
     * Recreate contexts so their bound link-address lengths are refreshed.
     * The transaction retry protocol tolerates packets lost during this gap.
     */
    radio_close();
    if (iface != NULL) {
        return -EBUSY;
    }
    ret = radio_init(short_address);
    if (ret != 0) {
        int restore = radio_init(previous_address);
        if (restore != 0) {
            LOG_ERR("Address rollback failed: %d", restore);
        }
    }
    return ret;
}
