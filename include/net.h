#ifndef GOROS_NET_H
#define GOROS_NET_H

#include "types.h"

/* GOROS Ag Yigini ve NIC Surucu Arayuzu (RTL8139 / Intel E1000 / lwIP Uyumlu) */

#define NET_MTU              1500U
#define NET_FRAME_MAX        1518U
#define NET_MAC_LEN          6U
#define NET_ARP_CACHE_MAX    16U
#define NET_UDP_SOCK_MAX     8U
#define NET_TCP_SOCK_MAX     4U
#define NET_TCP_RX_BUF_SIZE  65536U

/* TCP bayraklari */
#define TCP_FLAG_FIN         0x01U
#define TCP_FLAG_SYN         0x02U
#define TCP_FLAG_RST         0x04U
#define TCP_FLAG_PSH         0x08U
#define TCP_FLAG_ACK         0x10U

/* Ethernet tipleri (network byte order donusumu net_htons ile yapilir) */
#define ETH_TYPE_IPV4        0x0800U
#define ETH_TYPE_ARP         0x0806U

/* IPv4 protokol numaralari */
#define IP_PROTO_ICMP        1U
#define IP_PROTO_TCP         6U
#define IP_PROTO_UDP         17U

/* Endian yardimcilari */
GOROS_INLINE uint16_t net_htons(uint16_t v)
{
    return (uint16_t)((v >> 8) | (v << 8));
}

GOROS_INLINE uint16_t net_ntohs(uint16_t v)
{
    return net_htons(v);
}

GOROS_INLINE uint32_t net_htonl(uint32_t v)
{
    return ((v & 0x000000FFU) << 24) |
           ((v & 0x0000FF00U) << 8)  |
           ((v & 0x00FF0000U) >> 8)  |
           ((v & 0xFF000000U) >> 24);
}

GOROS_INLINE uint32_t net_ntohl(uint32_t v)
{
    return net_htonl(v);
}

GOROS_INLINE uint32_t net_make_ip(uint8_t a, uint8_t b, uint8_t c, uint8_t d)
{
    return ((uint32_t)a) | ((uint32_t)b << 8) | ((uint32_t)c << 16) | ((uint32_t)d << 24);
}

/* Ethernet / ARP / IPv4 / ICMP / UDP basliklari */

typedef struct GOROS_PACKED
{
    uint8_t  dst[NET_MAC_LEN];
    uint8_t  src[NET_MAC_LEN];
    uint16_t ethertype;
} eth_header_t;

typedef struct GOROS_PACKED
{
    uint16_t htype;
    uint16_t ptype;
    uint8_t  hlen;
    uint8_t  plen;
    uint16_t oper;
    uint8_t  sha[NET_MAC_LEN];
    uint32_t spa;
    uint8_t  tha[NET_MAC_LEN];
    uint32_t tpa;
} arp_packet_t;

typedef struct GOROS_PACKED
{
    uint8_t  ver_ihl;
    uint8_t  tos;
    uint16_t total_len;
    uint16_t id;
    uint16_t flags_frag;
    uint8_t  ttl;
    uint8_t  protocol;
    uint16_t checksum;
    uint32_t src_ip;
    uint32_t dst_ip;
} ipv4_header_t;

typedef struct GOROS_PACKED
{
    uint8_t  type;
    uint8_t  code;
    uint16_t checksum;
    uint16_t id;
    uint16_t sequence;
} icmp_header_t;

typedef struct GOROS_PACKED
{
    uint16_t src_port;
    uint16_t dst_port;
    uint16_t length;
    uint16_t checksum;
} udp_header_t;

typedef struct GOROS_PACKED
{
    uint16_t src_port;
    uint16_t dst_port;
    uint32_t seq;
    uint32_t ack;
    uint8_t  data_offset;
    uint8_t  flags;
    uint16_t window;
    uint16_t checksum;
    uint16_t urgent_ptr;
} tcp_header_t;

/* NIC surucu arayuzu */

typedef int  (*net_tx_fn)(const void* frame, uint32_t length);
typedef void (*net_poll_fn)(void);
typedef void (*net_udp_rx_cb)(uint32_t src_ip, uint16_t src_port,
                              const void* data, uint32_t length);

typedef struct
{
    const char* name;
    int         present;
    int         link_up;
    uint8_t     mac[NET_MAC_LEN];
    uint32_t    ip;
    uint32_t    netmask;
    uint32_t    gateway;
    uint32_t    dns;
    uint64_t    rx_packets;
    uint64_t    tx_packets;
    uint64_t    rx_bytes;
    uint64_t    tx_bytes;
    uint64_t    rx_errors;
    uint64_t    tx_errors;
    net_tx_fn   transmit;
    net_poll_fn poll;
} net_device_t;

/* Ag cekirdegi API (drivers/net/net_core.c) */
int  net_initialize(void);
int  net_is_ready(void);
int  net_is_link_up(void);
void net_set_link_up(int up);
int  net_register_device(const char* name, const uint8_t mac[NET_MAC_LEN],
                         net_tx_fn transmit, net_poll_fn poll);
const net_device_t* net_get_device(void);
void net_poll(void);
int  net_send_ethernet(const uint8_t dst_mac[NET_MAC_LEN], uint16_t ethertype,
                       const void* payload, uint32_t payload_len);
void net_receive_frame(const void* frame, uint32_t length);
void net_set_ipv4(uint32_t ip, uint32_t netmask, uint32_t gateway, uint32_t dns);

/* TCP/IP hafif yigin API (net/tcpip.c) */
void     tcpip_initialize(void);
uint16_t tcpip_checksum(const void* data, uint32_t length);
void     tcpip_handle_ethernet(const void* frame, uint32_t length);
int      tcpip_arp_resolve(uint32_t ip, uint8_t out_mac[NET_MAC_LEN], uint32_t timeout_ms);
int      tcpip_arp_send_request(uint32_t target_ip);
int      tcpip_send_ipv4(uint32_t dst_ip, uint8_t protocol,
                         const void* payload, uint32_t payload_len);
int      tcpip_send_icmp_echo(uint32_t dst_ip, uint16_t id, uint16_t seq,
                              const void* payload, uint32_t payload_len);
int      tcpip_ping(uint32_t dst_ip, uint32_t timeout_ms, uint32_t* out_rtt_ms);
int      tcpip_udp_bind(uint16_t port, net_udp_rx_cb callback);
int      tcpip_udp_send(uint32_t dst_ip, uint16_t src_port, uint16_t dst_port,
                        const void* data, uint32_t length);
int      tcpip_dns_resolve(const char* hostname, uint32_t* out_ip, uint32_t timeout_ms);
int      tcpip_dhcp_acquire(uint32_t timeout_ms);
int      tcpip_tcp_connect(uint32_t dst_ip, uint16_t dst_port, uint32_t timeout_ms);
int      tcpip_tcp_send(int sock, const void* data, uint32_t length);
int      tcpip_tcp_recv(int sock, void* buf, uint32_t max_len, uint32_t timeout_ms);
int      tcpip_tcp_is_eof(int sock);
int      tcpip_tcp_close(int sock);

/* RTL8139 ve Intel E1000 suruculeri */
int  rtl8139_initialize(void);
int  rtl8139_is_present(void);
int  rtl8139_send(const void* frame, uint32_t length);
void rtl8139_poll(void);

int  e1000_initialize(void);
int  e1000_is_present(void);
int  e1000_send(const void* frame, uint32_t length);
void e1000_poll(void);

/* lwIP uyumluluk katmani (net/lwip_port.c) */
int  lwip_goros_init(void);
void lwip_goros_input(const void* frame, uint32_t length);
int  lwip_goros_linkoutput(const void* frame, uint32_t length);
uint32_t lwip_goros_sys_now(void);

#endif /* GOROS_NET_H */
