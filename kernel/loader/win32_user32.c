#include "kernel.h"
#include "win32.h"
#include "win32_internal.h"
#include "usb.h"
#include "net.h"

/* GOROS 2.4 - user32.dll Uyumluluk Katmani
 * Pencere olusturma, alt kontroller (BUTTON/EDIT/STATIC), mesaj dongusu,
 * klavye/fare mesajlari ve GOROS compositor entegrasyonu.
 */

volatile int win32_gui_active = 0;

#define W32_WIN_MAX 64
#define W32_CLASS_MAX 64
#define W32_ACCEL_MAX 32

typedef struct
{
    int          in_use;
    HWND         hwnd;
    gui_window_t* gui;       /* NULL ise alt kontrol */
    HWND         parent;
    WCHAR        class_name[64];
    WCHAR        text[512];
    WNDPROC      wndproc;
    LONG_PTR     user_data;
    LONG_PTR     ctrl_id;
    DWORD        style;
    DWORD        ex_style;
    HINSTANCE    instance;
    HBRUSH       bg_brush;
    HFONT        font;
    int32_t      x, y;       /* ust pencere: ekran, alt kontrol: ust pencere istemci icinde */
    uint32_t     w, h;
    int          visible;
    int          focused;
    int          is_child;
    int          edit_sel_start;
    int          edit_sel_end;
} w32_win_t;

typedef struct
{
    int     in_use;
    WCHAR   name[64];
    WNDPROC wndproc;
    HBRUSH  bg_brush;
    HCURSOR cursor;
    HICON   icon;
    UINT    style;
} w32_class_t;

typedef struct
{
    int    in_use;
    ACCEL  accel[W32_ACCEL_MAX];
    int    count;
} w32_accel_t;

static w32_win_t   wins[W32_WIN_MAX];
static w32_class_t classes[W32_CLASS_MAX];
static w32_accel_t accels[16];
static w32_msg_t   msg_queue[W32_MSG_QUEUE_SIZE];
static uint32_t    msg_head = 0, msg_tail = 0;
static int         quit_posted = 0;
static HWND        focused_hwnd = NULL;
static volatile uint32_t msg_lock = 0;

static LRESULT MSABI u32_DefWindowProcW(HWND hwnd, UINT Msg, WPARAM wParam, LPARAM lParam);
void w32_gdi_draw_window(HWND hwnd);

#define default_proc u32_DefWindowProcW

static void w32_msg_lock(void)   { while (w32_lock_xchg(&msg_lock, 1)) thread_yield(); }
static void w32_msg_unlock(void) { __asm__ volatile("movl $0, %0" : "=m"(msg_lock) : : "memory"); }

void w32_msg_post(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    w32_msg_lock();
    uint32_t next = (msg_tail + 1) % W32_MSG_QUEUE_SIZE;
    if (next != msg_head)
    {
        msg_queue[msg_tail].hwnd   = hwnd;
        msg_queue[msg_tail].msg    = msg;
        msg_queue[msg_tail].wParam = wParam;
        msg_queue[msg_tail].lParam = lParam;
        msg_queue[msg_tail].time   = (DWORD)w32_ticks_ms();
        msg_queue[msg_tail].pt.x   = 0;
        msg_queue[msg_tail].pt.y   = 0;
        msg_tail = next;
    }
    else
    {
        log_warn("user32: mesaj kuyrugu dolu (msg=0x%x)", msg);
    }
    w32_msg_unlock();
}

int w32_msg_peek(w32_msg_t* out, HWND hwnd, UINT min_msg, UINT max_msg, int remove)
{
    w32_msg_lock();
    uint32_t i = msg_head;
    while (i != msg_tail)
    {
        w32_msg_t* m = &msg_queue[i];
        int match_hwnd = (hwnd == NULL || m->hwnd == hwnd || m->msg == WM_QUIT);
        int match_msg  = (m->msg >= min_msg && m->msg <= max_msg);
        if (match_hwnd && match_msg)
        {
            if (out != NULL) *out = *m;
            if (remove) msg_head = (i + 1) % W32_MSG_QUEUE_SIZE;
            w32_msg_unlock();
            return 1;
        }
        i = (i + 1) % W32_MSG_QUEUE_SIZE;
    }
    w32_msg_unlock();
    return 0;
}

void w32_msg_reset_quit(void)
{
    w32_msg_lock();
    quit_posted = 0;
    msg_head = msg_tail = 0;
    w32_msg_unlock();
    focused_hwnd = NULL;
}

int w32_msg_quit_posted(void) { return quit_posted; }

static w32_win_t* find_win(HWND hwnd)
{
    if (hwnd == NULL) return NULL;
    for (int i = 0; i < W32_WIN_MAX; i++)
        if (wins[i].in_use && wins[i].hwnd == hwnd)
            return &wins[i];
    return NULL;
}

HWND w32_window_from_gui(gui_window_t* window)
{
    if (window == NULL) return NULL;
    for (int i = 0; i < W32_WIN_MAX; i++)
        if (wins[i].in_use && wins[i].gui == window)
            return wins[i].hwnd;
    return NULL;
}

gui_window_t* w32_gui_from_window(HWND hwnd)
{
    w32_win_t* w = find_win(hwnd);
    return (w != NULL) ? w->gui : NULL;
}

WNDPROC w32_window_proc(HWND hwnd)
{
    w32_win_t* w = find_win(hwnd);
    return (w != NULL && w->wndproc != NULL) ? w->wndproc : default_proc;
}

int w32_window_is_child(HWND hwnd)
{
    w32_win_t* w = find_win(hwnd);
    return (w != NULL) ? w->is_child : 0;
}

HWND w32_window_parent(HWND hwnd)
{
    w32_win_t* w = find_win(hwnd);
    return (w != NULL) ? w->parent : NULL;
}

int w32_window_id(HWND hwnd)
{
    w32_win_t* w = find_win(hwnd);
    return (w != NULL) ? (int)w->ctrl_id : 0;
}

void w32_window_set_text(HWND hwnd, const WCHAR* text)
{
    w32_win_t* w = find_win(hwnd);
    if (w == NULL || text == NULL) return;
    w32_wcsncpy(w->text, text, 511);
    w->text[511] = 0;
    if (w->gui != NULL)
    {
        char ascii[256];
        w32_wide_to_utf8(w->text, ascii, sizeof(ascii));
        window_set_title(w->gui, ascii);
    }
    w32_invalidate_window(hwnd);
}

void w32_window_get_text(HWND hwnd, WCHAR* buf, int max_chars)
{
    w32_win_t* w = find_win(hwnd);
    if (buf == NULL || max_chars <= 0) return;
    if (w == NULL) { buf[0] = 0; return; }
    w32_wcsncpy(buf, w->text, (size_t)(max_chars - 1));
    buf[max_chars - 1] = 0;
}

int w32_window_text_len(HWND hwnd)
{
    w32_win_t* w = find_win(hwnd);
    return (w != NULL) ? (int)w32_wide_len(w->text) : 0;
}

void w32_window_set_long(HWND hwnd, int index, LONG_PTR value)
{
    w32_win_t* w = find_win(hwnd);
    if (w == NULL) return;
    if (index == GWLP_WNDPROC || index == GWL_WNDPROC) w->wndproc = (WNDPROC)(uintptr_t)value;
    else if (index == GWLP_USERDATA || index == GWL_USERDATA) w->user_data = value;
    else if (index == GWLP_ID) w->ctrl_id = value;
    else if (index == GWL_STYLE) w->style = (DWORD)value;
    else if (index == GWL_EXSTYLE) w->ex_style = (DWORD)value;
    else if (index == GWLP_HINSTANCE || index == GWL_HINSTANCE) w->instance = (HINSTANCE)(uintptr_t)value;
}

LONG_PTR w32_window_get_long(HWND hwnd, int index)
{
    w32_win_t* w = find_win(hwnd);
    if (w == NULL) return 0;
    if (index == GWLP_WNDPROC || index == GWL_WNDPROC) return (LONG_PTR)(uintptr_t)(w->wndproc ? w->wndproc : default_proc);
    if (index == GWLP_USERDATA || index == GWL_USERDATA) return w->user_data;
    if (index == GWLP_ID) return w->ctrl_id;
    if (index == GWL_STYLE) return w->style;
    if (index == GWL_EXSTYLE) return w->ex_style;
    if (index == GWLP_HINSTANCE || index == GWL_HINSTANCE) return (LONG_PTR)(uintptr_t)w->instance;
    return 0;
}

static int w32_wide_ieq_prefix(const WCHAR* a, const WCHAR* b, size_t n)
{
    if (a == NULL || b == NULL) return 0;
    for (size_t i = 0; i < n; i++)
    {
        WCHAR ca = (a[i] >= 'A' && a[i] <= 'Z') ? (WCHAR)(a[i] - 'A' + 'a') : a[i];
        WCHAR cb = (b[i] >= 'A' && b[i] <= 'Z') ? (WCHAR)(b[i] - 'A' + 'a') : b[i];
        if (ca != cb) return 0;
        if (cb == 0) return 1;
    }
    return 1;
}

void w32_set_focus_window(HWND hwnd)
{
    w32_win_t* w = find_win(hwnd);
    if (w == NULL) return;
    if (focused_hwnd != NULL && focused_hwnd != hwnd)
    {
        w32_win_t* prev = find_win(focused_hwnd);
        if (prev != NULL) prev->focused = 0;
        w32_msg_post(focused_hwnd, WM_KILLFOCUS, (WPARAM)(uintptr_t)hwnd, 0);
    }
    HWND prev_hwnd = focused_hwnd;
    focused_hwnd = hwnd;
    w->focused = 1;
    w32_msg_post(hwnd, WM_SETFOCUS, (WPARAM)(uintptr_t)prev_hwnd, 0);
}

HWND w32_get_focus_window(void) { return focused_hwnd; }

void w32_invalidate_window(HWND hwnd)
{
    GOROS_UNUSED(hwnd);
    compositor_invalidate();
}

int w32_wm_is_active(void) { return win32_gui_active; }

/* ==================== Mesaj dongusu / Girdi pompasi ==================== */

void win32_wm_pump_input(void)
{
    usb_poll();
    net_poll();
    compositor_process_input();
    taskbar_tick();
    compositor_render();
    thread_sleep(1);
}

void win32_wm_paint_pending(void)
{
    compositor_invalidate();
    compositor_render();
}

static WCHAR ascii_to_vk(char c)
{
    if (c >= 'a' && c <= 'z') return (WCHAR)(c - 'a' + 'A');
    if (c >= 'A' && c <= 'Z') return (WCHAR)c;
    if (c >= '0' && c <= '9') return (WCHAR)c;
    switch (c)
    {
    case '\r': case '\n': return VK_RETURN;
    case '\t': return VK_TAB;
    case 27:   return VK_ESCAPE;
    case 8:    return VK_BACK;
    case ' ':  return VK_SPACE;
    default:   return (WCHAR)(uint8_t)c;
    }
}

static void w32_deliver_key(HWND hwnd, char key)
{
    w32_win_t* w = find_win(hwnd);
    if (w == NULL) return;
    WCHAR vk = ascii_to_vk(key);
    WPARAM wp = (WPARAM)vk;
    LPARAM lp = 1 | ((LPARAM)(keyboard_is_key_pressed(0x1D) ? 1 : 0) << 24);
    if (w->is_child && w32_wide_ieq_prefix(w->class_name, u"EDIT", 4) && w->wndproc == default_proc)
    {
        if (key == 8) w32_control_key(hwnd, 0, 1);
        else if ((uint8_t)key >= 32 && (uint8_t)key < 127) w32_control_key(hwnd, (WCHAR)(uint8_t)key, 0);
        else if (key == '\r' || key == '\n')
        {
            w32_msg_post(hwnd, WM_KEYDOWN, VK_RETURN, lp);
            w32_msg_post(hwnd, WM_CHAR, (WPARAM)'\r', lp);
        }
        return;
    }
    w32_msg_post(hwnd, WM_KEYDOWN, wp, lp);
    if (key == '\r' || key == '\n')
        w32_msg_post(hwnd, WM_CHAR, (WPARAM)'\r', lp);
    else if (key == 8)
        w32_msg_post(hwnd, WM_CHAR, 8, lp);
    else if ((uint8_t)key >= 32 && (uint8_t)key < 127)
        w32_msg_post(hwnd, WM_CHAR, (WPARAM)(uint8_t)key, lp);
}

static void w32_gui_key(gui_window_t* gw, char key)
{
    HWND hwnd = w32_window_from_gui(gw);
    if (hwnd == NULL) return;
    HWND target = (focused_hwnd != NULL) ? focused_hwnd : hwnd;
    w32_win_t* fw = find_win(target);
    if (fw == NULL || (fw->hwnd != hwnd && fw->parent != hwnd))
        target = hwnd;
    log_info("win32 key: target=0x%llx key=0x%x", (unsigned long long)(uintptr_t)target, (unsigned)(uint8_t)key);
    w32_deliver_key(target, key);
    compositor_invalidate();
}

void w32_control_key(HWND edit, WCHAR ch, int backspace)
{
    w32_win_t* w = find_win(edit);
    if (w == NULL) return;
    size_t len = w32_wide_len(w->text);
    if (backspace)
    {
        if (len > 0) w->text[len - 1] = 0;
    }
    else if (len + 1 < 512)
    {
        w->text[len] = ch;
        w->text[len + 1] = 0;
    }
    w32_invalidate_window(edit);
}

void w32_control_click(HWND button)
{
    w32_win_t* w = find_win(button);
    if (w == NULL || w->parent == NULL) return;
    WPARAM wp = (((WPARAM)w->ctrl_id & 0xFFFF) | (0 << 16));
    LPARAM lp = (LPARAM)(uintptr_t)button;
    WNDPROC proc = w32_window_proc(w->parent);
    if (proc != NULL && proc != u32_DefWindowProcW)
    {
        log_info("win32 button: WM_COMMAND id=%u -> parent proc=0x%llx",
                 (unsigned)(w->ctrl_id & 0xFFFF), (unsigned long long)(uintptr_t)proc);
        proc(w->parent, WM_COMMAND, wp, lp);
        return;
    }
    w32_msg_post(w->parent, WM_COMMAND, wp, lp);
}

static w32_win_t* child_at(HWND parent, int32_t x, int32_t y)
{
    for (int i = 0; i < W32_WIN_MAX; i++)
    {
        w32_win_t* w = &wins[i];
        if (!w->in_use || !w->is_child || w->parent != parent || !w->visible) continue;
        if (x >= w->x && y >= w->y && x < w->x + (int32_t)w->w && y < w->y + (int32_t)w->h)
            return w;
    }
    return NULL;
}

static void w32_gui_mouse(gui_window_t* gw, int32_t x, int32_t y, uint8_t buttons)
{
    HWND hwnd = w32_window_from_gui(gw);
    if (hwnd == NULL) return;
    w32_win_t* w = find_win(hwnd);
    if (w == NULL) return;

    LPARAM lp = ((LPARAM)(uint16_t)(uint32_t)x) | (((LPARAM)(uint16_t)(uint32_t)y) << 16);
    w32_win_t* child = child_at(hwnd, x, y);
    if (child != NULL)
    {
        HWND ch = child->hwnd;
        int32_t cx = x - child->x;
        int32_t cy = y - child->y;
        LPARAM clp = ((LPARAM)(uint16_t)(uint32_t)cx) | (((LPARAM)(uint16_t)(uint32_t)cy) << 16);
        char cname[32];
        w32_wide_to_utf8(child->class_name, cname, sizeof(cname));
        log_info("win32 click: child=%s id=%d x=%d y=%d", cname, child->ctrl_id, (int)x, (int)y);
        w32_set_focus_window(ch);
        if (buttons & MOUSE_BUTTON_LEFT)
        {
            w32_msg_post(ch, WM_LBUTTONDOWN, MK_LBUTTON, clp);
            w32_msg_post(ch, WM_LBUTTONUP, 0, clp);
            if (w32_wide_ieq_prefix(child->class_name, u"BUTTON", 6))
                w32_control_click(ch);
        }
        else
        {
            w32_msg_post(ch, WM_RBUTTONDOWN, MK_RBUTTON, clp);
            w32_msg_post(ch, WM_RBUTTONUP, 0, clp);
        }
    }
    else
    {
        w32_set_focus_window(hwnd);
        if (buttons & MOUSE_BUTTON_LEFT)
        {
            w32_msg_post(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, lp);
            w32_msg_post(hwnd, WM_LBUTTONUP, 0, lp);
        }
        else
        {
            w32_msg_post(hwnd, WM_RBUTTONDOWN, MK_RBUTTON, lp);
            w32_msg_post(hwnd, WM_RBUTTONUP, 0, lp);
        }
    }
    compositor_invalidate();
}

/* ==================== Cizim / Alt kontroller ==================== */

static void w32_gui_draw(gui_window_t* gw)
{
    w32_gdi_draw_window(w32_window_from_gui(gw));
}

void w32_gdi_draw_window(HWND hwnd)
{
    w32_win_t* w = find_win(hwnd);
    if (w == NULL || w->gui == NULL || !w->gui->visible || w->gui->minimized)
        return;

    gui_window_t* gw = w->gui;
    int32_t cx = gw->x;
    int32_t cy = gw->y + (int32_t)GUI_TITLEBAR_HEIGHT;
    uint32_t cw = gw->width;
    uint32_t ch = (gw->height > GUI_TITLEBAR_HEIGHT) ? (gw->height - GUI_TITLEBAR_HEIGHT) : 0;
    const goros_theme_t* theme = theme_get();
    uint32_t bg = (theme != NULL) ? theme->window_background : 0xFFF0F0F0;

    graphics_fill_rect(cx, cy, cw, ch, bg);

    /* Uygulamanin WM_PAINT isleyicisi (GDI cizimleri) */
    WNDPROC proc = w32_window_proc(hwnd);
    if (proc != NULL)
        proc(hwnd, WM_PAINT, 0, 0);

    /* Yerlesik WebView2 viewport cizimi */
    win32_webview2_paint(hwnd);

    /* Alt kontrolleri uzerine ciz */
    for (int i = 0; i < W32_WIN_MAX; i++)
    {
        w32_win_t* c = &wins[i];
        if (!c->in_use || !c->is_child || c->parent != hwnd || !c->visible) continue;
        int32_t x = cx + c->x;
        int32_t y = cy + c->y;
        uint32_t width = c->w;
        uint32_t height = c->h;
        char label[256];
        w32_wide_to_utf8(c->text, label, sizeof(label));

        if (w32_wide_ieq_prefix(c->class_name, u"BUTTON", 6))
        {
            uint32_t fill = (theme != NULL) ? theme->button_background : 0xFFE1E4E8;
            uint32_t border = (theme != NULL) ? theme->border : 0xFF7090A8;
            graphics_fill_rect(x, y, width, height, fill);
            graphics_draw_rect(x, y, width, height, border);
            graphics_draw_line(x + 1, y + 1, x + (int32_t)width - 2, y + 1, 0xFFFFFFFFU);
            int tw = (int)strlen(label) * 6;
            int tx = x + ((int)width - tw) / 2;
            int ty = y + ((int)height - 7) / 2;
            if (tx < x + 2) tx = x + 2;
            graphics_draw_string(tx, ty, label, 0xFF182430, 0, 1);
        }
        else if (w32_wide_ieq_prefix(c->class_name, u"EDIT", 4))
        {
            graphics_fill_rect(x, y, width, height, 0xFFFFFFFFU);
            graphics_draw_rect(x, y, width, height, 0xFF7A96AD);
            graphics_draw_string(x + 4, y + (int)(height > 9 ? (height - 7) / 2 : 1),
                                 label, 0xFF102030, 0, 1);
            if (c->focused)
                graphics_fill_rect(x + 4 + (int32_t)(w32_wide_len(c->text) * 6),
                                   y + 3, 1, (int32_t)(height > 6 ? height - 6 : 4), 0xFF102030);
        }
        else /* STATIC ve digerleri */
        {
            if (theme != NULL)
                graphics_fill_rect(x, y, width, height, theme->window_background);
            int ty = y + ((int)height > 7 ? ((int)height - 7) / 2 : 0);
            graphics_draw_string(x + 2, ty, label,
                                 (theme != NULL) ? theme->text : 0xFF182430, 0, 1);
        }
    }
}

static void w32_gui_close(gui_window_t* gw)
{
    HWND hwnd = w32_window_from_gui(gw);
    if (hwnd == NULL) return;
    w32_win_t* w = find_win(hwnd);
    if (w != NULL && w->wndproc != NULL)
        w->wndproc(hwnd, WM_DESTROY, 0, 0);
    w32_msg_post(hwnd, WM_NCDESTROY, 0, 0);
    /* Alt kontrolleri serbest birak */
    for (int i = 0; i < W32_WIN_MAX; i++)
        if (wins[i].in_use && wins[i].parent == hwnd)
            wins[i].in_use = 0;
    w->in_use = 0;
    w->gui = NULL;
    if (focused_hwnd == hwnd) focused_hwnd = NULL;
    win32_gui_active = 0;
    w32_msg_post(NULL, WM_QUIT, 0, 0);
    quit_posted = 1;
    compositor_invalidate();
}

/* ==================== Varsayilan WndProc ==================== */

static LRESULT MSABI u32_DefWindowProcW(HWND hwnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    w32_win_t* w = find_win(hwnd);
    switch (Msg)
    {
    case WM_CREATE:
    case WM_PAINT:
    case WM_ERASEBKGND:
    case WM_NCPAINT:
    case WM_SIZE:
    case WM_MOVE:
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
    case WM_ACTIVATE:
    case WM_SHOWWINDOW:
    case WM_WINDOWPOSCHANGED:
    case WM_COMMAND:
    case WM_SYSCOMMAND:
    case WM_TIMER:
    case WM_MOUSEMOVE:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
        return 0;

    case WM_CLOSE:
        if (w != NULL && w->gui != NULL)
            window_destroy(w->gui);
        return 0;

    case WM_DESTROY:
        w32_msg_post(NULL, WM_QUIT, 0, 0);
        quit_posted = 1;
        return 0;

    case WM_SETTEXT:
        if (lParam != 0) w32_window_set_text(hwnd, (PCWSTR)(uintptr_t)lParam);
        return 1;

    case WM_GETTEXT:
        if (w != NULL && lParam != 0)
        {
            int n = (int)wParam;
            if (n > 0)
            {
                w32_wcsncpy((WCHAR*)(uintptr_t)lParam, w->text, (size_t)(n - 1));
                ((WCHAR*)(uintptr_t)lParam)[n - 1] = 0;
                return (LRESULT)w32_wide_len(w->text);
            }
        }
        return 0;

    case WM_GETTEXTLENGTH:
        return (LRESULT)w32_window_text_len(hwnd);

    case WM_SETFONT:
        if (w != NULL) w->font = (HFONT)(uintptr_t)wParam;
        return TRUE;

    case WM_GETFONT:
        return (w != NULL) ? (LRESULT)(uintptr_t)w->font : 0;

    case WM_CHAR:
        if (w != NULL && w->is_child && w32_wide_ieq_prefix(w->class_name, u"EDIT", 4))
        {
            WCHAR ch = (WCHAR)wParam;
            if (ch == VK_BACK) w32_control_key(hwnd, 0, 1);
            else if (ch >= 32 && ch < 127) w32_control_key(hwnd, ch, 0);
            return 0;
        }
        return 0;

    case WM_KEYDOWN:
        return 0;

    case 0x00B1: /* EM_SETSEL */
        if (w != NULL) { w->edit_sel_start = (int32_t)wParam; w->edit_sel_end = (int32_t)lParam; }
        return 0;

    case WM_NCHITTEST:
        return 1; /* HTCLIENT */

    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
    case WM_CTLCOLOREDIT:
        return (LRESULT)(uintptr_t)g32_GetStockObject(DC_BRUSH);

    default:
        return 0;
    }
}

/* ==================== Mesaj ISlevleri ==================== */

static LRESULT MSABI u32_CallWindowProcW(WNDPROC lpPrevWndFunc, HWND hwnd, UINT Msg,
                                         WPARAM wParam, LPARAM lParam)
{
    if (lpPrevWndFunc == NULL) lpPrevWndFunc = default_proc;
    return lpPrevWndFunc(hwnd, Msg, wParam, lParam);
}

static LRESULT MSABI u32_SendMessageW(HWND hwnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    w32_win_t* w = find_win(hwnd);
    if (w == NULL) return 0;
    WNDPROC proc = w32_window_proc(hwnd);
    if (proc != NULL) return proc(hwnd, Msg, wParam, lParam);
    return 0;
}

static BOOL MSABI u32_PostMessageW(HWND hwnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    w32_msg_post(hwnd, Msg, wParam, lParam);
    return TRUE;
}

static BOOL MSABI u32_PostThreadMessageW(DWORD idThread, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    GOROS_UNUSED(idThread);
    w32_msg_post(NULL, Msg, wParam, lParam);
    return TRUE;
}

static BOOL MSABI u32_GetMessageW(MSG* lpMsg, HWND hwnd, UINT wMsgFilterMin, UINT wMsgFilterMax)
{
    if (lpMsg == NULL) return -1;
    for (;;)
    {
        win32_wm_pump_input();
        w32_msg_t m;
        if (w32_msg_peek(&m, hwnd, wMsgFilterMin, wMsgFilterMax, 1))
        {
            lpMsg->hwnd    = m.hwnd;
            lpMsg->message = m.msg;
            lpMsg->wParam  = m.wParam;
            lpMsg->lParam  = m.lParam;
            lpMsg->time    = m.time;
            lpMsg->pt      = m.pt;
            lpMsg->lPrivate = 0;
            if (m.msg == WM_QUIT) return 0;
            return 1;
        }
        if (quit_posted && wMsgFilterMin == 0 && wMsgFilterMax == 0)
        {
            memset(lpMsg, 0, sizeof(*lpMsg));
            lpMsg->message = WM_QUIT;
            return 0;
        }
    }
}

static BOOL MSABI u32_PeekMessageW(MSG* lpMsg, HWND hwnd, UINT min_msg, UINT max_msg, UINT wRemoveMsg)
{
    w32_msg_t m;
    if (!w32_msg_peek(&m, hwnd, min_msg, max_msg, (wRemoveMsg & PM_REMOVE) != 0))
    {
        win32_wm_pump_input();
        if (!w32_msg_peek(&m, hwnd, min_msg, max_msg, (wRemoveMsg & PM_REMOVE) != 0))
            return FALSE;
    }
    if (lpMsg != NULL)
    {
        lpMsg->hwnd = m.hwnd; lpMsg->message = m.msg; lpMsg->wParam = m.wParam;
        lpMsg->lParam = m.lParam; lpMsg->time = m.time; lpMsg->pt = m.pt; lpMsg->lPrivate = 0;
    }
    return TRUE;
}

static BOOL MSABI u32_TranslateMessage(const MSG* lpMsg)
{
    GOROS_UNUSED(lpMsg);
    /* WM_CHAR zaten w32_gui_key tarafindan kuyruga ekleniyor. */
    return FALSE;
}

static LRESULT MSABI u32_DispatchMessageW(const MSG* lpMsg)
{
    if (lpMsg == NULL) return 0;
    w32_win_t* w = find_win(lpMsg->hwnd);
    if (w == NULL) return 0;
    WNDPROC proc = w32_window_proc(lpMsg->hwnd);
    if (proc == NULL) proc = u32_DefWindowProcW;
    if (lpMsg->message == WM_COMMAND)
        log_info("win32 dispatch: WM_COMMAND id=%u code=%u proc=0x%llx",
                 (unsigned)(lpMsg->wParam & 0xFFFFU),
                 (unsigned)((lpMsg->wParam >> 16) & 0xFFFFU),
                 (unsigned long long)(uintptr_t)proc);
    return proc(lpMsg->hwnd, lpMsg->message, lpMsg->wParam, lpMsg->lParam);
}

static void MSABI u32_PostQuitMessage(int nExitCode)
{
    quit_posted = 1;
    w32_msg_post(NULL, WM_QUIT, (WPARAM)(int32_t)nExitCode, 0);
}

static BOOL MSABI u32_TranslateAcceleratorW(HWND hwnd, HACCEL hAccTable, MSG* lpMsg)
{
    if (lpMsg == NULL || lpMsg->message != WM_KEYDOWN && lpMsg->message != WM_SYSKEYDOWN)
        return FALSE;
    uintptr_t h = (uintptr_t)hAccTable;
    if (h < 0x4000 || h >= 0x4000 + sizeof(accels) / sizeof(accels[0])) return FALSE;
    w32_accel_t* t = &accels[h - 0x4000];
    if (!t->in_use) return FALSE;
    BOOL ctrl = (keyboard_is_key_pressed(0x1D) || keyboard_is_key_pressed(0x9D));
    BOOL shift = (keyboard_is_key_pressed(0x2A) || keyboard_is_key_pressed(0x36));
    BOOL alt = (keyboard_is_key_pressed(0x38) || keyboard_is_key_pressed(0xB8));
    for (int i = 0; i < t->count; i++)
    {
        ACCEL* a = &t->accel[i];
        if (a->key != (WORD)lpMsg->wParam) continue;
        if ((a->fVirt & FCONTROL) && !ctrl) continue;
        if ((a->fVirt & FSHIFT) && !shift) continue;
        if ((a->fVirt & FALT) && !alt) continue;
        w32_msg_post(hwnd, WM_COMMAND, MAKEWPARAM(a->cmd, 1), 0);
        return TRUE;
    }
    return FALSE;
}

static HACCEL MSABI u32_CreateAcceleratorTableW(const ACCEL* lpAccel, int cEntries)
{
    for (int i = 0; i < 16; i++)
    {
        if (!accels[i].in_use)
        {
            accels[i].in_use = 1;
            accels[i].count = (cEntries < W32_ACCEL_MAX) ? cEntries : W32_ACCEL_MAX;
            if (lpAccel != NULL)
                memcpy(accels[i].accel, lpAccel, (size_t)accels[i].count * sizeof(ACCEL));
            return (HACCEL)(uintptr_t)(0x4000 + i);
        }
    }
    return NULL;
}

static BOOL MSABI u32_DestroyAcceleratorTable(HACCEL hAccel)
{
    uintptr_t h = (uintptr_t)hAccel;
    if (h < 0x4000 || h >= 0x4000 + sizeof(accels) / sizeof(accels[0])) return FALSE;
    accels[h - 0x4000].in_use = 0;
    return TRUE;
}

/* ==================== Sinif / Pencere yonetimi ==================== */

static w32_class_t* find_class(const WCHAR* name)
{
    if (name == NULL) return NULL;
    for (int i = 0; i < W32_CLASS_MAX; i++)
        if (classes[i].in_use && w32_wide_eq(classes[i].name, name))
            return &classes[i];
    return NULL;
}

static BOOL MSABI u32_RegisterClassExW(const WNDCLASSEXW* lpWndClass)
{
    if (lpWndClass == NULL || lpWndClass->lpszClassName == NULL) return FALSE;
    if (find_class(lpWndClass->lpszClassName) != NULL)
    {
        win32_set_last_error(ERROR_CLASS_ALREADY_EXISTS);
        return FALSE;
    }
    for (int i = 0; i < W32_CLASS_MAX; i++)
    {
        if (!classes[i].in_use)
        {
            classes[i].in_use = 1;
            w32_wcsncpy(classes[i].name, lpWndClass->lpszClassName, 63);
            classes[i].name[63] = 0;
            classes[i].wndproc = lpWndClass->lpfnWndProc;
            classes[i].bg_brush = lpWndClass->hbrBackground;
            classes[i].cursor = lpWndClass->hCursor;
            classes[i].icon = lpWndClass->hIcon;
            classes[i].style = lpWndClass->style;
            return TRUE;
        }
    }
    win32_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
    return FALSE;
}

static ATOM MSABI u32_RegisterClassW(const void* lpWndClass)
{
    WNDCLASSEXW ex;
    memset(&ex, 0, sizeof(ex));
    ex.cbSize = sizeof(ex);
    if (lpWndClass != NULL)
        memcpy(&ex, lpWndClass, sizeof(WNDCLASSEXA));
    return u32_RegisterClassExW(&ex) ? 1 : 0;
}

static BOOL MSABI u32_UnregisterClassW(PCWSTR lpClassName, HINSTANCE hInstance)
{
    GOROS_UNUSED(hInstance);
    w32_class_t* c = find_class(lpClassName);
    if (c == NULL) return FALSE;
    c->in_use = 0;
    return TRUE;
}

static HWND alloc_child(HWND parent, const WCHAR* class_name, WNDPROC proc,
                        int32_t x, int32_t y, uint32_t w, uint32_t h,
                        DWORD style, LONG_PTR id, PCWSTR title)
{
    for (int i = 0; i < W32_WIN_MAX; i++)
    {
        if (!wins[i].in_use)
        {
            w32_win_t* c = &wins[i];
            memset(c, 0, sizeof(*c));
            c->in_use = 1;
            c->hwnd = (HWND)(uintptr_t)(0x10000000ULL + (uint64_t)i * 16);
            c->parent = parent;
            c->is_child = 1;
            c->visible = (style & WS_VISIBLE) ? 1 : 0;
            c->style = style;
            c->ctrl_id = id;
            c->x = x; c->y = y; c->w = w; c->h = h;
            c->wndproc = (proc != NULL) ? proc : default_proc;
            w32_wcsncpy(c->class_name, class_name, 63);
            if (title != NULL) w32_wcsncpy(c->text, title, 511);
            return c->hwnd;
        }
    }
    return NULL;
}

static HWND MSABI u32_CreateWindowExW(DWORD dwExStyle, PCWSTR lpClassName, PCWSTR lpWindowName,
                                      DWORD dwStyle, int X, int Y, int nWidth, int nHeight,
                                      HWND hWndParent, HMENU hMenu, HINSTANCE hInstance, LPVOID lpParam)
{
    (void)hMenu; (void)lpParam;
    static const WCHAR cls_static[] = u"STATIC";
    const WCHAR* cls = (lpClassName != NULL) ? lpClassName : cls_static;

    WNDPROC proc = default_proc;
    w32_class_t* wc = find_class(cls);
    if (wc != NULL) proc = wc->wndproc;

    if ((dwStyle & WS_CHILD) != 0 && hWndParent != NULL)
    {
        return alloc_child(hWndParent, cls, proc, X, Y,
                           (uint32_t)(nWidth > 0 ? nWidth : 1),
                           (uint32_t)(nHeight > 0 ? nHeight : 1),
                           dwStyle, (LONG_PTR)(uintptr_t)hMenu, lpWindowName);
    }

    for (int i = 0; i < W32_WIN_MAX; i++)
    {
        if (!wins[i].in_use)
        {
            w32_win_t* w = &wins[i];
            memset(w, 0, sizeof(*w));
            w->in_use = 1;
            w->style = dwStyle;
            w->ex_style = dwExStyle;
            w->instance = hInstance;
            w->wndproc = proc;
            w->bg_brush = (wc != NULL) ? wc->bg_brush : NULL;
            w->visible = (dwStyle & WS_VISIBLE) ? 1 : 0;
            w->x = (X == (int)CW_USEDEFAULT) ? 120 : X;
            w->y = (Y == (int)CW_USEDEFAULT) ? 90 : Y;
            w->w = (uint32_t)(nWidth > 0 ? nWidth : 320);
            w->h = (uint32_t)(nHeight > 0 ? nHeight : 240);

            if (w->w > graphics_width()) w->w = graphics_width();
            if (w->h > graphics_height() - GUI_TASKBAR_HEIGHT)
                w->h = graphics_height() - GUI_TASKBAR_HEIGHT;

            char title[128] = "Window";
            if (lpWindowName != NULL) w32_wide_to_utf8(lpWindowName, title, sizeof(title));

            gui_window_t* gw = window_create(title, w->x, w->y, w->w, w->h, w32_gui_draw);
            if (gw == NULL)
            {
                w->in_use = 0;
                return NULL;
            }
            gw->on_key   = w32_gui_key;
            gw->on_mouse = w32_gui_mouse;
            gw->on_close = w32_gui_close;
            w->gui = gw;
            w->hwnd = (HWND)(uintptr_t)gw;
            if (lpWindowName != NULL) w32_wcsncpy(w->text, lpWindowName, 511);

            win32_gui_active = 1;
            w32_set_focus_window(w->hwnd);

            if (proc != NULL)
                proc(w->hwnd, WM_CREATE, 0, 0);
            if (dwStyle & WS_VISIBLE)
                proc(w->hwnd, WM_SIZE, 0, MAKELPARAM(w->w, w->h));
            compositor_invalidate();
            return w->hwnd;
        }
    }
    return NULL;
}

static BOOL MSABI u32_DestroyWindow(HWND hwnd)
{
    w32_win_t* w = find_win(hwnd);
    if (w == NULL) return FALSE;
    if (w->gui != NULL)
    {
        window_destroy(w->gui);
        return TRUE;
    }
    if (w->parent != NULL)
        w32_msg_post(w->parent, WM_COMMAND, MAKEWPARAM(w->ctrl_id, 0), (LPARAM)(uintptr_t)hwnd);
    w->in_use = 0;
    return TRUE;
}

static BOOL MSABI u32_ShowWindow(HWND hwnd, int nCmdShow)
{
    w32_win_t* w = find_win(hwnd);
    if (w == NULL) return FALSE;
    if (nCmdShow == SW_HIDE) { w->visible = 0; if (w->gui != NULL) window_hide(w->gui); }
    else
    {
        w->visible = 1;
        if (w->gui != NULL)
        {
            if (nCmdShow == SW_MAXIMIZE) window_toggle_maximize(w->gui);
            else { window_show(w->gui); window_focus(w->gui); }
        }
    }
    compositor_invalidate();
    return TRUE;
}

static BOOL MSABI u32_UpdateWindow(HWND hwnd)
{
    GOROS_UNUSED(hwnd);
    compositor_invalidate();
    compositor_render();
    return TRUE;
}

static BOOL MSABI u32_MoveWindow(HWND hwnd, int x, int y, int w, int h, BOOL bRepaint)
{
    w32_win_t* win = find_win(hwnd);
    if (win == NULL) return FALSE;
    if (win->is_child)
    {
        win->x = x; win->y = y;
        win->w = (uint32_t)(w > 0 ? w : 1);
        win->h = (uint32_t)(h > 0 ? h : 1);
    }
    else if (win->gui != NULL)
    {
        uint32_t nw = (uint32_t)(w > 0 ? w : 1);
        uint32_t nh = (uint32_t)(h > 0 ? h : 1);
        if (nw > graphics_width()) nw = graphics_width();
        if (nh > graphics_height() - GUI_TASKBAR_HEIGHT)
            nh = graphics_height() - GUI_TASKBAR_HEIGHT;
        window_move(win->gui, x, y);
        window_resize(win->gui, nw, nh);
        win->x = win->gui->x; win->y = win->gui->y;
        win->w = win->gui->width; win->h = win->gui->height;
    }
    if (bRepaint) w32_invalidate_window(hwnd);
    return TRUE;
}

static BOOL MSABI u32_SetWindowPos(HWND hwnd, HWND hWndInsertAfter, int X, int Y,
                                   int cx, int cy, UINT uFlags)
{
    GOROS_UNUSED(hWndInsertAfter); GOROS_UNUSED(uFlags);
    w32_win_t* w = find_win(hwnd);
    if (w == NULL) return FALSE;
    if (w->gui != NULL && !(uFlags & SWP_NOMOVE))
        window_move(w->gui, X, Y);
    if (w->gui != NULL && !(uFlags & SWP_NOSIZE))
        window_resize(w->gui, (uint32_t)(cx > 0 ? cx : 1), (uint32_t)(cy > 0 ? cy : 1));
    compositor_invalidate();
    return TRUE;
}

static BOOL MSABI u32_GetClientRect(HWND hwnd, RECT* lpRect)
{
    w32_win_t* w = find_win(hwnd);
    if (lpRect == NULL) return FALSE;
    lpRect->left = 0; lpRect->top = 0;
    if (w == NULL) { lpRect->right = 0; lpRect->bottom = 0; return FALSE; }
    if (w->gui != NULL)
    {
        lpRect->right = (LONG)w->gui->width;
        lpRect->bottom = (LONG)(w->gui->height > GUI_TITLEBAR_HEIGHT ?
                                w->gui->height - GUI_TITLEBAR_HEIGHT : 0);
    }
    else
    {
        lpRect->right = (LONG)w->w;
        lpRect->bottom = (LONG)w->h;
    }
    return TRUE;
}

static BOOL MSABI u32_GetWindowRect(HWND hwnd, RECT* lpRect)
{
    w32_win_t* w = find_win(hwnd);
    if (w == NULL || lpRect == NULL) return FALSE;
    if (w->gui != NULL)
    {
        lpRect->left = w->gui->x; lpRect->top = w->gui->y;
        lpRect->right = w->gui->x + (LONG)w->gui->width;
        lpRect->bottom = w->gui->y + (LONG)w->gui->height;
    }
    else
    {
        lpRect->left = w->x; lpRect->top = w->y;
        lpRect->right = w->x + (LONG)w->w; lpRect->bottom = w->y + (LONG)w->h;
    }
    return TRUE;
}

static int MSABI u32_GetWindowTextW(HWND hwnd, PWSTR lpString, int nMaxCount)
{
    if (lpString == NULL || nMaxCount <= 0) return 0;
    int len = w32_window_text_len(hwnd);
    w32_window_get_text(hwnd, lpString, nMaxCount);
    return len < nMaxCount ? len : nMaxCount - 1;
}
static int MSABI u32_GetWindowTextA(HWND hwnd, PSTR lpString, int nMaxCount)
{
    if (lpString == NULL || nMaxCount <= 0) return 0;
    WCHAR tmp[512];
    w32_window_get_text(hwnd, tmp, 512);
    return (int)w32_wide_to_utf8(tmp, lpString, (size_t)nMaxCount);
}
static int MSABI u32_GetWindowTextLengthW(HWND hwnd) { return w32_window_text_len(hwnd); }
static int MSABI u32_GetWindowTextLengthA(HWND hwnd) { return w32_window_text_len(hwnd); }
static BOOL MSABI u32_SetWindowTextW(HWND hwnd, PCWSTR lpString)
{ w32_window_set_text(hwnd, lpString); return TRUE; }
static BOOL MSABI u32_SetWindowTextA(HWND hwnd, PCSTR lpString)
{
    WCHAR tmp[512];
    if (lpString != NULL) w32_utf8_to_wide(lpString, tmp, 512);
    w32_window_set_text(hwnd, (lpString != NULL) ? tmp : NULL);
    return TRUE;
}
static BOOL MSABI u32_SetWindowLongPtrW(HWND hwnd, int nIndex, LONG_PTR dwNewLong)
{ w32_window_set_long(hwnd, nIndex, dwNewLong); return TRUE; }
static BOOL MSABI u32_SetWindowLongPtrA(HWND hwnd, int nIndex, LONG_PTR dwNewLong)
{ w32_window_set_long(hwnd, nIndex, dwNewLong); return TRUE; }
static LONG_PTR MSABI u32_GetWindowLongPtrW(HWND hwnd, int nIndex)
{ return w32_window_get_long(hwnd, nIndex); }
static LONG_PTR MSABI u32_GetWindowLongPtrA(HWND hwnd, int nIndex)
{ return w32_window_get_long(hwnd, nIndex); }
static LONG MSABI u32_SetWindowLongW(HWND hwnd, int nIndex, LONG dwNewLong)
{
    LONG old = (LONG)w32_window_get_long(hwnd, nIndex);
    w32_window_set_long(hwnd, nIndex, dwNewLong);
    return old;
}
static LONG MSABI u32_GetWindowLongW(HWND hwnd, int nIndex)
{ return (LONG)w32_window_get_long(hwnd, nIndex); }

static HWND MSABI u32_SetFocus(HWND hwnd)
{
    HWND old = focused_hwnd;
    if (find_win(hwnd) != NULL)
        w32_set_focus_window(hwnd);
    return old;
}

static HWND MSABI u32_GetFocus(void) { return focused_hwnd; }
static HWND MSABI u32_GetActiveWindow(void) { return focused_hwnd; }
static BOOL MSABI u32_IsWindow(HWND hwnd) { return find_win(hwnd) != NULL; }
static BOOL MSABI u32_IsWindowVisible(HWND hwnd)
{ w32_win_t* w = find_win(hwnd); return (w != NULL && w->visible); }
static HWND MSABI u32_GetParent(HWND hwnd)
{ w32_win_t* w = find_win(hwnd); return (w != NULL) ? w->parent : NULL; }
static HWND MSABI u32_GetDlgItem(HWND hDlg, int nIDDlgItem)
{
    for (int i = 0; i < W32_WIN_MAX; i++)
        if (wins[i].in_use && wins[i].parent == hDlg && wins[i].ctrl_id == nIDDlgItem)
            return wins[i].hwnd;
    return NULL;
}
static DWORD MSABI u32_GetWindowThreadProcessId(HWND hwnd, DWORD* lpdwProcessId)
{
    if (lpdwProcessId != NULL) *lpdwProcessId = 1;
    return (find_win(hwnd) != NULL) ? 1 : 0;
}
static BOOL MSABI u32_SetForegroundWindow(HWND hwnd)
{
    w32_win_t* w = find_win(hwnd);
    if (w == NULL) return FALSE;
    if (w->gui != NULL) window_focus(w->gui);
    return TRUE;
}
static BOOL MSABI u32_InvalidateRect(HWND hwnd, const RECT* lpRect, BOOL bErase)
{ GOROS_UNUSED(lpRect); GOROS_UNUSED(bErase); w32_invalidate_window(hwnd); return TRUE; }
static BOOL MSABI u32_RedrawWindow(HWND hwnd, const RECT* lprcUpdate, void* hrgnUpdate, UINT flags)
{ GOROS_UNUSED(lprcUpdate); GOROS_UNUSED(hrgnUpdate); GOROS_UNUSED(flags); w32_invalidate_window(hwnd); return TRUE; }
static int MSABI u32_FillRect(HDC hdc, const RECT* lprc, HBRUSH hbr)
{
    if (lprc == NULL) return 0;
    uint32_t color = 0xFFF0F0F0;
    win32_handle_t* e = w32_get_handle(hbr, W32_HANDLE_GDI);
    if (e != NULL && e->extra == GDI_OBJ_BRUSH)
        color = colorref_to_argb((COLORREF)e->offset);
    w32_gdi_rect(hdc, lprc->left, lprc->top,
                 lprc->right - lprc->left, lprc->bottom - lprc->top, 1, color);
    return 1;
}
static int MSABI u32_DrawTextW(HDC hdc, PCWSTR lpString, int nCount, RECT* lpRect, UINT uFormat)
{
    if (hdc == NULL || lpString == NULL || lpRect == NULL) return 0;
    int lines = 1;
    int y = lpRect->top;
    int n = (nCount < 0) ? (int)w32_wide_len(lpString) : nCount;
    const WCHAR* cur = lpString;
    const WCHAR* end = lpString + n;
    while (cur < end && y + 10 <= lpRect->bottom)
    {
        const WCHAR* nl = cur;
        while (nl < end && *nl != L'\n') nl++;
        int len = (int)(nl - cur);
        w32_gdi_text(hdc, lpRect->left, y, cur, len);
        y += (uFormat & DT_CALCRECT) ? 10 : 9;
        lines++;
        cur = (nl < end) ? nl + 1 : end;
    }
    return (uFormat & DT_CALCRECT) ? (y - lpRect->top) : lines;
}
static BOOL MSABI u32_DrawTextA(HDC hdc, PCSTR lpString, int nCount, RECT* lpRect, UINT uFormat)
{
    if (lpString == NULL) return FALSE;
    int n = (nCount < 0) ? (int)strlen(lpString) : nCount;
    WCHAR* w = (WCHAR*)win32_heap_alloc((size_t)n * 2 + 4, 1);
    if (w == NULL) return FALSE;
    w32_utf8_to_wide(lpString, w, (size_t)n + 1);
    u32_DrawTextW(hdc, w, n, lpRect, uFormat);
    win32_heap_free(w);
    return TRUE;
}
static int MSABI u32_GetSystemMetrics(int nIndex)
{
    switch (nIndex)
    {
    case SM_CXSCREEN: return (int)graphics_width();
    case SM_CYSCREEN: return (int)graphics_height();
    case SM_CXFULLSCREEN: return (int)graphics_width();
    case SM_CYFULLSCREEN: return (int)(graphics_height() > GUI_TASKBAR_HEIGHT ?
                                       graphics_height() - GUI_TASKBAR_HEIGHT : 0);
    case SM_CYCAPTION: return GUI_TITLEBAR_HEIGHT;
    case SM_CXBORDER: case SM_CYBORDER: return 1;
    case SM_CXCURSOR: case SM_CYICON: return 16;
    case SM_SWAPBUTTON: return 0;
    default: return 0;
    }
}
static HCURSOR MSABI u32_LoadCursorW(HINSTANCE hInstance, PCWSTR lpCursorName)
{
    GOROS_UNUSED(hInstance); GOROS_UNUSED(lpCursorName);
    return (HCURSOR)(uintptr_t)0x32532;
}
static HICON MSABI u32_LoadIconW(HINSTANCE hInstance, PCWSTR lpIconName)
{
    GOROS_UNUSED(hInstance); GOROS_UNUSED(lpIconName);
    return (HICON)(uintptr_t)0x49434F;
}
static DWORD MSABI u32_GetSysColor(int nIndex)
{
    const goros_theme_t* t = theme_get();
    if (t == NULL) return 0x00F0F0F0;
    switch (nIndex)
    {
    case COLOR_WINDOW: return argb_to_colorref(t->window_background);
    case COLOR_WINDOWTEXT: return argb_to_colorref(t->text);
    case COLOR_BTNFACE: return argb_to_colorref(t->button_background);
    case COLOR_BTNTEXT: return argb_to_colorref(t->text);
    case COLOR_HIGHLIGHT: return argb_to_colorref(t->accent);
    case COLOR_HIGHLIGHTTEXT: return argb_to_colorref(t->titlebar_text);
    default: return 0x00F0F0F0;
    }
}
static HBRUSH MSABI u32_GetSysColorBrush(int nIndex)
{ return (HBRUSH)(uintptr_t)(STOCK_BASE + COLOR_WINDOW); }
static SHORT MSABI u32_GetKeyState(int nVirtKey)
{ return (SHORT)(keyboard_is_key_pressed((uint8_t)nVirtKey) ? 0x8000 : 0); }
static SHORT MSABI u32_GetAsyncKeyState(int nVirtKey) { return u32_GetKeyState(nVirtKey); }
static BOOL MSABI u32_GetKeyboardState(BYTE* lpKeyState)
{
    if (lpKeyState == NULL) return FALSE;
    uint8_t shift = 0, ctrl = 0, alt = 0;
    keyboard_get_state(lpKeyState, NULL, &shift, &ctrl, &alt);
    return TRUE;
}
static BOOL MSABI u32_GetCursorPos(POINT* lpPoint)
{
    if (lpPoint == NULL) return FALSE;
    mouse_state_t state;
    mouse_get_state(&state);
    lpPoint->x = graphics_to_logical_x(state.x);
    lpPoint->y = graphics_to_logical_y(state.y);
    return TRUE;
}
static BOOL MSABI u32_SetCursorPos(int X, int Y) { GOROS_UNUSED(X); GOROS_UNUSED(Y); return TRUE; }
static int MSABI u32_ShowCursor(BOOL bShow) { GOROS_UNUSED(bShow); return 0; }
static BOOL MSABI u32_ScreenToClient(HWND hwnd, POINT* lpPoint)
{
    RECT r;
    if (lpPoint == NULL || !u32_GetWindowRect(hwnd, &r)) return FALSE;
    lpPoint->x -= r.left;
    lpPoint->y -= r.top + (LONG)GUI_TITLEBAR_HEIGHT;
    return TRUE;
}
static BOOL MSABI u32_ClientToScreen(HWND hwnd, POINT* lpPoint)
{
    RECT r;
    if (lpPoint == NULL || !u32_GetWindowRect(hwnd, &r)) return FALSE;
    lpPoint->x += r.left;
    lpPoint->y += r.top + (LONG)GUI_TITLEBAR_HEIGHT;
    return TRUE;
}

/* Modal MessageBoxW: GOROS uzerinde gercek bir ileti kutusu gosterir */
static HWND mb_hwnd = NULL;
static int  mb_done = 0;

static LRESULT MSABI mb_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    GOROS_UNUSED(wParam); GOROS_UNUSED(lParam);
    if (msg == WM_LBUTTONDOWN || msg == WM_KEYDOWN || msg == WM_CHAR)
    {
        mb_done = 1;
        w32_msg_post(NULL, WM_QUIT, IDOK, 0);
        return 0;
    }
    if (msg == WM_PAINT)
    {
        w32_win_t* w = find_win(hwnd);
        if (w != NULL && w->gui != NULL)
        {
            gui_window_t* gw = w->gui;
            int32_t cx = gw->x, cy = gw->y + (int32_t)GUI_TITLEBAR_HEIGHT;
            graphics_fill_rect(cx, cy, gw->width, gw->height - GUI_TITLEBAR_HEIGHT, 0xFFF4F6F8);
            char lines[4][64];
            int nlines = 0;
            char text_utf8[512];
            w32_wide_to_utf8(w->text, text_utf8, sizeof(text_utf8));
            char* p = text_utf8;
            while (*p && nlines < 4)
            {
                char* nl = strchr(p, '\n');
                size_t len = (nl != NULL) ? (size_t)(nl - p) : strlen(p);
                if (len >= sizeof(lines[0])) len = sizeof(lines[0]) - 1;
                memcpy(lines[nlines], p, len);
                lines[nlines][len] = '\0';
                nlines++;
                if (nl == NULL) break;
                p = nl + 1;
            }
            for (int i = 0; i < nlines; i++)
                graphics_draw_string(cx + 14, cy + 14 + i * 14, lines[i], 0xFF182430, 0, 1);
            graphics_fill_rect(cx + (int32_t)gw->width / 2 - 32, cy + (int32_t)gw->height - 44,
                               64, 26, 0xFFDCE8F1);
            graphics_draw_rect(cx + (int32_t)gw->width / 2 - 32, cy + (int32_t)gw->height - 44,
                               64, 26, 0xFF4B84B5);
            graphics_draw_string(cx + (int32_t)gw->width / 2 - 14,
                                 cy + (int32_t)gw->height - 37, "OK", 0xFF182430, 0, 1);
        }
        return 0;
    }
    if (msg == WM_CLOSE || msg == WM_DESTROY) { mb_done = 1; return 0; }
    return default_proc(hwnd, msg, wParam, lParam);
}

static int MSABI u32_MessageBoxW(HWND hWndOwner, PCWSTR lpText, PCWSTR lpCaption, UINT uType)
{
    GOROS_UNUSED(hWndOwner); GOROS_UNUSED(uType);
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    static const WCHAR mb_cls[] = u"GOROS_MessageBox";
    wc.lpszClassName = mb_cls;
    wc.lpfnWndProc = mb_proc;
    u32_RegisterClassExW(&wc);

    mb_done = 0;
    mb_hwnd = u32_CreateWindowExW(0, mb_cls,
                                  (lpCaption != NULL) ? lpCaption : u"GOROS",
                                  WS_OVERLAPPED | WS_VISIBLE | WS_CAPTION | WS_SYSMENU,
                                  220, 180, 460, 180, NULL, NULL, NULL, NULL);
    if (mb_hwnd == NULL)
    {
        log_warn("user32: MessageBoxW penceresi acilamadi");
        return IDOK;
    }
    w32_window_set_text(mb_hwnd, (lpText != NULL) ? lpText : u"");
    if (lpText != NULL)
    {
        char msg[256];
        w32_wide_to_utf8(lpText, msg, sizeof(msg));
        log_info("Win32 MessageBoxW: %s", msg);
    }
    compositor_invalidate();

    uint64_t start = w32_ticks_ms();
    while (!mb_done && w32_ticks_ms() - start < 60000)
        win32_wm_pump_input();
    mb_hwnd = NULL;
    return IDOK;
}

static int MSABI u32_MessageBoxA(HWND hWndOwner, PCSTR lpText, PCSTR lpCaption, UINT uType)
{
    WCHAR wt[512], wc[128];
    if (lpText != NULL) w32_utf8_to_wide(lpText, wt, 512);
    if (lpCaption != NULL) w32_utf8_to_wide(lpCaption, wc, 128);
    return u32_MessageBoxW(hWndOwner,
                           (lpText != NULL) ? wt : NULL,
                           (lpCaption != NULL) ? wc : NULL, uType);
}

/* ==================== Paint / Timer / Capture / wsprintf ==================== */

typedef struct
{
    HDC  hdc;
    BOOL fErase;
    RECT rcPaint;
    BOOL fRestore;
    BOOL fIncUpdate;
    BYTE rgbReserved[32];
} w32_paintstruct_t;

static HDC MSABI u32_BeginPaint(HWND hwnd, w32_paintstruct_t* lpPaint)
{
    HDC hdc = w32_gdi_get_window_dc(hwnd);
    if (lpPaint != NULL)
    {
        memset(lpPaint, 0, sizeof(*lpPaint));
        lpPaint->hdc = hdc;
        w32_win_t* w = find_win(hwnd);
        if (w != NULL && w->gui != NULL)
        {
            lpPaint->rcPaint.left = 0;
            lpPaint->rcPaint.top = 0;
            lpPaint->rcPaint.right = (LONG)w->gui->width;
            lpPaint->rcPaint.bottom = (LONG)(w->gui->height > GUI_TITLEBAR_HEIGHT ?
                                             w->gui->height - GUI_TITLEBAR_HEIGHT : 0);
        }
    }
    return hdc;
}

static BOOL MSABI u32_EndPaint(HWND hwnd, const w32_paintstruct_t* lpPaint)
{
    if (lpPaint != NULL && lpPaint->hdc != NULL)
        w32_gdi_release_dc(lpPaint->hdc, hwnd);
    return TRUE;
}

static uintptr_t MSABI u32_SetTimer(HWND hwnd, uintptr_t nIDEvent, UINT uElapse, void* lpTimerFunc)
{
    GOROS_UNUSED(hwnd); GOROS_UNUSED(uElapse); GOROS_UNUSED(lpTimerFunc);
    return nIDEvent ? nIDEvent : 1;
}

static BOOL MSABI u32_KillTimer(HWND hwnd, uintptr_t uIDEvent)
{
    GOROS_UNUSED(hwnd); GOROS_UNUSED(uIDEvent);
    return TRUE;
}

static HWND u32_capture_hwnd = NULL;
static HWND MSABI u32_SetCapture(HWND hwnd)
{
    HWND old = u32_capture_hwnd;
    u32_capture_hwnd = hwnd;
    return old;
}

static BOOL MSABI u32_ReleaseCapture(void)
{
    u32_capture_hwnd = NULL;
    return TRUE;
}

static HCURSOR MSABI u32_SetCursor(HCURSOR hCursor)
{
    return hCursor;
}

static int MSABI u32_wsprintfA(PSTR lpOut, PCSTR lpFmt, ...)
{
    if (lpOut == NULL || lpFmt == NULL) return 0;
    __builtin_ms_va_list ap;
    __builtin_ms_va_start(ap, lpFmt);
    size_t pos = 0;
    const size_t max_len = 1023;
    for (const char* p = lpFmt; *p && pos < max_len; p++)
    {
        if (*p != '%')
        {
            lpOut[pos++] = *p;
            continue;
        }
        p++;
        if (*p == '\0') break;
        if (*p == '%')
        {
            lpOut[pos++] = '%';
            continue;
        }
        int zero_pad = 0;
        int width = 0;
        int is_long = 0;
        if (*p == '0') { zero_pad = 1; p++; }
        while (*p >= '0' && *p <= '9') { width = width * 10 + (*p - '0'); p++; }
        while (*p == 'l' || *p == 'h') { if (*p == 'l') is_long++; p++; }
        char spec = *p;
        if (spec == '\0') break;
        if (spec == 'd' || spec == 'i' || spec == 'u' || spec == 'x' || spec == 'X' || spec == 'p')
        {
            uint64_t uv = 0;
            int neg = 0;
            int base = (spec == 'x' || spec == 'X' || spec == 'p') ? 16 : 10;
            const char* digits = (spec == 'X') ? "0123456789ABCDEF" : "0123456789abcdef";
            if (spec == 'd' || spec == 'i')
            {
                int64_t sv = is_long >= 2 ? __builtin_va_arg(ap, int64_t)
                                          : (int64_t)__builtin_va_arg(ap, int);
                if (sv < 0) { neg = 1; uv = (uint64_t)(-sv); }
                else { uv = (uint64_t)sv; }
            }
            else if (spec == 'p')
            {
                uv = (uint64_t)(uintptr_t)__builtin_va_arg(ap, void*);
                if (pos + 2 <= max_len) { lpOut[pos++] = '0'; lpOut[pos++] = 'x'; }
            }
            else
            {
                uv = is_long >= 2 ? (uint64_t)__builtin_va_arg(ap, unsigned long long)
                                  : (uint64_t)__builtin_va_arg(ap, unsigned int);
            }
            char tmp[24];
            int n = 0;
            if (uv == 0) tmp[n++] = '0';
            while (uv > 0 && n < 24) { tmp[n++] = digits[uv % (uint64_t)base]; uv /= (uint64_t)base; }
            int total = n + neg;
            char pad = zero_pad ? '0' : ' ';
            if (neg && zero_pad && pos < max_len) { lpOut[pos++] = '-'; neg = 0; }
            while (total < width && pos < max_len) { lpOut[pos++] = pad; total++; }
            if (neg && pos < max_len) lpOut[pos++] = '-';
            while (n > 0 && pos < max_len) lpOut[pos++] = tmp[--n];
        }
        else if (spec == 'c')
        {
            char ch = (char)__builtin_va_arg(ap, int);
            if (pos < max_len) lpOut[pos++] = ch;
        }
        else if (spec == 's')
        {
            const char* s = __builtin_va_arg(ap, const char*);
            if (s == NULL) s = "(null)";
            while (*s && pos < max_len) lpOut[pos++] = *s++;
        }
        else
        {
            if (pos < max_len) lpOut[pos++] = spec;
        }
    }
    lpOut[pos] = '\0';
    __builtin_ms_va_end(ap);
    return (int)pos;
}

/* ==================== user32.dll Export Tablosu ==================== */

const win32_export_t win32_user32_exports[] = {
    { "BeginPaint",              (uint64_t)(uintptr_t)u32_BeginPaint },
    { "EndPaint",                (uint64_t)(uintptr_t)u32_EndPaint },
    { "SetTimer",                (uint64_t)(uintptr_t)u32_SetTimer },
    { "KillTimer",               (uint64_t)(uintptr_t)u32_KillTimer },
    { "SetCapture",              (uint64_t)(uintptr_t)u32_SetCapture },
    { "ReleaseCapture",          (uint64_t)(uintptr_t)u32_ReleaseCapture },
    { "SetCursor",               (uint64_t)(uintptr_t)u32_SetCursor },
    { "wsprintfA",               (uint64_t)(uintptr_t)u32_wsprintfA },
    { "RegisterClassExW",        (uint64_t)(uintptr_t)u32_RegisterClassExW },
    { "RegisterClassExA",        (uint64_t)(uintptr_t)u32_RegisterClassExW },
    { "RegisterClassW",          (uint64_t)(uintptr_t)u32_RegisterClassW },
    { "RegisterClassA",          (uint64_t)(uintptr_t)u32_RegisterClassW },
    { "UnregisterClassW",        (uint64_t)(uintptr_t)u32_UnregisterClassW },
    { "CreateWindowExW",         (uint64_t)(uintptr_t)u32_CreateWindowExW },
    { "CreateWindowExA",         (uint64_t)(uintptr_t)u32_CreateWindowExW },
    { "CreateWindowW",           (uint64_t)(uintptr_t)u32_CreateWindowExW },
    { "CreateWindowA",           (uint64_t)(uintptr_t)u32_CreateWindowExW },
    { "DestroyWindow",           (uint64_t)(uintptr_t)u32_DestroyWindow },
    { "ShowWindow",              (uint64_t)(uintptr_t)u32_ShowWindow },
    { "UpdateWindow",            (uint64_t)(uintptr_t)u32_UpdateWindow },
    { "MoveWindow",              (uint64_t)(uintptr_t)u32_MoveWindow },
    { "SetWindowPos",            (uint64_t)(uintptr_t)u32_SetWindowPos },
    { "GetClientRect",           (uint64_t)(uintptr_t)u32_GetClientRect },
    { "GetWindowRect",           (uint64_t)(uintptr_t)u32_GetWindowRect },
    { "GetWindowTextW",          (uint64_t)(uintptr_t)u32_GetWindowTextW },
    { "GetWindowTextA",          (uint64_t)(uintptr_t)u32_GetWindowTextA },
    { "GetWindowTextLengthW",    (uint64_t)(uintptr_t)u32_GetWindowTextLengthW },
    { "GetWindowTextLengthA",    (uint64_t)(uintptr_t)u32_GetWindowTextLengthA },
    { "SetWindowTextW",          (uint64_t)(uintptr_t)u32_SetWindowTextW },
    { "SetWindowTextA",          (uint64_t)(uintptr_t)u32_SetWindowTextA },
    { "GetWindowThreadProcessId",(uint64_t)(uintptr_t)u32_GetWindowThreadProcessId },
    { "SetFocus",                (uint64_t)(uintptr_t)u32_SetFocus },
    { "GetFocus",                (uint64_t)(uintptr_t)u32_GetFocus },
    { "GetActiveWindow",         (uint64_t)(uintptr_t)u32_GetActiveWindow },
    { "IsWindow",                (uint64_t)(uintptr_t)u32_IsWindow },
    { "IsWindowVisible",         (uint64_t)(uintptr_t)u32_IsWindowVisible },
    { "GetParent",               (uint64_t)(uintptr_t)u32_GetParent },
    { "GetDlgItem",              (uint64_t)(uintptr_t)u32_GetDlgItem },
    { "SetForegroundWindow",     (uint64_t)(uintptr_t)u32_SetForegroundWindow },
    { "InvalidateRect",          (uint64_t)(uintptr_t)u32_InvalidateRect },
    { "RedrawWindow",            (uint64_t)(uintptr_t)u32_RedrawWindow },
    { "FillRect",                (uint64_t)(uintptr_t)u32_FillRect },
    { "DrawTextW",               (uint64_t)(uintptr_t)u32_DrawTextW },
    { "DrawTextA",               (uint64_t)(uintptr_t)u32_DrawTextA },
    { "DefWindowProcW",          (uint64_t)(uintptr_t)u32_DefWindowProcW },
    { "DefWindowProcA",          (uint64_t)(uintptr_t)u32_DefWindowProcW },
    { "CallWindowProcW",         (uint64_t)(uintptr_t)u32_CallWindowProcW },
    { "CallWindowProcA",         (uint64_t)(uintptr_t)u32_CallWindowProcW },
    { "SendMessageW",            (uint64_t)(uintptr_t)u32_SendMessageW },
    { "SendMessageA",            (uint64_t)(uintptr_t)u32_SendMessageW },
    { "PostMessageW",            (uint64_t)(uintptr_t)u32_PostMessageW },
    { "PostMessageA",            (uint64_t)(uintptr_t)u32_PostMessageW },
    { "PostThreadMessageW",      (uint64_t)(uintptr_t)u32_PostThreadMessageW },
    { "GetMessageW",             (uint64_t)(uintptr_t)u32_GetMessageW },
    { "GetMessageA",             (uint64_t)(uintptr_t)u32_GetMessageW },
    { "PeekMessageW",            (uint64_t)(uintptr_t)u32_PeekMessageW },
    { "PeekMessageA",            (uint64_t)(uintptr_t)u32_PeekMessageW },
    { "TranslateMessage",        (uint64_t)(uintptr_t)u32_TranslateMessage },
    { "DispatchMessageW",        (uint64_t)(uintptr_t)u32_DispatchMessageW },
    { "DispatchMessageA",        (uint64_t)(uintptr_t)u32_DispatchMessageW },
    { "PostQuitMessage",         (uint64_t)(uintptr_t)u32_PostQuitMessage },
    { "TranslateAcceleratorW",   (uint64_t)(uintptr_t)u32_TranslateAcceleratorW },
    { "TranslateAcceleratorA",   (uint64_t)(uintptr_t)u32_TranslateAcceleratorW },
    { "CreateAcceleratorTableW", (uint64_t)(uintptr_t)u32_CreateAcceleratorTableW },
    { "CreateAcceleratorTableA", (uint64_t)(uintptr_t)u32_CreateAcceleratorTableW },
    { "DestroyAcceleratorTable", (uint64_t)(uintptr_t)u32_DestroyAcceleratorTable },
    { "GetSystemMetrics",        (uint64_t)(uintptr_t)u32_GetSystemMetrics },
    { "LoadCursorW",             (uint64_t)(uintptr_t)u32_LoadCursorW },
    { "LoadCursorA",             (uint64_t)(uintptr_t)u32_LoadCursorW },
    { "LoadIconW",               (uint64_t)(uintptr_t)u32_LoadIconW },
    { "LoadIconA",               (uint64_t)(uintptr_t)u32_LoadIconW },
    { "MessageBoxW",             (uint64_t)(uintptr_t)u32_MessageBoxW },
    { "MessageBoxA",             (uint64_t)(uintptr_t)u32_MessageBoxA },
    { "GetSysColor",             (uint64_t)(uintptr_t)u32_GetSysColor },
    { "GetSysColorBrush",        (uint64_t)(uintptr_t)u32_GetSysColorBrush },
    { "GetKeyState",             (uint64_t)(uintptr_t)u32_GetKeyState },
    { "GetAsyncKeyState",        (uint64_t)(uintptr_t)u32_GetAsyncKeyState },
    { "GetKeyboardState",        (uint64_t)(uintptr_t)u32_GetKeyboardState },
    { "GetCursorPos",            (uint64_t)(uintptr_t)u32_GetCursorPos },
    { "SetCursorPos",            (uint64_t)(uintptr_t)u32_SetCursorPos },
    { "ShowCursor",              (uint64_t)(uintptr_t)u32_ShowCursor },
    { "ScreenToClient",          (uint64_t)(uintptr_t)u32_ScreenToClient },
    { "ClientToScreen",          (uint64_t)(uintptr_t)u32_ClientToScreen },
    { "AdjustWindowRectEx",      (uint64_t)(uintptr_t)u32_SetWindowPos },
    { "SetWindowLongPtrW",       (uint64_t)(uintptr_t)u32_SetWindowLongPtrW },
    { "SetWindowLongPtrA",       (uint64_t)(uintptr_t)u32_SetWindowLongPtrW },
    { "GetWindowLongPtrW",       (uint64_t)(uintptr_t)u32_GetWindowLongPtrW },
    { "GetWindowLongPtrA",       (uint64_t)(uintptr_t)u32_GetWindowLongPtrW },
    { "SetWindowLongW",          (uint64_t)(uintptr_t)u32_SetWindowLongPtrW },
    { "GetWindowLongW",          (uint64_t)(uintptr_t)u32_GetWindowLongPtrW },
    { NULL, 0 }
};
