#ifndef GOROS_USER_SYSCALL_H
#define GOROS_USER_SYSCALL_H

#include <stdint.h>
#include <stddef.h>

#define SYS_EXIT         0
#define SYS_WRITE        1
#define SYS_READ         2
#define SYS_OPEN         3
#define SYS_CLOSE        4
#define SYS_GETPID       5
#define SYS_SLEEP        6
#define SYS_YIELD        7
#define SYS_ALLOC        8
#define SYS_FREE         9
#define SYS_UPTIME       10
#define SYS_FREAD        11
#define SYS_EXEC         12
#define SYS_SBRK         13
#define SYS_LSEEK        14
#define SYS_IPC_SEND     15
#define SYS_IPC_RECV     16
#define SYS_SHM_CREATE   17
#define SYS_SHM_ATTACH   18
#define SYS_SHM_DETACH   19
#define SYS_FB_INFO      20
#define SYS_FB_BLIT      21
#define SYS_NET_STATUS   22
#define SYS_NET_PING     23
#define SYS_IPC_WM_POST    24
#define SYS_INPUT_STATE    25
#define SYS_AUDIO_BEEP     26
#define SYS_NET_DNS        27
#define SYS_NET_TCP_CONN   28
#define SYS_NET_TCP_SEND   29
#define SYS_NET_TCP_RECV   30
#define SYS_NET_TCP_CLOSE  31

/* PS/2 Set 1 scancode sabitleri (basili tutma kontrolu icin) */
#define SC_ESC       0x01
#define SC_1         0x02
#define SC_2         0x03
#define SC_3         0x04
#define SC_TAB       0x0F
#define SC_Q         0x10
#define SC_W         0x11
#define SC_E         0x12
#define SC_R         0x13
#define SC_ENTER     0x1C
#define SC_CTRL_L    0x1D
#define SC_A         0x1E
#define SC_S         0x1F
#define SC_D         0x20
#define SC_F         0x21
#define SC_SHIFT_L   0x2A
#define SC_X         0x2D
#define SC_M         0x32
#define SC_SHIFT_R   0x36
#define SC_SPACE     0x39
#define SC_EXT_UP    0x48
#define SC_EXT_LEFT  0x4B
#define SC_EXT_RIGHT 0x4D
#define SC_EXT_DOWN  0x50

#define MOUSE_BTN_LEFT   0x01
#define MOUSE_BTN_RIGHT  0x02
#define MOUSE_BTN_MIDDLE 0x04

typedef struct
{
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint32_t bpp;
} goros_fb_user_info_t;

typedef struct
{
    int      present;
    int      link_up;
    uint8_t  mac[6];
    uint32_t ip;
    uint32_t netmask;
    uint32_t gateway;
    uint64_t rx_packets;
    uint64_t tx_packets;
} goros_net_user_status_t;

typedef struct
{
    uint8_t keys[128];
    uint8_t ext_keys[128];
    int32_t mouse_x;
    int32_t mouse_y;
    int32_t mouse_dx;
    int32_t mouse_dy;
    uint8_t mouse_buttons;
    uint8_t shift;
    uint8_t ctrl;
    uint8_t alt;
} goros_input_state_t;

static inline int64_t goros_syscall3(uint64_t num, uint64_t a1, uint64_t a2, uint64_t a3)
{
    int64_t ret;
#ifdef GOROS_USE_SYSCALL_INSN
    register uint64_t r_a1 __asm__("rdi") = a1;
    register uint64_t r_a2 __asm__("rsi") = a2;
    register uint64_t r_a3 __asm__("rdx") = a3;
    __asm__ volatile("syscall"
                     : "=a"(ret)
                     : "a"(num), "r"(r_a1), "r"(r_a2), "r"(r_a3)
                     : "rcx", "r11", "memory");
#else
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(num), "D"(a1), "S"(a2), "d"(a3)
                     : "memory");
#endif
    return ret;
}

static inline int64_t goros_syscall2(uint64_t num, uint64_t a1, uint64_t a2)
{
    return goros_syscall3(num, a1, a2, 0);
}

static inline int64_t goros_syscall1(uint64_t num, uint64_t a1)
{
    return goros_syscall3(num, a1, 0, 0);
}

static inline int64_t goros_syscall0(uint64_t num)
{
    return goros_syscall3(num, 0, 0, 0);
}

static inline void sys_exit(int code)
{
    goros_syscall1(SYS_EXIT, (uint64_t)(int64_t)code);
    for (;;) { }
}

static inline int64_t sys_write(int fd, const void* buf, uint64_t len)
{
    return goros_syscall3(SYS_WRITE, (uint64_t)fd, (uint64_t)(uintptr_t)buf, len);
}

static inline int64_t sys_read(void* buf, uint64_t len)
{
    return goros_syscall2(SYS_READ, (uint64_t)(uintptr_t)buf, len);
}

static inline int64_t sys_open(const char* path)
{
    return goros_syscall1(SYS_OPEN, (uint64_t)(uintptr_t)path);
}

static inline int64_t sys_fread(int fd, void* buf, uint64_t len)
{
    return goros_syscall3(SYS_FREAD, (uint64_t)fd, (uint64_t)(uintptr_t)buf, len);
}

static inline int64_t sys_lseek(int fd, int64_t offset, int whence)
{
    return goros_syscall3(SYS_LSEEK, (uint64_t)fd, (uint64_t)offset, (uint64_t)whence);
}

static inline int64_t sys_close(int fd)
{
    return goros_syscall1(SYS_CLOSE, (uint64_t)fd);
}

static inline void* sys_sbrk(int64_t increment)
{
    int64_t r = goros_syscall1(SYS_SBRK, (uint64_t)increment);
    return (r == -1) ? (void*)-1 : (void*)(uintptr_t)r;
}

static inline int64_t sys_getpid(void)
{
    return goros_syscall0(SYS_GETPID);
}

static inline uint64_t sys_uptime(void)
{
    return (uint64_t)goros_syscall0(SYS_UPTIME);
}

static inline void sys_sleep(uint64_t ms)
{
    goros_syscall1(SYS_SLEEP, ms);
}

static inline void sys_yield(void)
{
    goros_syscall0(SYS_YIELD);
}

static inline int64_t sys_fb_info(goros_fb_user_info_t* info)
{
    return goros_syscall1(SYS_FB_INFO, (uint64_t)(uintptr_t)info);
}

static inline int64_t sys_fb_blit(const uint32_t* pixels, uint32_t w, uint32_t h)
{
    return goros_syscall3(SYS_FB_BLIT, (uint64_t)(uintptr_t)pixels, (uint64_t)w, (uint64_t)h);
}

static inline int64_t sys_net_status(goros_net_user_status_t* status)
{
    return goros_syscall1(SYS_NET_STATUS, (uint64_t)(uintptr_t)status);
}

static inline int64_t sys_net_ping(uint32_t ip, uint32_t timeout_ms)
{
    return goros_syscall2(SYS_NET_PING, (uint64_t)ip, (uint64_t)timeout_ms);
}

static inline int64_t sys_ipc_wm_post(uint32_t type, uint64_t win_id, uint64_t arg1)
{
    return goros_syscall3(SYS_IPC_WM_POST, (uint64_t)type, win_id, arg1);
}

static inline int64_t sys_input_state(goros_input_state_t* state)
{
    return goros_syscall1(SYS_INPUT_STATE, (uint64_t)(uintptr_t)state);
}

static inline int64_t sys_audio_beep(uint32_t freq_hz, uint32_t duration_ms)
{
    return goros_syscall2(SYS_AUDIO_BEEP, (uint64_t)freq_hz, (uint64_t)duration_ms);
}

static inline int64_t sys_net_dns(const char* hostname, uint32_t* out_ip, uint32_t timeout_ms)
{
    return goros_syscall3(SYS_NET_DNS, (uint64_t)(uintptr_t)hostname, (uint64_t)(uintptr_t)out_ip, (uint64_t)timeout_ms);
}

static inline int64_t sys_net_tcp_connect(uint32_t ip, uint16_t port, uint32_t timeout_ms)
{
    return goros_syscall3(SYS_NET_TCP_CONN, (uint64_t)ip, (uint64_t)port, (uint64_t)timeout_ms);
}

static inline int64_t sys_net_tcp_send(int sock, const void* data, uint32_t len)
{
    return goros_syscall3(SYS_NET_TCP_SEND, (uint64_t)sock, (uint64_t)(uintptr_t)data, (uint64_t)len);
}

static inline int64_t sys_net_tcp_recv(int sock, void* buf, uint32_t max_len, uint32_t timeout_ms)
{
    int64_t ret;
    __asm__ volatile("mov %5, %%r10\n\tint $0x80"
                     : "=a"(ret)
                     : "a"((uint64_t)SYS_NET_TCP_RECV), "D"((uint64_t)sock), "S"((uint64_t)(uintptr_t)buf), "d"((uint64_t)max_len), "r"((uint64_t)timeout_ms)
                     : "r10", "memory");
    return ret;
}

static inline int64_t sys_net_tcp_close(int sock)
{
    return goros_syscall1(SYS_NET_TCP_CLOSE, (uint64_t)sock);
}

static inline size_t u_strlen(const char* s)
{
    size_t n = 0;
    while (s[n] != '\0') n++;
    return n;
}

static inline void u_print(const char* s)
{
    sys_write(1, s, (uint64_t)u_strlen(s));
}

static inline void u_print_uint(uint64_t v)
{
    char buf[24];
    int i = 0;
    if (v == 0)
    {
        u_print("0");
        return;
    }
    while (v > 0 && i < 23)
    {
        buf[i++] = (char)('0' + (v % 10));
        v /= 10;
    }
    while (i > 0)
    {
        sys_write(1, &buf[--i], 1);
    }
}

#endif /* GOROS_USER_SYSCALL_H */
