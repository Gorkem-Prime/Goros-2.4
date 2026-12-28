#ifndef GOROS_KERNEL_H
#define GOROS_KERNEL_H

#include "types.h"
#include "memory.h"
#include "drivers.h"
#include "filesystem.h"

#define GOROS_KERNEL_NAME    "GOROS"
#define GOROS_KERNEL_VERSION "2.4"
#define GOROS_KERNEL_ARCH    "x86_64"

/* Çekirdek bilgileri */

typedef enum
{
    KERNEL_STATE_OFF = 0,
    KERNEL_STATE_INITIALIZING,
    KERNEL_STATE_RUNNING,
    KERNEL_STATE_PANIC
} kernel_state_t;

typedef struct
{
    const char* name;
    const char* version;
    const char* architecture;
    kernel_state_t state;
} kernel_info_t;

kernel_state_t kernel_get_state(void);
const kernel_info_t* kernel_get_info(void);
void kernel_initialize(void);
void kernel_halt(void) GOROS_NORETURN;
void kernel_panic(void) GOROS_NORETURN;

/* CPU */

#define CPU_FEATURE_FPU       (1ULL << 0)
#define CPU_FEATURE_TSC       (1ULL << 1)
#define CPU_FEATURE_MSR       (1ULL << 2)
#define CPU_FEATURE_PAE       (1ULL << 3)
#define CPU_FEATURE_APIC      (1ULL << 4)
#define CPU_FEATURE_SSE       (1ULL << 5)
#define CPU_FEATURE_SSE2      (1ULL << 6)
#define CPU_FEATURE_SSE3      (1ULL << 7)
#define CPU_FEATURE_AVX       (1ULL << 8)
#define CPU_FEATURE_LONG_MODE (1ULL << 9)

typedef struct
{
    char vendor[13];
    char brand[49];
    uint32_t max_basic_leaf;
    uint32_t max_extended_leaf;
    uint64_t features;
    uint32_t family;
    uint32_t model;
    uint32_t stepping;
} goros_cpu_info_t;

void cpu_initialize(void);
const goros_cpu_info_t* cpu_get_info(void);
int cpu_has_feature(uint64_t feature);

/* GDT */

#define GDT_KERNEL_CODE 0x08
#define GDT_KERNEL_DATA 0x10
#define GDT_USER_DATA   0x18
#define GDT_USER_CODE   0x20
#define GDT_TSS         0x28

void gdt_initialize(void);
void gdt_set_tss(uint64_t base, uint32_t limit);
void gdt_load(const void* descriptor);
void tss_load(uint16_t selector);

/* IDT */

typedef struct GOROS_PACKED
{
    uint16_t offset_low;
    uint16_t selector;
    uint8_t ist;
    uint8_t type_attr;
    uint16_t offset_middle;
    uint32_t offset_high;
    uint32_t zero;
} idt_entry_t;

typedef struct GOROS_PACKED
{
    uint16_t limit;
    uint64_t base;
} idt_descriptor_t;

void idt_initialize(void);
void idt_set_gate(uint8_t vector, uint64_t handler, uint8_t type_attr);
const idt_descriptor_t* idt_get_descriptor(void);
void idt_load(const idt_descriptor_t* descriptor);

/* Kesintiler */

#define IRQ_BASE_VECTOR    32
#define IRQ_TIMER_VECTOR   32
#define IRQ_KEYBOARD_VECTOR 33
#define IRQ_CASCADE_VECTOR 34
#define IRQ_COM2_VECTOR    35
#define IRQ_COM1_VECTOR    36
#define IRQ_MOUSE_VECTOR   44
#define IRQ_ATA_VECTOR     46

typedef struct GOROS_PACKED
{
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rbp, rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t vector;
    uint64_t error_code;
    uint64_t rip, cs, rflags, rsp, ss;
} interrupt_frame_t;

typedef void (*interrupt_handler_t)(interrupt_frame_t* frame);

void interrupts_initialize(void);
void interrupts_enable(void);
void interrupts_disable(void);
void interrupts_register_handler(uint8_t vector, interrupt_handler_t handler);
void interrupts_unregister_handler(uint8_t vector);
void interrupts_send_eoi(uint8_t irq);
void interrupt_dispatch(interrupt_frame_t* frame);
uint64_t interrupts_get_count(void);

/* Hata yönetimi */

void panic(const char* message) GOROS_NORETURN;
void panic_format(const char* format, ...) GOROS_NORETURN;
void panic_assert_fail(const char* expression, const char* file, int line) GOROS_NORETURN;

#define GOROS_ASSERT(expr) \
    ((expr) ? (void)0 : panic_assert_fail(#expr, __FILE__, __LINE__))

/* Temel kütüphane */

size_t strlen(const char* str);
int strcmp(const char* a, const char* b);
int strncmp(const char* a, const char* b, size_t n);
char* strcpy(char* dst, const char* src);
char* strncpy(char* dst, const char* src, size_t n);
char* strcat(char* dst, const char* src);
char* strchr(const char* str, int c);
char* strrchr(const char* str, int c);
char* strstr(const char* haystack, const char* needle);
unsigned long strtoul(const char* s, char** endptr, int base);
int str_starts_with(const char* str, const char* prefix);

void* memset(void* dest, int value, size_t size);
void* memcpy(void* dest, const void* src, size_t size);
void* memmove(void* dest, const void* src, size_t size);
int memcmp(const void* a, const void* b, size_t size);
void* memchr(const void* ptr, int value, size_t size);
void bzero(void* ptr, size_t size);

uint64_t math_pow(uint64_t base, uint32_t exponent);
uint64_t math_isqrt(uint64_t value);
int64_t math_abs(int64_t value);
int64_t math_min(int64_t a, int64_t b);
int64_t math_max(int64_t a, int64_t b);
uint64_t math_gcd(uint64_t a, uint64_t b);
uint64_t math_lcm(uint64_t a, uint64_t b);

int vsnprintf(char* buffer, size_t size, const char* format, va_list args);
int snprintf(char* buffer, size_t size, const char* format, ...);
void kvprintf(const char* format, va_list args);
void kprintf(const char* format, ...);

/* Süreç, iş parçacığı ve zamanlayıcı */

#define PROCESS_MAX       32
#define THREAD_MAX        64
#define THREAD_STACK_SIZE (64 * 1024)
#define SCHEDULER_HZ      1000

typedef enum
{
    PROCESS_STATE_UNUSED = 0,
    PROCESS_STATE_READY,
    PROCESS_STATE_RUNNING,
    PROCESS_STATE_BLOCKED,
    PROCESS_STATE_ZOMBIE
} process_state_t;

typedef enum
{
    THREAD_STATE_UNUSED = 0,
    THREAD_STATE_READY,
    THREAD_STATE_RUNNING,
    THREAD_STATE_BLOCKED,
    THREAD_STATE_SLEEPING,
    THREAD_STATE_ZOMBIE
} thread_state_t;

typedef void (*thread_entry_t)(void* argument);

typedef struct process
{
    uint32_t pid;
    uint32_t parent_pid;
    char name[32];
    process_state_t state;
    uint64_t cr3;
    int exit_code;
    uint32_t thread_count;
    uint64_t start_tick;
} process_t;

typedef struct thread
{
    uint32_t tid;
    uint32_t pid;
    char name[32];
    thread_state_t state;
    uint64_t rsp;
    void* stack_base;
    size_t stack_size;
    thread_entry_t entry;
    void* argument;
    uint32_t priority;
    uint32_t quantum;
    uint64_t wake_tick;
    uint64_t cpu_ticks;
    uint64_t gs_base;          /* Win32 TEB tabani (0 = normal cekirdek is parcacigi) */
} thread_t;

void process_initialize(void);
int process_create(const char* name, thread_entry_t entry, void* argument);
int process_exit(int exit_code);
void process_terminate(uint32_t pid, int exit_code);
process_t* process_get_by_pid(uint32_t pid);
process_t* process_get_by_index(uint32_t index);
process_t* process_get_current(void);
uint32_t process_get_count(void);
const char* process_state_name(process_state_t state);

void thread_initialize(void);
int thread_create(uint32_t pid, const char* name, thread_entry_t entry,
                  void* argument, uint32_t priority);
void thread_exit(void) GOROS_NORETURN;
thread_t* thread_current(void);
thread_t* thread_get_by_tid(uint32_t tid);
thread_t* thread_get_by_index(uint32_t index);
uint32_t thread_get_count(void);
void thread_yield(void);
void thread_sleep(uint64_t milliseconds);
void thread_trampoline(void);

void scheduler_initialize(void);
void scheduler_start(void);
void scheduler_tick(void);
void scheduler_schedule(void);
void scheduler_yield(void);
thread_t* scheduler_get_current(void);
uint64_t scheduler_get_ticks(void);
uint32_t scheduler_get_context_switches(void);

/* Sistem çağrıları */

#define SYS_EXIT   0
#define SYS_WRITE  1
#define SYS_READ   2
#define SYS_OPEN   3
#define SYS_CLOSE  4
#define SYS_GETPID 5
#define SYS_SLEEP  6
#define SYS_YIELD  7
#define SYS_ALLOC  8
#define SYS_FREE   9
#define SYS_UPTIME 10
#define SYS_COUNT  11

typedef struct GOROS_PACKED
{
    uint64_t rax;
    uint64_t rdi, rsi, rdx, r10, r8, r9;
    uint64_t r11, rcx;
    uint64_t rsp;
} syscall_frame_t;

void syscall_initialize(void);
void syscall_init_asm(uint64_t entry, uint64_t kernel_stack);
void syscall_set_kernel_stack(uint64_t stack_top);
int64_t syscall_dispatch(syscall_frame_t* frame);

/* Sistem servisleri */

typedef enum
{
    LOG_LEVEL_TRACE = 0,
    LOG_LEVEL_DEBUG,
    LOG_LEVEL_INFO,
    LOG_LEVEL_WARN,
    LOG_LEVEL_ERROR,
    LOG_LEVEL_FATAL
} log_level_t;

void logging_initialize(void);
void logging_set_level(log_level_t level);
log_level_t logging_get_level(void);
const char* logging_level_name(log_level_t level);
void logging_log(log_level_t level, const char* format, ...);

#define log_trace(...) logging_log(LOG_LEVEL_TRACE, __VA_ARGS__)
#define log_debug(...) logging_log(LOG_LEVEL_DEBUG, __VA_ARGS__)
#define log_info(...)  logging_log(LOG_LEVEL_INFO, __VA_ARGS__)
#define log_warn(...)  logging_log(LOG_LEVEL_WARN, __VA_ARGS__)
#define log_error(...) logging_log(LOG_LEVEL_ERROR, __VA_ARGS__)

void config_initialize(void);
int config_set(const char* key, const char* value);
void config_load_persisted(void);
void config_save_persisted(void);
const char* config_get(const char* key, const char* default_value);
int config_get_int(const char* key, int default_value);
int config_get_bool(const char* key, int default_value);
uint32_t config_get_count(void);
const char* config_get_key(uint32_t index);
const char* config_get_value(uint32_t index);

typedef enum
{
    SECURITY_ROLE_USER = 0,
    SECURITY_ROLE_ADMIN = 1
} security_role_t;

void security_initialize(void);
uint64_t security_hash(const char* data, size_t length);
int security_create_user(const char* username, const char* password, security_role_t role);
int security_authenticate(const char* username, const char* password);
uint32_t security_open_session(const char* username, const char* password);
void security_close_session(uint32_t session_id);
uint32_t security_current_session(void);
const char* security_current_user(void);
int security_is_admin(void);
uint32_t security_get_user_count(void);

void power_initialize(void);
void power_reboot(void);
void power_shutdown(void);
void power_halt(void) GOROS_NORETURN;

void system_initialize(void);
int system_is_initialized(void);
void system_shutdown(void);

/* GUI - Tema */

typedef enum
{
    THEME_MODE_DARK = 0,
    THEME_MODE_LIGHT = 1
} theme_mode_t;

typedef struct
{
    uint32_t desktop_background;
    uint32_t desktop_secondary;
    uint32_t window_background;
    uint32_t window_border;
    uint32_t window_border_active;
    uint32_t titlebar_background;
    uint32_t titlebar_active;
    uint32_t titlebar_text;
    uint32_t text;
    uint32_t text_dim;
    uint32_t accent;
    uint32_t taskbar_background;
    uint32_t taskbar_text;
    uint32_t taskbar_active;
    uint32_t button_background;
    uint32_t button_hover;
    uint32_t button_pressed;
    uint32_t border;
    uint32_t shadow;
    uint32_t error;
    uint32_t success;
    uint32_t warning;
    uint32_t cursor;
    uint32_t selection;
} goros_theme_t;

void theme_initialize(void);
const goros_theme_t* theme_get(void);
void theme_set_mode(theme_mode_t mode);
theme_mode_t theme_get_mode(void);

/* GUI - Pencere yönetimi */

#define GUI_MAX_WINDOWS 16
#define GUI_TITLEBAR_HEIGHT 32
#define GUI_TASKBAR_HEIGHT 48

typedef struct gui_window gui_window_t;

typedef enum
{
    GUI_CURSOR_ARROW = 0,
    GUI_CURSOR_IBEAM,
    GUI_CURSOR_RESIZE_WE,
    GUI_CURSOR_RESIZE_NS,
    GUI_CURSOR_RESIZE_NWSE,
    GUI_CURSOR_RESIZE_NESW
} gui_cursor_shape_t;

#define GUI_RESIZE_NONE   0x00U
#define GUI_RESIZE_LEFT   0x01U
#define GUI_RESIZE_RIGHT  0x02U
#define GUI_RESIZE_TOP    0x04U
#define GUI_RESIZE_BOTTOM 0x08U

typedef void (*window_draw_fn)(gui_window_t* window);
typedef void (*window_key_fn)(gui_window_t* window, char key);
typedef void (*window_mouse_fn)(gui_window_t* window, int32_t x, int32_t y, uint8_t buttons);
typedef void (*window_scroll_fn)(gui_window_t* window, int32_t x, int32_t y, int8_t wheel);
typedef gui_cursor_shape_t (*window_cursor_fn)(gui_window_t* window, int32_t x, int32_t y);
typedef void (*window_close_fn)(gui_window_t* window);

struct gui_window
{
    uint32_t id;
    char title[64];
    int32_t x;
    int32_t y;
    uint32_t width;
    uint32_t height;
    int visible;
    int minimized;
    int focused;
    int dragging;
    uint8_t resizing;
    int resizable;
    int maximized;
    int32_t restore_x;
    int32_t restore_y;
    uint32_t restore_width;
    uint32_t restore_height;
    int32_t drag_offset_x;
    int32_t drag_offset_y;
    int32_t drag_start_cursor_x;
    int32_t drag_start_cursor_y;
    int32_t drag_origin_x;
    int32_t drag_origin_y;
    uint32_t resize_origin_width;
    uint32_t resize_origin_height;
    uint32_t background;
    window_draw_fn on_draw;
    window_key_fn on_key;
    window_mouse_fn on_mouse;
    window_scroll_fn on_scroll;
    window_cursor_fn on_cursor;
    window_close_fn on_close;
    void* user_data;
};

void window_initialize(void);
gui_window_t* window_create(const char* title, int32_t x, int32_t y,
                            uint32_t width, uint32_t height, window_draw_fn on_draw);
void window_destroy(gui_window_t* window);
void window_focus(gui_window_t* window);
gui_window_t* window_get_focused(void);
gui_window_t* window_get_by_id(uint32_t id);
gui_window_t* window_get_by_index(uint32_t index);
gui_window_t* window_get_at(int32_t x, int32_t y);
uint32_t window_get_count(void);
void window_move(gui_window_t* window, int32_t x, int32_t y);
void window_resize(gui_window_t* window, uint32_t width, uint32_t height);
void window_toggle_maximize(gui_window_t* window);
void window_set_title(gui_window_t* window, const char* title);
void window_show(gui_window_t* window);
void window_hide(gui_window_t* window);
void window_minimize(gui_window_t* window);
void window_restore(gui_window_t* window);
void window_reflow_all(void);

/* GUI - Bileşenler */

typedef enum
{
    WIDGET_STATE_NORMAL = 0,
    WIDGET_STATE_HOVER,
    WIDGET_STATE_PRESSED,
    WIDGET_STATE_DISABLED
} widget_state_t;

int widgets_point_in_rect(int32_t px, int32_t py, int32_t x, int32_t y,
                          uint32_t width, uint32_t height);
void widgets_draw_panel(int32_t x, int32_t y, uint32_t width, uint32_t height,
                        uint32_t background, uint32_t border);
void widgets_draw_button(int32_t x, int32_t y, uint32_t width, uint32_t height,
                         const char* label, widget_state_t state);
void widgets_draw_label(int32_t x, int32_t y, const char* text, uint32_t color,
                        uint32_t scale);
void widgets_draw_text_box(int32_t x, int32_t y, uint32_t width, uint32_t height,
                           const char* text, int focused);
void widgets_draw_checkbox(int32_t x, int32_t y, const char* label, int checked);
void widgets_draw_progress(int32_t x, int32_t y, uint32_t width, uint32_t height,
                           uint32_t value, uint32_t maximum);
void widgets_draw_separator(int32_t x, int32_t y, uint32_t width);

/* GUI - Masaüstü, görev çubuğu, bileşikleştirici */

void compositor_initialize(void);
void compositor_render(void);
void compositor_draw_window(gui_window_t* window);
void compositor_process_input(void);
void compositor_invalidate(void);

void desktop_initialize(void);
void desktop_render(void);
void desktop_handle_click(int32_t x, int32_t y);
void desktop_handle_right_click(int32_t x, int32_t y);
void desktop_handle_mouse_move(int32_t x, int32_t y, uint8_t buttons);
void desktop_handle_mouse_up(int32_t x, int32_t y);
int  desktop_handle_key(char key);
void desktop_invalidate_background(void);
void desktop_display_changed(void);
const char* desktop_get_path(void);

void taskbar_initialize(void);
void taskbar_render(void);
int taskbar_handle_click(int32_t x, int32_t y);
int taskbar_handle_right_click(int32_t x, int32_t y);
int taskbar_handle_mouse_move(int32_t x, int32_t y, uint8_t buttons);
int taskbar_handle_key(char key);
void taskbar_tick(void);
void taskbar_refresh(void);
void taskbar_toggle_start_menu(void);

/* Uygulamalar */

gui_window_t* calculator_open(void);
gui_window_t* explorer_open(void);
gui_window_t* explorer_open_path(const char* path);
gui_window_t* explorer_open_file_path(const char* path);
gui_window_t* settings_open(void);
gui_window_t* controlpanel_open(void);
gui_window_t* controlpanel_open_item(const char* title);
gui_window_t* taskmanager_open(void);
int taskmanager_is_open(void);
gui_window_t* terminal_open(void);
gui_window_t* terminal_open_at(const char* initial_path);
gui_window_t* recycle_bin_open(void);
gui_window_t* browser_open(void);
gui_window_t* notepad_open(void);
gui_window_t* notepad_open_file(const char* path);
gui_window_t* imageviewer_open(void);
gui_window_t* imageviewer_open_file(const char* path);
gui_window_t* mediaplayer_open(void);
gui_window_t* mediaplayer_open_file(const char* path);

int imageviewer_decode_file(const char* path, uint32_t** out_px, uint32_t* out_w, uint32_t* out_h, char* err_out, size_t err_cap);
gui_window_t* explorer_open_file_picker(const char* title, const char* initial_path, void (*on_select)(const char* path));

void desktop_set_wallpaper_preset(int preset_index);
int desktop_get_wallpaper_preset(void);
void desktop_set_wallpaper_fit(int fit_mode);
int desktop_get_wallpaper_fit(void);
void desktop_set_wallpaper_solid(int solid);
int desktop_get_wallpaper_solid(void);
void desktop_set_wallpaper_color(uint32_t color);
uint32_t desktop_get_wallpaper_color(void);
int desktop_set_wallpaper_pixels(const uint32_t* pixels, uint32_t width, uint32_t height);
const uint32_t* desktop_get_wallpaper_pixels(uint32_t* out_w, uint32_t* out_h);

#endif /* GOROS_KERNEL_H */
