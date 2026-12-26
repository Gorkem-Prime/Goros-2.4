#include "userspace.h"
#include "ipc.h"
#include "net.h"

/* GOROS 2.4 - int 0x80 Sistem Cagri Arayuzu (Newlib/IPC/SHM/FB/NET destekli)
 *
 * Kullanici uygulamalari (Ring 3) asagidaki yazmac duzeniyle 'int $0x80' cagirir:
 *   rax = sistem cagri numarasi (SYS_*)
 *   rdi = arg1, rsi = arg2, rdx = arg3, r10 = arg4, r8 = arg5, r9 = arg6
 *   donus degeri -> rax
 */

#define USER_HEAP_SIZE (2 * 1024 * 1024) /* 2 MiB sbrk havuzu (Newlib / DOOM icin) */

typedef struct
{
    int in_use;
    vfs_node_t* node;
    uint64_t offset;
} user_fd_t;

static user_fd_t user_fds[USER_MAX_FDS];
static uint8_t   user_heap_pool[USER_HEAP_SIZE] GOROS_ALIGNED(4096);
static size_t    user_heap_brk = 0;
static int32_t   prev_input_mx = 0;
static int32_t   prev_input_my = 0;
static int       prev_input_mouse_valid = 0;

static int fd_alloc(vfs_node_t* node)
{
    /* 0=stdin, 1=stdout, 2=stderr ayrilmistir; dosyalar 3'ten baslar */
    for (int i = 3; i < USER_MAX_FDS; i++)
    {
        if (!user_fds[i].in_use)
        {
            user_fds[i].in_use = 1;
            user_fds[i].node = node;
            user_fds[i].offset = 0;
            return i;
        }
    }
    return GOROS_ERR_FULL;
}

void user_fd_close_all(void)
{
    memset(user_fds, 0, sizeof(user_fds));
    user_heap_brk = 0;
}

static size_t user_strnlen(const char* s, size_t max_len)
{
    size_t n = 0;
    while (n < max_len)
    {
        if (!user_ptr_valid(s + n, 1))
            return 0;
        if (s[n] == '\0')
            return n;
        n++;
    }
    return max_len;
}

static int64_t sys_write_impl(int fd, const char* buf, uint64_t count)
{
    if (count == 0)
        return 0;

    if (!user_ptr_valid(buf, (size_t)count))
        return GOROS_ERR_PERM;

    if (fd == 1 || fd == 2)
    {
        for (uint64_t i = 0; i < count; i++)
            graphics_console_putc(buf[i]);
        return (int64_t)count;
    }

    if (fd >= 3 && fd < USER_MAX_FDS && user_fds[fd].in_use && user_fds[fd].node != NULL)
    {
        int written = vfs_write(user_fds[fd].node, buf, (size_t)count, user_fds[fd].offset);
        if (written > 0)
            user_fds[fd].offset += (uint64_t)written;
        return (int64_t)written;
    }

    return GOROS_ERR_INVALID;
}

static int64_t sys_read_impl(char* buf, uint64_t count)
{
    if (count == 0)
        return 0;

    if (!user_ptr_valid(buf, (size_t)count))
        return GOROS_ERR_PERM;

    uint64_t read = 0;
    while (read < count)
    {
        char c = keyboard_getchar();
        if (c == 0)
            break;
        if (c == '\r')
            c = '\n';
        buf[read++] = c;
        if (c == '\n')
            break;
    }
    return (int64_t)read;
}

static int64_t sys_open_impl(const char* path)
{
    size_t len = user_strnlen(path, VFS_PATH_MAX);
    if (len == 0 || len >= VFS_PATH_MAX)
        return GOROS_ERR_INVALID;

    char kpath[VFS_PATH_MAX];
    memcpy(kpath, path, len);
    kpath[len] = '\0';

    vfs_node_t* node = vfs_lookup(kpath);
    if (node == NULL)
        return GOROS_ERR_NOT_FOUND;

    return (int64_t)fd_alloc(node);
}

static int64_t sys_fread_impl(int fd, void* buf, uint64_t count)
{
    if (fd < 3 || fd >= USER_MAX_FDS || !user_fds[fd].in_use || user_fds[fd].node == NULL)
        return GOROS_ERR_INVALID;

    if (count == 0)
        return 0;

    if (!user_ptr_valid(buf, (size_t)count))
        return GOROS_ERR_PERM;

    int read = vfs_read(user_fds[fd].node, buf, (size_t)count, user_fds[fd].offset);
    if (read > 0)
        user_fds[fd].offset += (uint64_t)read;

    return (int64_t)read;
}

static int64_t sys_lseek_impl(int fd, int64_t offset, int whence)
{
    if (fd < 3 || fd >= USER_MAX_FDS || !user_fds[fd].in_use || user_fds[fd].node == NULL)
        return GOROS_ERR_INVALID;

    int64_t base = 0;
    if (whence == 0)      /* SEEK_SET */
        base = 0;
    else if (whence == 1) /* SEEK_CUR */
        base = (int64_t)user_fds[fd].offset;
    else if (whence == 2) /* SEEK_END */
        base = (int64_t)user_fds[fd].node->size;
    else
        return GOROS_ERR_INVALID;

    int64_t next = base + offset;
    if (next < 0)
        return GOROS_ERR_INVALID;

    user_fds[fd].offset = (uint64_t)next;
    return next;
}

static int64_t sys_sbrk_impl(int64_t increment)
{
    size_t prev = user_heap_brk;
    if (increment == 0)
        return (int64_t)(uintptr_t)(user_heap_pool + prev);

    int64_t next = (int64_t)prev + increment;
    if (next < 0 || (size_t)next > USER_HEAP_SIZE)
        return -1;

    user_heap_brk = (size_t)next;
    return (int64_t)(uintptr_t)(user_heap_pool + prev);
}

static int64_t sys_close_impl(int fd)
{
    if (fd < 3 || fd >= USER_MAX_FDS || !user_fds[fd].in_use)
        return GOROS_ERR_INVALID;

    user_fds[fd].in_use = 0;
    user_fds[fd].node = NULL;
    user_fds[fd].offset = 0;
    return GOROS_OK;
}

int64_t syscall_int80_dispatch(interrupt_frame_t* frame)
{
    if (frame == NULL)
        return GOROS_ERR_INVALID;

    int64_t result = GOROS_ERR_INVALID;

    switch (frame->rax)
    {
    case SYS_EXIT:
        if (userspace_is_running())
        {
            userspace_finish_current((int)frame->rdi);
        }
        result = (int64_t)process_exit((int)frame->rdi);
        break;

    case SYS_WRITE:
        result = sys_write_impl((int)frame->rdi, (const char*)(uintptr_t)frame->rsi, frame->rdx);
        break;

    case SYS_READ:
        result = sys_read_impl((char*)(uintptr_t)frame->rdi, frame->rsi);
        break;

    case SYS_OPEN:
        result = sys_open_impl((const char*)(uintptr_t)frame->rdi);
        break;

    case SYS_CLOSE:
        result = sys_close_impl((int)frame->rdi);
        break;

    case SYS_GETPID:
    {
        process_t* proc = process_get_current();
        result = (proc != NULL) ? (int64_t)proc->pid : GOROS_ERR_INVALID;
        break;
    }

    case SYS_SLEEP:
        thread_sleep(frame->rdi);
        result = GOROS_OK;
        break;

    case SYS_YIELD:
        thread_yield();
        result = GOROS_OK;
        break;

    case SYS_ALLOC:
    {
        void* mem = kmalloc((size_t)frame->rdi);
        result = (mem != NULL) ? (int64_t)(uintptr_t)mem : GOROS_ERR_NOMEM;
        break;
    }

    case SYS_FREE:
        kfree((void*)(uintptr_t)frame->rdi);
        result = GOROS_OK;
        break;

    case SYS_UPTIME:
        result = (int64_t)scheduler_get_ticks();
        break;

    case SYS_FREAD:
        result = sys_fread_impl((int)frame->rdi, (void*)(uintptr_t)frame->rsi, frame->rdx);
        break;

    case SYS_EXEC:
    {
        const char* path = (const char*)(uintptr_t)frame->rdi;
        size_t len = user_strnlen(path, VFS_PATH_MAX);
        if (len == 0 || len >= VFS_PATH_MAX)
        {
            result = GOROS_ERR_INVALID;
            break;
        }
        char kpath[VFS_PATH_MAX];
        memcpy(kpath, path, len);
        kpath[len] = '\0';

        int exit_code = 0;
        int rc = elf64_exec(kpath, &exit_code);
        result = (rc == GOROS_OK) ? (int64_t)exit_code : (int64_t)rc;
        break;
    }

    case SYS_SBRK:
        result = sys_sbrk_impl((int64_t)frame->rdi);
        break;

    case SYS_LSEEK:
        result = sys_lseek_impl((int)frame->rdi, (int64_t)frame->rsi, (int)frame->rdx);
        break;

    case SYS_IPC_SEND:
    {
        const ipc_message_t* msg = (const ipc_message_t*)(uintptr_t)frame->rsi;
        if (msg == NULL || !user_ptr_valid(msg, sizeof(ipc_message_t)))
        {
            result = GOROS_ERR_PERM;
            break;
        }
        result = (int64_t)ipc_queue_send((int)frame->rdi, msg);
        break;
    }

    case SYS_IPC_RECV:
    {
        ipc_message_t* out = (ipc_message_t*)(uintptr_t)frame->rsi;
        if (out == NULL || !user_ptr_valid(out, sizeof(ipc_message_t)))
        {
            result = GOROS_ERR_PERM;
            break;
        }
        result = (int64_t)ipc_queue_recv((int)frame->rdi, out);
        break;
    }

    case SYS_SHM_CREATE:
    {
        const char* name = (const char*)(uintptr_t)frame->rdi;
        size_t len = user_strnlen(name, IPC_NAME_MAX);
        if (len == 0 || len >= IPC_NAME_MAX)
        {
            result = GOROS_ERR_INVALID;
            break;
        }
        char kname[IPC_NAME_MAX];
        memcpy(kname, name, len);
        kname[len] = '\0';
        result = (int64_t)ipc_shm_create(kname, (size_t)frame->rsi);
        break;
    }

    case SYS_SHM_ATTACH:
        result = (int64_t)(uintptr_t)ipc_shm_attach((int)frame->rdi, NULL);
        break;

    case SYS_SHM_DETACH:
        result = (int64_t)ipc_shm_detach((int)frame->rdi);
        break;

    case SYS_FB_INFO:
    {
        goros_fb_user_info_t* out = (goros_fb_user_info_t*)(uintptr_t)frame->rdi;
        if (out == NULL || !user_ptr_valid(out, sizeof(*out)))
        {
            result = GOROS_ERR_PERM;
            break;
        }
        const framebuffer_info_t* info = framebuffer_get_info();
        out->width  = info->width;
        out->height = info->height;
        out->pitch  = info->pitch;
        out->bpp    = info->bpp;
        result = info->ready ? GOROS_OK : GOROS_ERR_IO;
        break;
    }

    case SYS_FB_BLIT:
    {
        /* rdi = xrgb32 piksel dizisi, rsi = width, rdx = height */
        const uint32_t* pixels = (const uint32_t*)(uintptr_t)frame->rdi;
        uint32_t w = (uint32_t)frame->rsi;
        uint32_t h = (uint32_t)frame->rdx;
        if (pixels == NULL || w == 0 || h == 0 || w > 1920 || h > 1080)
        {
            result = GOROS_ERR_INVALID;
            break;
        }
        size_t bytes = (size_t)w * (size_t)h * sizeof(uint32_t);
        if (!user_ptr_valid(pixels, bytes))
        {
            result = GOROS_ERR_PERM;
            break;
        }
        const framebuffer_info_t* fb = framebuffer_get_info();
        if (!fb->ready)
        {
            result = GOROS_ERR_IO;
            break;
        }
        for (uint32_t y = 0; y < h && y < fb->height; y++)
            for (uint32_t x = 0; x < w && x < fb->width; x++)
                framebuffer_put_pixel(x, y, pixels[y * w + x]);
        framebuffer_flush();
        result = GOROS_OK;
        break;
    }

    case SYS_NET_STATUS:
    {
        goros_net_user_status_t* out = (goros_net_user_status_t*)(uintptr_t)frame->rdi;
        if (out == NULL || !user_ptr_valid(out, sizeof(*out)))
        {
            result = GOROS_ERR_PERM;
            break;
        }
        const net_device_t* dev = net_get_device();
        out->present    = dev->present;
        out->link_up    = dev->link_up;
        memcpy(out->mac, dev->mac, 6);
        out->ip         = dev->ip;
        out->netmask    = dev->netmask;
        out->gateway    = dev->gateway;
        out->rx_packets = dev->rx_packets;
        out->tx_packets = dev->tx_packets;
        result = GOROS_OK;
        break;
    }

    case SYS_NET_PING:
    {
        uint32_t rtt = 0;
        int rc = tcpip_ping((uint32_t)frame->rdi, (uint32_t)frame->rsi, &rtt);
        result = (rc == GOROS_OK) ? (int64_t)rtt : (int64_t)rc;
        break;
    }

    case SYS_IPC_WM_POST:
        result = (int64_t)ipc_wm_post((uint32_t)frame->rdi, frame->rsi, frame->rdx, 0, NULL, 0);
        break;

    case SYS_INPUT_STATE:
    {
        goros_input_state_t* out = (goros_input_state_t*)(uintptr_t)frame->rdi;
        if (out == NULL || !user_ptr_valid(out, sizeof(*out)))
        {
            result = GOROS_ERR_PERM;
            break;
        }
        keyboard_get_state(out->keys, out->ext_keys, &out->shift, &out->ctrl, &out->alt);
        mouse_poll();
        mouse_state_t ms;
        memset(&ms, 0, sizeof(ms));
        mouse_get_state(&ms);
        out->mouse_x = ms.x;
        out->mouse_y = ms.y;
        if (prev_input_mouse_valid)
        {
            out->mouse_dx = ms.x - prev_input_mx;
            out->mouse_dy = ms.y - prev_input_my;
        }
        else
        {
            out->mouse_dx = 0;
            out->mouse_dy = 0;
            prev_input_mouse_valid = 1;
        }
        prev_input_mx = ms.x;
        prev_input_my = ms.y;
        out->mouse_buttons = ms.buttons;
        result = GOROS_OK;
        break;
    }

    case SYS_AUDIO_BEEP:
    {
        uint32_t freq = (uint32_t)frame->rdi;
        uint32_t dur  = (uint32_t)frame->rsi;
        if (freq > 0 && dur > 0 && dur <= 2000)
            audio_beep(freq, dur);
        result = GOROS_OK;
        break;
    }

    case SYS_NET_DNS:
    {
        const char* hostname = (const char*)(uintptr_t)frame->rdi;
        uint32_t* out_ip = (uint32_t*)(uintptr_t)frame->rsi;
        uint32_t timeout_ms = (uint32_t)frame->rdx;
        size_t len = user_strnlen(hostname, 255);
        if (len == 0 || len >= 255 || out_ip == NULL || !user_ptr_valid(out_ip, sizeof(uint32_t)))
        {
            result = GOROS_ERR_INVALID;
            break;
        }
        char khost[256];
        memcpy(khost, hostname, len);
        khost[len] = '\0';
        uint32_t ip = 0;
        int rc = tcpip_dns_resolve(khost, &ip, timeout_ms ? timeout_ms : 3000U);
        if (rc == GOROS_OK)
            *out_ip = ip;
        result = (int64_t)rc;
        break;
    }

    case SYS_NET_TCP_CONN:
        result = (int64_t)tcpip_tcp_connect((uint32_t)frame->rdi, (uint16_t)frame->rsi,
                                            frame->rdx ? (uint32_t)frame->rdx : 4000U);
        break;

    case SYS_NET_TCP_SEND:
    {
        int sock = (int)frame->rdi;
        const void* buf = (const void*)(uintptr_t)frame->rsi;
        uint32_t len = (uint32_t)frame->rdx;
        if (len > 0 && !user_ptr_valid(buf, len))
        {
            result = GOROS_ERR_PERM;
            break;
        }
        result = (int64_t)tcpip_tcp_send(sock, buf, len);
        break;
    }

    case SYS_NET_TCP_RECV:
    {
        int sock = (int)frame->rdi;
        void* buf = (void*)(uintptr_t)frame->rsi;
        uint32_t max_len = (uint32_t)frame->rdx;
        uint32_t timeout_ms = (uint32_t)frame->r10;
        if (max_len == 0 || !user_ptr_valid(buf, max_len))
        {
            result = GOROS_ERR_PERM;
            break;
        }
        result = (int64_t)tcpip_tcp_recv(sock, buf, max_len, timeout_ms ? timeout_ms : 3000U);
        break;
    }

    case SYS_NET_TCP_CLOSE:
        result = (int64_t)tcpip_tcp_close((int)frame->rdi);
        break;

    default:
        result = GOROS_ERR_UNSUPPORTED;
        break;
    }

    frame->rax = (uint64_t)result;
    return result;
}

void syscall_int80_initialize(void)
{
    memset(user_fds, 0, sizeof(user_fds));
    user_heap_brk = 0;
    prev_input_mouse_valid = 0;

    /* DPL=3 (0xEE): Ring 3 uygulamalar 'int $0x80' calistirabilir */
    idt_set_gate(INT80_VECTOR, (uint64_t)(uintptr_t)isr128, IDT_GATE_USER_INT);
    log_info("syscall: int 0x80 kapisi (DPL=3) kaydedildi (%d syscall)", SYS_NET_TCP_CLOSE + 1);
}
