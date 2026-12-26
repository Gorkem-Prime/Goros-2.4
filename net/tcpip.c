#include "kernel.h"
#include "net.h"

/* GOROS Hafif TCP/IP Yigini (Ethernet II, ARP, IPv4, ICMP Echo, UDP) */

typedef struct
{
    int      valid;
    uint32_t ip;
    uint8_t  mac[NET_MAC_LEN];
} arp_entry_t;

typedef struct
{
    int           in_use;
    uint16_t      port;
    net_udp_rx_cb callback;
} udp_binding_t;

static arp_entry_t   arp_cache[NET_ARP_CACHE_MAX];
static udp_binding_t udp_bindings[NET_UDP_SOCK_MAX];
static uint16_t      ipv4_id_seq = 1;

static volatile int      ping_waiting = 0;
static volatile int      ping_replied = 0;
static volatile uint16_t ping_expect_id = 0;
static volatile uint16_t ping_expect_seq = 0;
static volatile uint64_t ping_start_ms = 0;
static volatile uint32_t ping_rtt_ms = 0;

/* DNS istemci durumu */
static volatile int      dns_waiting = 0;
static volatile int      dns_resolved = 0;
static volatile uint16_t dns_expect_id = 0;
static volatile uint32_t dns_result_ip = 0;
static uint16_t          dns_tx_id = 0x4701;
static int               dns_udp_bound = 0;

/* TCP istemci durumu */
typedef enum
{
    TCP_STATE_CLOSED = 0,
    TCP_STATE_SYN_SENT,
    TCP_STATE_ESTABLISHED,
    TCP_STATE_FIN_WAIT,
    TCP_STATE_REMOTE_CLOSED
} tcp_state_t;

typedef struct
{
    int         in_use;
    tcp_state_t state;
    uint32_t    remote_ip;
    uint16_t    local_port;
    uint16_t    remote_port;
    uint32_t    seq;
    uint32_t    ack;
    uint8_t     rx_buf[NET_TCP_RX_BUF_SIZE];
    uint32_t    rx_head;
    uint32_t    rx_tail;
    uint32_t    rx_count;
} tcp_socket_t;

static tcp_socket_t tcp_socks[NET_TCP_SOCK_MAX];
static uint16_t     tcp_ephemeral_port = 49152;

static const uint8_t broadcast_mac[NET_MAC_LEN] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

void tcpip_initialize(void)
{
    memset(arp_cache, 0, sizeof(arp_cache));
    memset(udp_bindings, 0, sizeof(udp_bindings));
    memset(tcp_socks, 0, sizeof(tcp_socks));
    ipv4_id_seq = 1;
    ping_waiting = 0;
    ping_replied = 0;
    dns_waiting = 0;
    dns_resolved = 0;
    dns_udp_bound = 0;
    tcp_ephemeral_port = 49152;
}

uint16_t tcpip_checksum(const void* data, uint32_t length)
{
    const uint8_t* p = (const uint8_t*)data;
    uint32_t sum = 0;

    while (length >= 2)
    {
        sum += (uint32_t)((uint16_t)p[0] << 8 | p[1]);
        p += 2;
        length -= 2;
    }

    if (length == 1)
        sum += (uint32_t)((uint16_t)p[0] << 8);

    while (sum >> 16)
        sum = (sum & 0xFFFFU) + (sum >> 16);

    return net_htons((uint16_t)(~sum & 0xFFFFU));
}

static void arp_cache_insert(uint32_t ip, const uint8_t mac[NET_MAC_LEN])
{
    for (uint32_t i = 0; i < NET_ARP_CACHE_MAX; i++)
    {
        if (arp_cache[i].valid && arp_cache[i].ip == ip)
        {
            memcpy(arp_cache[i].mac, mac, NET_MAC_LEN);
            return;
        }
    }

    for (uint32_t i = 0; i < NET_ARP_CACHE_MAX; i++)
    {
        if (!arp_cache[i].valid)
        {
            arp_cache[i].valid = 1;
            arp_cache[i].ip = ip;
            memcpy(arp_cache[i].mac, mac, NET_MAC_LEN);
            return;
        }
    }
}

static int arp_cache_lookup(uint32_t ip, uint8_t out_mac[NET_MAC_LEN])
{
    for (uint32_t i = 0; i < NET_ARP_CACHE_MAX; i++)
    {
        if (arp_cache[i].valid && arp_cache[i].ip == ip)
        {
            memcpy(out_mac, arp_cache[i].mac, NET_MAC_LEN);
            return 1;
        }
    }
    return 0;
}

int tcpip_arp_send_request(uint32_t target_ip)
{
    const net_device_t* dev = net_get_device();
    if (!dev->present)
        return GOROS_ERR_IO;

    arp_packet_t req;
    req.htype = net_htons(1);
    req.ptype = net_htons(ETH_TYPE_IPV4);
    req.hlen  = 6;
    req.plen  = 4;
    req.oper  = net_htons(1); /* REQUEST */
    memcpy(req.sha, dev->mac, NET_MAC_LEN);
    req.spa = dev->ip;
    memset(req.tha, 0, NET_MAC_LEN);
    req.tpa = target_ip;

    return net_send_ethernet(broadcast_mac, ETH_TYPE_ARP, &req, (uint32_t)sizeof(req));
}

int tcpip_arp_resolve(uint32_t ip, uint8_t out_mac[NET_MAC_LEN], uint32_t timeout_ms)
{
    const net_device_t* dev = net_get_device();
    uint32_t next_hop = ip;

    /* Alt ag disindaysa gateway uzerinden coz */
    if ((ip & dev->netmask) != (dev->ip & dev->netmask))
        next_hop = dev->gateway;

    if (arp_cache_lookup(next_hop, out_mac))
        return GOROS_OK;

    tcpip_arp_send_request(next_hop);

    uint64_t start = scheduler_get_ticks();
    while ((scheduler_get_ticks() - start) < timeout_ms)
    {
        net_poll();
        if (arp_cache_lookup(next_hop, out_mac))
            return GOROS_OK;
        thread_sleep(2);
    }

    return GOROS_ERR_TIMEOUT;
}

static void handle_arp(const uint8_t* payload, uint32_t length)
{
    if (length < sizeof(arp_packet_t))
        return;

    const arp_packet_t* arp = (const arp_packet_t*)payload;
    uint16_t oper = net_ntohs(arp->oper);
    const net_device_t* dev = net_get_device();

    arp_cache_insert(arp->spa, arp->sha);

    if (oper == 1 && arp->tpa == dev->ip)
    {
        arp_packet_t reply;
        reply.htype = net_htons(1);
        reply.ptype = net_htons(ETH_TYPE_IPV4);
        reply.hlen  = 6;
        reply.plen  = 4;
        reply.oper  = net_htons(2); /* REPLY */
        memcpy(reply.sha, dev->mac, NET_MAC_LEN);
        reply.spa = dev->ip;
        memcpy(reply.tha, arp->sha, NET_MAC_LEN);
        reply.tpa = arp->spa;
        net_send_ethernet(arp->sha, ETH_TYPE_ARP, &reply, (uint32_t)sizeof(reply));
    }
}

int tcpip_send_ipv4(uint32_t dst_ip, uint8_t protocol,
                    const void* payload, uint32_t payload_len)
{
    const net_device_t* dev = net_get_device();
    if (!dev->present || payload_len > (NET_MTU - sizeof(ipv4_header_t)))
        return GOROS_ERR_INVALID;

    uint8_t dst_mac[NET_MAC_LEN];
    if (dst_ip == 0xFFFFFFFFU)
        memcpy(dst_mac, broadcast_mac, NET_MAC_LEN);
    else if (tcpip_arp_resolve(dst_ip, dst_mac, 500) != GOROS_OK)
        return GOROS_ERR_TIMEOUT;

    uint8_t pkt[NET_MTU];
    ipv4_header_t* ip = (ipv4_header_t*)pkt;
    ip->ver_ihl    = 0x45;
    ip->tos        = 0;
    ip->total_len  = net_htons((uint16_t)(sizeof(ipv4_header_t) + payload_len));
    ip->id         = net_htons(ipv4_id_seq++);
    ip->flags_frag = 0;
    ip->ttl        = 64;
    ip->protocol   = protocol;
    ip->checksum   = 0;
    ip->src_ip     = dev->ip;
    ip->dst_ip     = dst_ip;
    ip->checksum   = tcpip_checksum(ip, (uint32_t)sizeof(ipv4_header_t));

    if (payload != NULL && payload_len > 0)
        memcpy(pkt + sizeof(ipv4_header_t), payload, payload_len);

    return net_send_ethernet(dst_mac, ETH_TYPE_IPV4, pkt,
                             (uint32_t)sizeof(ipv4_header_t) + payload_len);
}

int tcpip_send_icmp_echo(uint32_t dst_ip, uint16_t id, uint16_t seq,
                         const void* payload, uint32_t payload_len)
{
    if (payload_len > 128U)
        payload_len = 128U;

    uint8_t buf[sizeof(icmp_header_t) + 128U];
    icmp_header_t* icmp = (icmp_header_t*)buf;
    icmp->type     = 8; /* Echo Request */
    icmp->code     = 0;
    icmp->checksum = 0;
    icmp->id       = net_htons(id);
    icmp->sequence = net_htons(seq);

    if (payload != NULL && payload_len > 0)
        memcpy(buf + sizeof(icmp_header_t), payload, payload_len);

    uint32_t total = (uint32_t)sizeof(icmp_header_t) + payload_len;
    icmp->checksum = tcpip_checksum(buf, total);
    return tcpip_send_ipv4(dst_ip, IP_PROTO_ICMP, buf, total);
}

int tcpip_ping(uint32_t dst_ip, uint32_t timeout_ms, uint32_t* out_rtt_ms)
{
    static uint16_t seq = 1;
    uint16_t id = 0x474F; /* 'GO' */
    uint16_t cur_seq = seq++;
    const char msg[] = "GOROS-PING";

    ping_waiting = 1;
    ping_replied = 0;
    ping_expect_id = id;
    ping_expect_seq = cur_seq;
    ping_start_ms = scheduler_get_ticks();
    ping_rtt_ms = 0;

    int rc = tcpip_send_icmp_echo(dst_ip, id, cur_seq, msg, sizeof(msg) - 1);
    if (rc != GOROS_OK)
    {
        ping_waiting = 0;
        return rc;
    }

    uint64_t start = scheduler_get_ticks();
    while ((scheduler_get_ticks() - start) < timeout_ms)
    {
        net_poll();
        if (ping_replied)
        {
            ping_waiting = 0;
            if (out_rtt_ms != NULL)
                *out_rtt_ms = ping_rtt_ms;
            return GOROS_OK;
        }
        thread_sleep(2);
    }

    ping_waiting = 0;
    return GOROS_ERR_TIMEOUT;
}

int tcpip_udp_bind(uint16_t port, net_udp_rx_cb callback)
{
    for (uint32_t i = 0; i < NET_UDP_SOCK_MAX; i++)
    {
        if (!udp_bindings[i].in_use)
        {
            udp_bindings[i].in_use = 1;
            udp_bindings[i].port = port;
            udp_bindings[i].callback = callback;
            return (int)i;
        }
    }
    return GOROS_ERR_FULL;
}

int tcpip_udp_send(uint32_t dst_ip, uint16_t src_port, uint16_t dst_port,
                   const void* data, uint32_t length)
{
    if (length > (NET_MTU - sizeof(ipv4_header_t) - sizeof(udp_header_t)))
        return GOROS_ERR_INVALID;

    uint8_t buf[NET_MTU];
    udp_header_t* udp = (udp_header_t*)buf;
    udp->src_port = net_htons(src_port);
    udp->dst_port = net_htons(dst_port);
    udp->length   = net_htons((uint16_t)(sizeof(udp_header_t) + length));
    udp->checksum = 0;

    if (data != NULL && length > 0)
        memcpy(buf + sizeof(udp_header_t), data, length);

    return tcpip_send_ipv4(dst_ip, IP_PROTO_UDP, buf, (uint32_t)sizeof(udp_header_t) + length);
}

static void handle_icmp(const ipv4_header_t* ip, const uint8_t* payload, uint32_t length)
{
    if (length < sizeof(icmp_header_t))
        return;

    const icmp_header_t* icmp = (const icmp_header_t*)payload;
    if (icmp->type == 8) /* Echo Request -> Reply */
    {
        uint8_t reply[NET_MTU];
        if (length > sizeof(reply))
            return;
        memcpy(reply, payload, length);
        icmp_header_t* out = (icmp_header_t*)reply;
        out->type = 0; /* Echo Reply */
        out->checksum = 0;
        out->checksum = tcpip_checksum(reply, length);
        tcpip_send_ipv4(ip->src_ip, IP_PROTO_ICMP, reply, length);
    }
    else if (icmp->type == 0 && ping_waiting)
    {
        if (net_ntohs(icmp->id) == ping_expect_id &&
            net_ntohs(icmp->sequence) == ping_expect_seq)
        {
            ping_rtt_ms = (uint32_t)(scheduler_get_ticks() - ping_start_ms);
            ping_replied = 1;
        }
    }
}

static void handle_udp(const ipv4_header_t* ip, const uint8_t* payload, uint32_t length)
{
    if (length < sizeof(udp_header_t))
        return;

    const udp_header_t* udp = (const udp_header_t*)payload;
    uint16_t dst_port = net_ntohs(udp->dst_port);
    uint16_t src_port = net_ntohs(udp->src_port);
    uint32_t data_len = (length > sizeof(udp_header_t)) ? (length - (uint32_t)sizeof(udp_header_t)) : 0;

    for (uint32_t i = 0; i < NET_UDP_SOCK_MAX; i++)
    {
        if (udp_bindings[i].in_use && udp_bindings[i].port == dst_port &&
            udp_bindings[i].callback != NULL)
        {
            udp_bindings[i].callback(ip->src_ip, src_port,
                                     payload + sizeof(udp_header_t), data_len);
        }
    }
}

static uint16_t tcp_pseudo_checksum(uint32_t src_ip, uint32_t dst_ip,
                                    const uint8_t* seg, uint32_t seg_len)
{
    uint32_t sum = 0;
    const uint8_t* s = (const uint8_t*)&src_ip;
    const uint8_t* d = (const uint8_t*)&dst_ip;
    sum += (uint32_t)((uint16_t)s[0] << 8 | s[1]);
    sum += (uint32_t)((uint16_t)s[2] << 8 | s[3]);
    sum += (uint32_t)((uint16_t)d[0] << 8 | d[1]);
    sum += (uint32_t)((uint16_t)d[2] << 8 | d[3]);
    sum += IP_PROTO_TCP;
    sum += seg_len;

    uint32_t rem = seg_len;
    const uint8_t* p = seg;
    while (rem >= 2)
    {
        sum += (uint32_t)((uint16_t)p[0] << 8 | p[1]);
        p += 2;
        rem -= 2;
    }
    if (rem == 1)
        sum += (uint32_t)((uint16_t)p[0] << 8);

    while (sum >> 16)
        sum = (sum & 0xFFFFU) + (sum >> 16);

    return net_htons((uint16_t)(~sum & 0xFFFFU));
}

static int tcp_send_segment(tcp_socket_t* s, uint8_t flags,
                            const void* payload, uint32_t payload_len)
{
    const net_device_t* dev = net_get_device();
    if (!dev->present || payload_len > 1400U)
        return GOROS_ERR_INVALID;

    uint8_t seg[sizeof(tcp_header_t) + 1400U];
    tcp_header_t* th = (tcp_header_t*)seg;
    th->src_port    = net_htons(s->local_port);
    th->dst_port    = net_htons(s->remote_port);
    th->seq         = net_htonl(s->seq);
    th->ack         = net_htonl(s->ack);
    th->data_offset = (uint8_t)((sizeof(tcp_header_t) / 4U) << 4);
    th->flags       = flags;
    uint32_t free_space = (s->rx_count < NET_TCP_RX_BUF_SIZE)
                              ? (NET_TCP_RX_BUF_SIZE - s->rx_count) : 0U;
    if (free_space > 65535U) free_space = 65535U;
    th->window      = net_htons((uint16_t)free_space);
    th->checksum    = 0;
    th->urgent_ptr  = 0;

    if (payload != NULL && payload_len > 0)
        memcpy(seg + sizeof(tcp_header_t), payload, payload_len);

    uint32_t total = (uint32_t)sizeof(tcp_header_t) + payload_len;
    th->checksum = tcp_pseudo_checksum(dev->ip, s->remote_ip, seg, total);
    return tcpip_send_ipv4(s->remote_ip, IP_PROTO_TCP, seg, total);
}

static uint32_t tcp_rx_push(tcp_socket_t* s, const uint8_t* data, uint32_t len)
{
    uint32_t pushed = 0;
    for (uint32_t i = 0; i < len; i++)
    {
        if (s->rx_count >= NET_TCP_RX_BUF_SIZE)
            break;
        s->rx_buf[s->rx_head] = data[i];
        s->rx_head = (s->rx_head + 1U) % NET_TCP_RX_BUF_SIZE;
        s->rx_count++;
        pushed++;
    }
    return pushed;
}

static void handle_tcp(const ipv4_header_t* ip, const uint8_t* payload, uint32_t length)
{
    if (length < sizeof(tcp_header_t))
        return;

    const tcp_header_t* th = (const tcp_header_t*)payload;
    uint32_t hdr_len = (uint32_t)(th->data_offset >> 4) * 4U;
    if (hdr_len < sizeof(tcp_header_t) || hdr_len > length)
        return;

    uint16_t src_port = net_ntohs(th->src_port);
    uint16_t dst_port = net_ntohs(th->dst_port);
    uint32_t seg_seq  = net_ntohl(th->seq);
    uint8_t  flags    = th->flags;
    const uint8_t* data = payload + hdr_len;
    uint32_t data_len = length - hdr_len;

    for (uint32_t i = 0; i < NET_TCP_SOCK_MAX; i++)
    {
        tcp_socket_t* s = &tcp_socks[i];
        if (!s->in_use || s->remote_ip != ip->src_ip ||
            s->remote_port != src_port || s->local_port != dst_port)
            continue;

        if (flags & TCP_FLAG_RST)
        {
            s->state = TCP_STATE_REMOTE_CLOSED;
            return;
        }

        if (s->state == TCP_STATE_SYN_SENT)
        {
            if ((flags & (TCP_FLAG_SYN | TCP_FLAG_ACK)) == (TCP_FLAG_SYN | TCP_FLAG_ACK))
            {
                s->ack = seg_seq + 1U;
                s->seq = s->seq + 1U;
                s->state = TCP_STATE_ESTABLISHED;
                tcp_send_segment(s, TCP_FLAG_ACK, NULL, 0);
            }
            return;
        }

        if (s->state == TCP_STATE_ESTABLISHED || s->state == TCP_STATE_FIN_WAIT)
        {
            int need_ack = 0;
            if (data_len > 0 && seg_seq == s->ack)
            {
                uint32_t pushed = tcp_rx_push(s, data, data_len);
                if (pushed > 0)
                {
                    s->ack += pushed;
                    need_ack = 1;
                }
            }
            if ((flags & TCP_FLAG_FIN) && seg_seq + data_len == s->ack)
            {
                s->ack += 1U;
                s->state = TCP_STATE_REMOTE_CLOSED;
                need_ack = 1;
            }
            if (need_ack)
                tcp_send_segment(s, TCP_FLAG_ACK, NULL, 0);
        }
        return;
    }
}

static void dns_udp_callback(uint32_t src_ip, uint16_t src_port,
                             const void* data, uint32_t length)
{
    GOROS_UNUSED(src_ip);
    GOROS_UNUSED(src_port);
    if (!dns_waiting || length < 12U)
        return;

    const uint8_t* p = (const uint8_t*)data;
    uint16_t tx_id = (uint16_t)((uint16_t)p[0] << 8 | p[1]);
    if (tx_id != dns_expect_id)
        return;

    uint16_t qdcount = (uint16_t)((uint16_t)p[4] << 8 | p[5]);
    uint16_t ancount = (uint16_t)((uint16_t)p[6] << 8 | p[7]);
    uint32_t off = 12U;

    for (uint16_t q = 0; q < qdcount && off < length; q++)
    {
        while (off < length && p[off] != 0)
        {
            if ((p[off] & 0xC0U) == 0xC0U) { off += 2U; goto q_done; }
            off += (uint32_t)p[off] + 1U;
        }
        off++;
    q_done:
        off += 4U; /* QTYPE + QCLASS */
    }

    for (uint16_t a = 0; a < ancount && off + 12U <= length; a++)
    {
        if ((p[off] & 0xC0U) == 0xC0U)
            off += 2U;
        else
        {
            while (off < length && p[off] != 0)
                off += (uint32_t)p[off] + 1U;
            off++;
        }
        if (off + 10U > length)
            break;
        uint16_t type = (uint16_t)((uint16_t)p[off] << 8 | p[off + 1]);
        uint16_t rdlen = (uint16_t)((uint16_t)p[off + 8] << 8 | p[off + 9]);
        off += 10U;
        if (off + rdlen > length)
            break;
        if (type == 1U && rdlen == 4U)
        {
            dns_result_ip = net_make_ip(p[off], p[off + 1], p[off + 2], p[off + 3]);
            dns_resolved = 1;
            return;
        }
        off += rdlen;
    }
}

static int parse_ipv4_literal(const char* s, uint32_t* out_ip)
{
    uint32_t octets[4] = { 0, 0, 0, 0 };
    int idx = 0;
    int digits = 0;
    for (size_t i = 0; s[i] != '\0'; i++)
    {
        char c = s[i];
        if (c >= '0' && c <= '9')
        {
            octets[idx] = octets[idx] * 10U + (uint32_t)(c - '0');
            if (octets[idx] > 255U) return 0;
            digits++;
        }
        else if (c == '.' && idx < 3 && digits > 0)
        {
            idx++;
            digits = 0;
        }
        else
            return 0;
    }
    if (idx != 3 || digits == 0)
        return 0;
    *out_ip = net_make_ip((uint8_t)octets[0], (uint8_t)octets[1],
                          (uint8_t)octets[2], (uint8_t)octets[3]);
    return 1;
}

int tcpip_dns_resolve(const char* hostname, uint32_t* out_ip, uint32_t timeout_ms)
{
    if (hostname == NULL || hostname[0] == '\0' || out_ip == NULL)
        return GOROS_ERR_INVALID;

    const net_device_t* dev = net_get_device();
    if (!dev->present || !dev->link_up)
        return GOROS_ERR_IO;

    if (parse_ipv4_literal(hostname, out_ip))
        return GOROS_OK;

    if (!dns_udp_bound)
    {
        tcpip_udp_bind(53053, dns_udp_callback);
        dns_udp_bound = 1;
    }

    uint8_t pkt[320];
    memset(pkt, 0, sizeof(pkt));
    uint16_t tx_id = dns_tx_id++;
    pkt[0] = (uint8_t)(tx_id >> 8);
    pkt[1] = (uint8_t)(tx_id & 0xFF);
    pkt[2] = 0x01; /* RD = 1 */
    pkt[5] = 0x01; /* QDCOUNT = 1 */

    uint32_t off = 12U;
    const char* label_start = hostname;
    while (*label_start != '\0')
    {
        const char* dot = strchr(label_start, '.');
        size_t len = (dot != NULL) ? (size_t)(dot - label_start) : strlen(label_start);
        if (len == 0 || len > 63 || off + len + 6 >= sizeof(pkt))
            return GOROS_ERR_INVALID;
        pkt[off++] = (uint8_t)len;
        memcpy(pkt + off, label_start, len);
        off += (uint32_t)len;
        if (dot == NULL)
            break;
        label_start = dot + 1;
    }
    pkt[off++] = 0x00;
    pkt[off++] = 0x00; pkt[off++] = 0x01; /* QTYPE = A */
    pkt[off++] = 0x00; pkt[off++] = 0x01; /* QCLASS = IN */

    dns_expect_id = tx_id;
    dns_resolved = 0;
    dns_result_ip = 0;
    dns_waiting = 1;

    uint32_t dns_server = dev->dns ? dev->dns : net_make_ip(10, 0, 2, 3);
    int rc = tcpip_udp_send(dns_server, 53053, 53, pkt, off);
    if (rc != GOROS_OK)
    {
        dns_waiting = 0;
        return rc;
    }

    uint64_t start = scheduler_get_ticks();
    while ((scheduler_get_ticks() - start) < timeout_ms)
    {
        net_poll();
        if (dns_resolved)
        {
            dns_waiting = 0;
            *out_ip = dns_result_ip;
            return GOROS_OK;
        }
        thread_sleep(2);
    }

    dns_waiting = 0;
    return GOROS_ERR_TIMEOUT;
}

int tcpip_tcp_connect(uint32_t dst_ip, uint16_t dst_port, uint32_t timeout_ms)
{
    const net_device_t* dev = net_get_device();
    if (!dev->present || !dev->link_up || dst_ip == 0 || dst_port == 0)
        return GOROS_ERR_IO;

    int idx = -1;
    for (int i = 0; i < (int)NET_TCP_SOCK_MAX; i++)
    {
        if (!tcp_socks[i].in_use)
        {
            idx = i;
            break;
        }
    }
    if (idx < 0)
        return GOROS_ERR_FULL;

    tcp_socket_t* s = &tcp_socks[idx];
    memset(s, 0, sizeof(*s));
    s->in_use = 1;
    s->state = TCP_STATE_SYN_SENT;
    s->remote_ip = dst_ip;
    s->local_port = tcp_ephemeral_port++;
    if (tcp_ephemeral_port < 49152) tcp_ephemeral_port = 49152;
    s->remote_port = dst_port;
    s->seq = 0x10000U + (uint32_t)(scheduler_get_ticks() & 0xFFFFU);
    s->ack = 0;

    int rc = tcp_send_segment(s, TCP_FLAG_SYN, NULL, 0);
    if (rc != GOROS_OK)
    {
        s->in_use = 0;
        return rc;
    }

    uint64_t start = scheduler_get_ticks();
    while ((scheduler_get_ticks() - start) < timeout_ms)
    {
        net_poll();
        if (s->state == TCP_STATE_ESTABLISHED)
            return idx;
        if (s->state == TCP_STATE_REMOTE_CLOSED)
        {
            s->in_use = 0;
            return GOROS_ERR_IO;
        }
        thread_sleep(2);
    }

    s->in_use = 0;
    return GOROS_ERR_TIMEOUT;
}

int tcpip_tcp_send(int sock, const void* data, uint32_t length)
{
    if (sock < 0 || sock >= (int)NET_TCP_SOCK_MAX || !tcp_socks[sock].in_use)
        return GOROS_ERR_INVALID;
    tcp_socket_t* s = &tcp_socks[sock];
    if (s->state != TCP_STATE_ESTABLISHED)
        return GOROS_ERR_IO;

    const uint8_t* p = (const uint8_t*)data;
    uint32_t sent = 0;
    while (sent < length)
    {
        uint32_t chunk = length - sent;
        if (chunk > 1400U) chunk = 1400U;
        int rc = tcp_send_segment(s, TCP_FLAG_PSH | TCP_FLAG_ACK, p + sent, chunk);
        if (rc != GOROS_OK)
            return (sent > 0) ? (int)sent : rc;
        s->seq += chunk;
        sent += chunk;
    }
    return (int)sent;
}

int tcpip_tcp_recv(int sock, void* buf, uint32_t max_len, uint32_t timeout_ms)
{
    if (sock < 0 || sock >= (int)NET_TCP_SOCK_MAX || !tcp_socks[sock].in_use || buf == NULL)
        return GOROS_ERR_INVALID;
    tcp_socket_t* s = &tcp_socks[sock];
    uint8_t* out = (uint8_t*)buf;
    uint32_t got = 0;

    uint64_t start = scheduler_get_ticks();
    while (got == 0 && (scheduler_get_ticks() - start) < timeout_ms)
    {
        net_poll();
        if (s->rx_count > 0)
            break;
        if (s->state == TCP_STATE_REMOTE_CLOSED)
            return 0;
        thread_sleep(2);
    }

    while (got < max_len && s->rx_count > 0)
    {
        out[got++] = s->rx_buf[s->rx_tail];
        s->rx_tail = (s->rx_tail + 1U) % NET_TCP_RX_BUF_SIZE;
        s->rx_count--;
    }
    return (int)got;
}

int tcpip_tcp_is_eof(int sock)
{
    if (sock < 0 || sock >= (int)NET_TCP_SOCK_MAX || !tcp_socks[sock].in_use)
        return 1;
    tcp_socket_t* s = &tcp_socks[sock];
    return (s->state == TCP_STATE_REMOTE_CLOSED && s->rx_count == 0) ? 1 : 0;
}

int tcpip_tcp_close(int sock)
{
    if (sock < 0 || sock >= (int)NET_TCP_SOCK_MAX || !tcp_socks[sock].in_use)
        return GOROS_ERR_INVALID;
    tcp_socket_t* s = &tcp_socks[sock];
    if (s->state == TCP_STATE_ESTABLISHED)
    {
        s->state = TCP_STATE_FIN_WAIT;
        tcp_send_segment(s, TCP_FLAG_FIN | TCP_FLAG_ACK, NULL, 0);
        s->seq += 1U;
    }
    s->in_use = 0;
    s->state = TCP_STATE_CLOSED;
    return GOROS_OK;
}

void tcpip_handle_ethernet(const void* frame, uint32_t length)
{
    if (length < sizeof(eth_header_t))
        return;

    const eth_header_t* eth = (const eth_header_t*)frame;
    uint16_t type = net_ntohs(eth->ethertype);
    const uint8_t* payload = (const uint8_t*)frame + sizeof(eth_header_t);
    uint32_t payload_len = length - (uint32_t)sizeof(eth_header_t);

    if (type == ETH_TYPE_ARP)
    {
        handle_arp(payload, payload_len);
    }
    else if (type == ETH_TYPE_IPV4 && payload_len >= sizeof(ipv4_header_t))
    {
        const ipv4_header_t* ip = (const ipv4_header_t*)payload;
        uint32_t ihl = (uint32_t)(ip->ver_ihl & 0x0FU) * 4U;
        uint32_t ip_total = (uint32_t)net_ntohs(ip->total_len);
        if (ihl < 20U || ip_total < ihl || ip_total > payload_len)
            return;

        const uint8_t* l4 = payload + ihl;
        uint32_t l4_len = ip_total - ihl;

        if (ip->protocol == IP_PROTO_ICMP)
            handle_icmp(ip, l4, l4_len);
        else if (ip->protocol == IP_PROTO_UDP)
            handle_udp(ip, l4, l4_len);
        else if (ip->protocol == IP_PROTO_TCP)
            handle_tcp(ip, l4, l4_len);
    }
}
