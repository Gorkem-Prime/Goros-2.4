#ifndef GOROS_WIN32_INTERNAL_H
#define GOROS_WIN32_INTERNAL_H

#include "kernel.h"
#include "win32.h"

#define MSABI __attribute__((ms_abi))

typedef struct
{
    const char* name;
    uint64_t    addr;
} win32_export_t;

extern const win32_export_t win32_kernel32_exports[];
extern const win32_export_t win32_user32_exports[];
extern const win32_export_t win32_gdi32_exports[];
extern const win32_export_t win32_crt_exports[];
extern const win32_export_t win32_ole32_exports[];
extern const win32_export_t win32_advapi32_exports[];
extern const win32_export_t win32_shell32_exports[];
extern const win32_export_t win32_webview2_exports[];

typedef enum
{
    W32_HANDLE_NONE = 0,
    W32_HANDLE_FILE,
    W32_HANDLE_EVENT,
    W32_HANDLE_SEMAPHORE,
    W32_HANDLE_THREAD,
    W32_HANDLE_FIND,
    W32_HANDLE_GDI,
    W32_HANDLE_DC
} win32_handle_kind_t;

typedef struct
{
    win32_handle_kind_t kind;
    vfs_node_t* node;
    uint64_t offset;
    int      signaled;
    int      manual_reset;
    int32_t  count;
    int32_t  max_count;
    uint32_t tid;
    char     name[128];
    uint64_t extra;
} win32_handle_t;

#define W32_MAX_HANDLES 256
#define W32_HEAP_MAGIC  0x57483248U  /* "W2HH" */
#define GDI_OBJ_PEN     1
#define GDI_OBJ_BRUSH   2
#define GDI_OBJ_FONT    3
#define GDI_OBJ_BITMAP  4
#define STOCK_BASE      0x2000

typedef struct w32_heap_block
{
    uint32_t size;
    uint32_t magic;
    uint32_t free;
    uint32_t pad;
    struct w32_heap_block* next;
} w32_heap_block_t;

extern win32_handle_t w32_handles[W32_MAX_HANDLES];

extern GOROS_PEB* w32_peb;
extern GOROS_TEB* w32_teb;
extern char       w32_cmdline_a[512];
extern WCHAR      w32_cmdline_w[512];
extern WCHAR      w32_cmdline_w[512];
extern uint64_t   w32_heap_base;
extern uint64_t   w32_heap_size;

/* win32_api.c ortak yardimcilari */
int      w32_alloc_handle(win32_handle_kind_t kind);
void     w32_free_handle(int handle);
win32_handle_t* w32_get_handle(void* h, win32_handle_kind_t kind);
void     w32_utf8_to_wide(const char* src, WCHAR* dst, size_t dst_chars);
size_t   w32_wide_to_utf8(const WCHAR* src, char* dst, size_t dst_bytes);
size_t   w32_wide_len(const WCHAR* s);
int      w32_wide_eq(const WCHAR* a, const WCHAR* b);
int      w32_wieq(const char* a, const char* b);
void     w32_wcsncpy(WCHAR* dst, const WCHAR* src, size_t max);
int      w32_wcsncmp(const WCHAR* a, const WCHAR* b, size_t max);
int      w32_lock_xchg(volatile uint32_t* ptr, uint32_t val);
void     w32_lock_init(volatile uint32_t* ptr);
void     w32_spin_acquire(volatile uint32_t* ptr);
void     w32_spin_release(volatile uint32_t* ptr);
HGDIOBJ  g32_GetStockObject(int iObject);
uint32_t colorref_to_argb(COLORREF c);
COLORREF argb_to_colorref(uint32_t c);
void     w32_gdi_draw_window(HWND hwnd);
char*    w32_vfs_path(const char* input, char* out, size_t max);
int      w32_path_is_dir(const char* vfs_path);
uint64_t w32_ticks_ms(void);
void     w32_date_time(uint16_t* year, uint16_t* month, uint16_t* day,
                       uint16_t* hour, uint16_t* minute, uint16_t* second);

/* user32 ic mesaj kuyrugu (win32_user32.c) */
typedef struct
{
    HWND   hwnd;
    UINT   msg;
    WPARAM wParam;
    LPARAM lParam;
    DWORD  time;
    POINT  pt;
} w32_msg_t;

#define W32_MSG_QUEUE_SIZE 128
void     w32_msg_post(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
int      w32_msg_peek(w32_msg_t* out, HWND hwnd, UINT min_msg, UINT max_msg, int remove);
void     w32_msg_reset_quit(void);
int      w32_msg_quit_posted(void);
HWND     w32_window_from_gui(gui_window_t* window);
gui_window_t* w32_gui_from_window(HWND hwnd);
WNDPROC  w32_window_proc(HWND hwnd);
int      w32_window_is_child(HWND hwnd);
HWND     w32_window_parent(HWND hwnd);
int      w32_window_id(HWND hwnd);
void     w32_window_set_text(HWND hwnd, const WCHAR* text);
void     w32_window_get_text(HWND hwnd, WCHAR* buf, int max_chars);
int      w32_window_text_len(HWND hwnd);
void     w32_window_set_long(HWND hwnd, int index, LONG_PTR value);
LONG_PTR w32_window_get_long(HWND hwnd, int index);
void     w32_control_click(HWND button);
void     w32_control_key(HWND edit, WCHAR ch, int backspace);
void     w32_invalidate_window(HWND hwnd);
void     w32_set_focus_window(HWND hwnd);
HWND     w32_get_focus_window(void);
int      w32_wm_is_active(void);

/* gdi32 ic (win32_gdi32.c) */
HDC      w32_gdi_get_window_dc(HWND hwnd);
void     w32_gdi_release_dc(HDC hdc, HWND hwnd);
void     w32_gdi_text(HDC hdc, int x, int y, const WCHAR* text, int len);
void     w32_gdi_rect(HDC hdc, int x, int y, int w, int h, int filled, uint32_t color);
void     w32_gdi_line(HDC hdc, int x0, int y0, int x1, int y1, uint32_t color);
void     w32_gdi_pixel(HDC hdc, int x, int y, uint32_t color);
uint32_t w32_gdi_get_pixel(HDC hdc, int x, int y);
void     w32_gdi_ellipse(HDC hdc, int x, int y, int w, int h, int filled, uint32_t color);
int      w32_gdi_text_width(const WCHAR* text, int len);

/* webview2 ic (win32_webview2.c) */
void     win32_webview2_paint(HWND hwnd);

#endif /* GOROS_WIN32_INTERNAL_H */
