#ifndef GOROS_USERSPACE_H
#define GOROS_USERSPACE_H

#include "kernel.h"
#include "elf64.h"

/* Ek sistem cagrilari (GOROS 2.4 SYS_EXIT..SYS_UPTIME 0..10 korunur) */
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
#define SYS_IPC_WM_POST  24
#define SYS_INPUT_STATE    25
#define SYS_AUDIO_BEEP     26
#define SYS_NET_DNS        27
#define SYS_NET_TCP_CONN   28
#define SYS_NET_TCP_SEND   29
#define SYS_NET_TCP_RECV   30
#define SYS_NET_TCP_CLOSE  31

/* Framebuffer bilgisi (kullanici alanina aktarilan) */
typedef struct
{
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint32_t bpp;
} goros_fb_user_info_t;

/* Ag durumu (kullanici alanina aktarilan) */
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

/* Gercek zamanli oyun girdi durumu (basili tutulan tuslar + ok tuslari + fare) */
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

/* Dosya tanimlayici (FD) tablosu */
#define USER_MAX_FDS 16

/* IDT int 0x80 kapisi */
#define INT80_VECTOR        0x80
#define IDT_GATE_USER_INT   0xEE /* Present=1, DPL=3, Interrupt Gate=0xE */

/* 64-bit Task State Segment (TSS) */
typedef struct GOROS_PACKED
{
    uint32_t reserved0;
    uint64_t rsp0;
    uint64_t rsp1;
    uint64_t rsp2;
    uint64_t reserved1;
    uint64_t ist1;
    uint64_t ist2;
    uint64_t ist3;
    uint64_t ist4;
    uint64_t ist5;
    uint64_t ist6;
    uint64_t ist7;
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iomap_base;
} tss64_t;

/* TSS yonetimi (kernel/cpu/tss.c) */
void tss_initialize(void);
void tss_set_kernel_stack(uint64_t rsp0);
uint64_t tss_get_kernel_stack(void);

/* Ring 3 gecisi ve kullanici alani (kernel/cpu/usermode.c & usermode.S) */
void userspace_initialize(void);
int  userspace_map_page(uint64_t vaddr, uint64_t paddr, uint64_t flags);
int  userspace_prepare_stack(uint64_t* out_user_rsp);
int  user_ptr_valid(const void* ptr, size_t len);
void enter_ring3(uint64_t entry, uint64_t user_rsp, uint64_t argc, uint64_t argv) GOROS_NORETURN;
int  userspace_run_program(const char* name, uint64_t entry, uint64_t user_rsp, int* out_exit_code);
int  userspace_is_running(void);
void userspace_finish_current(int exit_code) GOROS_NORETURN;
int  userspace_handle_exception(interrupt_frame_t* frame);

/* int 0x80 sistem cagri arayuzu (kernel/syscall/syscall_int80.c) */
void    syscall_int80_initialize(void);
void    isr128(void);
int64_t syscall_int80_dispatch(interrupt_frame_t* frame);
void    user_fd_close_all(void);

#endif /* GOROS_USERSPACE_H */
