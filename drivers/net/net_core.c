#include "kernel.h"
#include "net.h"
#include "wifi.h"

/* GOROS Ag Cekirdek Katmani */

static net_device_t net_dev;
static int net_initialized = 0;

int net_initialize(void)
{
    memset(&net_dev, 0, sizeof(net_dev));

    /* QEMU user-mode networking varsayilan agi */
    net_dev.ip      = net_make_ip(10, 0, 2, 15);
    net_dev.netmask = net_make_ip(255, 255, 255, 0);
    net_dev.gateway = net_make_ip(10, 0, 2, 2);
    net_dev.dns     = net_make_ip(10, 0, 2, 3);

    tcpip_initialize();

    /* Wi-Fi yonga setlerini tara (RTL8180/8185, Intel iwlwifi, RT2800USB, RTL8852BE) */
    (void)wifi_initialize();

    int found = 0;
    if (rtl8139_initialize() == GOROS_OK)
        found = 1;
    else if (e1000_initialize() == GOROS_OK)
        found = 1;

    if (found)
    {
        lwip_goros_init();
        net_initialized = 1;
        log_info("NET: %s hazir (MAC %02x:%02x:%02x:%02x:%02x:%02x, IP %u.%u.%u.%u)",
                 net_dev.name,
                 net_dev.mac[0], net_dev.mac[1], net_dev.mac[2],
                 net_dev.mac[3], net_dev.mac[4], net_dev.mac[5],
                 net_dev.ip & 0xFFU, (net_dev.ip >> 8) & 0xFFU,
                 (net_dev.ip >> 16) & 0xFFU, (net_dev.ip >> 24) & 0xFFU);
        return GOROS_OK;
    }

    log_warn("NET: RTL8139 veya Intel E1000 ag karti baslatilamadi");
    return GOROS_ERR_NOT_FOUND;
}

int net_is_ready(void)
{
    return net_initialized && net_dev.present;
}

int net_is_link_up(void)
{
    return net_initialized && net_dev.present && net_dev.link_up;
}

void net_set_link_up(int up)
{
    net_dev.link_up = (net_dev.present && up) ? 1 : 0;
    log_info("NET: baglanti durumu -> %s", net_dev.link_up ? "BAGLI" : "KESIK");
}

int net_register_device(const char* name, const uint8_t mac[NET_MAC_LEN],
                        net_tx_fn transmit, net_poll_fn poll)
{
    if (name == NULL || mac == NULL || transmit == NULL)
        return GOROS_ERR_INVALID;

    net_dev.name = name;
    net_dev.present = 1;
    net_dev.link_up = 1;
    memcpy(net_dev.mac, mac, NET_MAC_LEN);
    net_dev.transmit = transmit;
    net_dev.poll = poll;

    hal_device_t hal_net;
    memset(&hal_net, 0, sizeof(hal_net));
    hal_net.name = name;
    hal_net.type = HAL_DEVICE_NETWORK;
    hal_net.present = 1;
    hal_register_device(&hal_net);

    return GOROS_OK;
}

const net_device_t* net_get_device(void)
{
    return &net_dev;
}

static volatile int net_polling = 0;

void net_poll(void)
{
    if (net_polling)
        return;
    net_polling = 1;
    if (net_dev.present && net_dev.poll != NULL)
        net_dev.poll();
    wifi_poll();
    net_polling = 0;
}

int net_send_ethernet(const uint8_t dst_mac[NET_MAC_LEN], uint16_t ethertype,
                      const void* payload, uint32_t payload_len)
{
    if (!net_dev.present || !net_dev.link_up || net_dev.transmit == NULL || dst_mac == NULL)
        return GOROS_ERR_IO;

    if (payload_len > NET_MTU)
        return GOROS_ERR_INVALID;

    static uint8_t frame[NET_FRAME_MAX];
    eth_header_t* eth = (eth_header_t*)frame;
    memcpy(eth->dst, dst_mac, NET_MAC_LEN);
    memcpy(eth->src, net_dev.mac, NET_MAC_LEN);
    eth->ethertype = net_htons(ethertype);

    if (payload != NULL && payload_len > 0)
        memcpy(frame + sizeof(eth_header_t), payload, payload_len);

    uint32_t total = (uint32_t)sizeof(eth_header_t) + payload_len;
    if (total < 60U)
    {
        memset(frame + total, 0, 60U - total);
        total = 60U;
    }

    int rc = net_dev.transmit(frame, total);
    if (rc == GOROS_OK)
    {
        net_dev.tx_packets++;
        net_dev.tx_bytes += total;
    }
    else
    {
        net_dev.tx_errors++;
    }
    return rc;
}

void net_receive_frame(const void* frame, uint32_t length)
{
    if (!net_dev.link_up)
        return;

    if (frame == NULL || length < sizeof(eth_header_t))
    {
        net_dev.rx_errors++;
        return;
    }

    net_dev.rx_packets++;
    net_dev.rx_bytes += length;

    /* lwIP koprusu ve dahili hafif TCP/IP yigini */
    lwip_goros_input(frame, length);
    tcpip_handle_ethernet(frame, length);
}

void net_set_ipv4(uint32_t ip, uint32_t netmask, uint32_t gateway, uint32_t dns)
{
    net_dev.ip = ip;
    net_dev.netmask = netmask;
    net_dev.gateway = gateway;
    net_dev.dns = dns;
}
