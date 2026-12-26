#include "user_syscall.h"

/* GOROS 2.4 - Native ELF64 HTTP/1.0 Istemcisi
 *
 * SYS_NET_DNS + SYS_NET_TCP_* syscall'lari ile gercek bir HTTP GET
 * istegi gonderir ve yaniti konsola yazar.
 * Dillo/tarayici cekirdeginin temel ag testi olarak kullanilir.
 */

static void print_ip(uint32_t ip)
{
    u_print_uint(ip & 0xFFU);
    u_print(".");
    u_print_uint((ip >> 8) & 0xFFU);
    u_print(".");
    u_print_uint((ip >> 16) & 0xFFU);
    u_print(".");
    u_print_uint((ip >> 24) & 0xFFU);
}

int main(void)
{
    const char* host = "example.com";
    const uint16_t port = 80;

    u_print("GOROS 2.4 ELF64 HTTP Istemcisi\n");

    goros_net_user_status_t st;
    if (sys_net_status(&st) != 0 || !st.present || !st.link_up)
    {
        u_print("HATA: Ag baglantisi yok.\n");
        return 1;
    }

    u_print("Yerel IP: ");
    print_ip(st.ip);
    u_print("\nDNS cozumleniyor: ");
    u_print(host);
    u_print(" ...\n");

    uint32_t ip = 0;
    int64_t rc = sys_net_dns(host, &ip, 4000);
    if (rc != 0 || ip == 0)
    {
        u_print("HATA: DNS cozumlenemedi (kod=");
        u_print_uint((uint64_t)(rc < 0 ? -rc : rc));
        u_print(")\n");
        return 2;
    }

    u_print("IP bulundu: ");
    print_ip(ip);
    u_print("\nTCP baglaniyor...\n");

    int64_t sock = sys_net_tcp_connect(ip, port, 5000);
    if (sock < 0)
    {
        u_print("HATA: TCP baglantisi kurulamadi.\n");
        return 3;
    }

    static const char req[] =
        "GET / HTTP/1.0\r\n"
        "Host: example.com\r\n"
        "User-Agent: GOROS-HTTP/2.4\r\n"
        "Connection: close\r\n\r\n";

    int64_t sent = sys_net_tcp_send((int)sock, req, (uint32_t)(sizeof(req) - 1));
    if (sent <= 0)
    {
        u_print("HATA: HTTP istegi gonderilemedi.\n");
        sys_net_tcp_close((int)sock);
        return 4;
    }

    u_print("--- HTTP Yaniti ---\n");
    static char buf[512];
    int total = 0;
    while (total < 4096)
    {
        int64_t got = sys_net_tcp_recv((int)sock, buf, sizeof(buf) - 1, 3000);
        if (got <= 0)
            break;
        buf[got] = '\0';
        sys_write(1, buf, (uint64_t)got);
        total += (int)got;
    }

    sys_net_tcp_close((int)sock);
    u_print("\n--- Bitti (");
    u_print_uint((uint64_t)total);
    u_print(" bayt alindi) ---\n");
    return 0;
}
