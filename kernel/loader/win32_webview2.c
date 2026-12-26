#include "kernel.h"
#include "net.h"
#include "tls.h"
#include "win32.h"
#include "win32_internal.h"

/* GOROS 2.4 - Minimal built-in WebView2Loader.dll COM/runtime shim.
 * Provides CreateCoreWebView2EnvironmentWithOptions, ICoreWebView2Environment,
 * ICoreWebView2Controller, ICoreWebView2 and fetches/renders plain HTTP HTML
 * using GOROS's native TCP/IP stack (net_core/tcpip) and GDI32 window drawing.
 */

#define WV2_URL_MAX     256
#define WV2_RAW_MAX     16384
#define WV2_TEXT_MAX    8192
#define WV2_TITLE_MAX   96
#define WV2_STATUS_MAX  128
#define WV2_S_OK        0
#define WV2_E_POINTER   ((int32_t)0x80004003)

typedef int32_t (MSABI *wv2_env_handler_invoke_fn)(void* self, int32_t errorCode, void* createdEnv);
typedef int32_t (MSABI *wv2_ctrl_handler_invoke_fn)(void* self, int32_t errorCode, void* createdCtrl);

typedef struct
{
    void** vtbl;
    uint32_t ref_count;
} wv2_com_obj_t;

typedef struct
{
    HWND     parent_hwnd;
    RECT     bounds;
    int      visible;
    char     url[WV2_URL_MAX];
    char     title[WV2_TITLE_MAX];
    char     status[WV2_STATUS_MAX];
    char     raw[WV2_RAW_MAX + 1];
    char     text[WV2_TEXT_MAX + 1];
    int      http_status;
} wv2_state_t;

static wv2_state_t wv2_state;
static wv2_com_obj_t wv2_env_obj;
static wv2_com_obj_t wv2_ctrl_obj;
static wv2_com_obj_t wv2_core_obj;
static wv2_com_obj_t wv2_settings_obj;

static const WCHAR wv2_version_w[] = {
    '1','2','0','.','0','.','0','.','0',' ','(','G','O','R','O','S',')',0
};

/* ==================== Yardimcilar ==================== */

static int wv2_str_starts_ci(const char* s, const char* prefix)
{
    if (s == NULL || prefix == NULL) return 0;
    while (*prefix != '\0')
    {
        char a = *s++;
        char b = *prefix++;
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
        if (a != b) return 0;
    }
    return 1;
}

static PWSTR wv2_alloc_wide_copy(const char* utf8)
{
    if (utf8 == NULL) utf8 = "";
    size_t len = strlen(utf8);
    size_t bytes = (len + 1) * sizeof(WCHAR);
    WCHAR* out = (WCHAR*)win32_heap_alloc(bytes, 1);
    if (out != NULL)
        w32_utf8_to_wide(utf8, out, len + 1);
    return out;
}

static int wv2_parse_url(const char* url, char* host, size_t host_size,
                         uint16_t* out_port, char* path, size_t path_size,
                         int* out_use_tls)
{
    if (url == NULL || url[0] == '\0' || host == NULL || path == NULL || out_port == NULL)
        return 0;

    if (out_use_tls != NULL) *out_use_tls = 0;
    const char* p = url;
    while (*p == ' ' || *p == '\t') p++;

    int use_tls = 0;
    if (wv2_str_starts_ci(p, "https:"))
    {
        use_tls = 1;
        if (out_use_tls != NULL) *out_use_tls = 1;
        p += 6;
        while (*p == '/') p++;
    }
    else if (wv2_str_starts_ci(p, "about:"))
        return -2;
    else if (wv2_str_starts_ci(p, "http:"))
    {
        p += 5;
        while (*p == '/') p++;
    }
    if (*p == '\0') return 0;

    size_t hi = 0;
    while (*p != '\0' && *p != '/' && *p != ':' && *p != '?' && hi + 1 < host_size)
        host[hi++] = *p++;
    host[hi] = '\0';
    if (hi == 0) return 0;

    uint16_t port = use_tls ? 443U : 80U;
    if (*p == ':')
    {
        p++;
        uint32_t pv = 0;
        while (*p >= '0' && *p <= '9')
        {
            pv = pv * 10U + (uint32_t)(*p - '0');
            p++;
        }
        if (pv > 0 && pv <= 65535U) port = (uint16_t)pv;
    }
    *out_port = port;

    if (*p == '\0')
    {
        path[0] = '/';
        path[1] = '\0';
    }
    else
    {
        size_t pi = 0;
        if (*p != '/' && pi + 1 < path_size) path[pi++] = '/';
        while (*p != '\0' && pi + 1 < path_size) path[pi++] = *p++;
        path[pi] = '\0';
    }
    return 1;
}

static void wv2_extract_title(const char* html, char* out, size_t out_size)
{
    if (out == NULL || out_size == 0) return;
    out[0] = '\0';
    if (html == NULL) return;
    const char* p = html;
    while (*p != '\0')
    {
        if (*p == '<' && wv2_str_starts_ci(p, "<title"))
        {
            const char* gt = strchr(p, '>');
            if (gt == NULL) break;
            gt++;
            size_t i = 0;
            while (*gt != '\0' && !(*gt == '<' && wv2_str_starts_ci(gt, "</title")) &&
                   i + 1 < out_size)
            {
                char c = *gt++;
                if (c == '\r' || c == '\n' || c == '\t') c = ' ';
                out[i++] = c;
            }
            out[i] = '\0';
            break;
        }
        p++;
    }
}

static void wv2_html_to_text(const char* html, char* out, size_t out_size)
{
    if (out == NULL || out_size == 0) return;
    size_t oi = 0;
    int in_tag = 0;
    int skip_block = 0;
    int last_space = 1;
    int last_nl = 1;

    const char* p = html ? html : "";
    while (*p != '\0' && oi + 2 < out_size)
    {
        if (!in_tag && *p == '<')
        {
            if (wv2_str_starts_ci(p, "<script") || wv2_str_starts_ci(p, "<style"))
                skip_block = 1;
            else if (wv2_str_starts_ci(p, "</script") || wv2_str_starts_ci(p, "</style"))
                skip_block = 0;
            else if (!skip_block &&
                     (wv2_str_starts_ci(p, "<br") || wv2_str_starts_ci(p, "<p") ||
                      wv2_str_starts_ci(p, "</p") || wv2_str_starts_ci(p, "<div") ||
                      wv2_str_starts_ci(p, "</div") || wv2_str_starts_ci(p, "<h1") ||
                      wv2_str_starts_ci(p, "</h1") || wv2_str_starts_ci(p, "<h2") ||
                      wv2_str_starts_ci(p, "</h2") || wv2_str_starts_ci(p, "<li") ||
                      wv2_str_starts_ci(p, "<tr")))
            {
                if (!last_nl)
                {
                    out[oi++] = '\n';
                    last_nl = 1;
                    last_space = 1;
                }
            }
            in_tag = 1;
            p++;
            continue;
        }
        if (in_tag)
        {
            if (*p == '>') in_tag = 0;
            p++;
            continue;
        }
        if (skip_block) { p++; continue; }

        char c = *p++;
        if (c == '&')
        {
            if (wv2_str_starts_ci(p, "amp;"))       { c = '&'; p += 4; }
            else if (wv2_str_starts_ci(p, "lt;"))   { c = '<'; p += 3; }
            else if (wv2_str_starts_ci(p, "gt;"))   { c = '>'; p += 3; }
            else if (wv2_str_starts_ci(p, "quot;")) { c = '"'; p += 5; }
            else if (wv2_str_starts_ci(p, "nbsp;")) { c = ' '; p += 5; }
        }
        if (c == '\r' || c == '\n' || c == '\t' || c == ' ')
        {
            if (!last_space)
            {
                out[oi++] = ' ';
                last_space = 1;
            }
            continue;
        }
        if ((uint8_t)c >= 32 && (uint8_t)c <= 126)
        {
            out[oi++] = c;
            last_space = 0;
            last_nl = 0;
        }
    }
    out[oi] = '\0';
}

/* ==================== Pencere Cizimi ==================== */

static int wv2_paint_logged = 0;

void win32_webview2_paint(HWND hwnd)
{
    if (!wv2_state.visible || wv2_state.parent_hwnd == NULL || wv2_state.parent_hwnd != hwnd)
        return;

    gui_window_t* gw = w32_gui_from_window(hwnd);
    if (gw == NULL || !gw->visible || gw->minimized)
        return;

    int32_t cx = gw->x;
    int32_t cy = gw->y + (int32_t)GUI_TITLEBAR_HEIGHT;
    int32_t cw = (int32_t)gw->width;
    int32_t ch = (gw->height > GUI_TITLEBAR_HEIGHT) ? (int32_t)(gw->height - GUI_TITLEBAR_HEIGHT) : 0;

    int32_t bx = wv2_state.bounds.left;
    int32_t by = wv2_state.bounds.top;
    int32_t bw = wv2_state.bounds.right - wv2_state.bounds.left;
    int32_t bh = wv2_state.bounds.bottom - wv2_state.bounds.top;

    if (bw <= 0 || bh <= 0 || bw > 4096 || bh > 4096)
    {
        bx = 0;
        by = 48;
        bw = cw;
        bh = (ch > 48) ? (ch - 48) : ch;
    }
    else if (by < 48 && ch > 48)
    {
        int32_t shift = 48 - by;
        by = 48;
        bh = (bh > shift) ? (bh - shift) : bh;
    }
    if (bw <= 0 || bh <= 0)
        return;

    int32_t x = cx + bx;
    int32_t y = cy + by;
    int32_t w = bw;
    int32_t h = bh;

    if (!wv2_paint_logged)
    {
        wv2_paint_logged = 1;
        log_info("webview2: paint hwnd=0x%llx rect=%d,%d %dx%d status=%s",
                 (unsigned long long)(uintptr_t)hwnd, (int)x, (int)y, (int)w, (int)h, wv2_state.status);
    }

    graphics_fill_rect(x, y, (uint32_t)w, (uint32_t)h, 0xFFFFFFFFU);
    graphics_draw_rect(x, y, (uint32_t)w, (uint32_t)h, 0xFFCBD5E1U);
    graphics_fill_rect(x, y, (uint32_t)w, 24U, 0xFFF1F5F9U);
    graphics_draw_line(x, y + 24, x + w, y + 24, 0xFFCBD5E1U);

    char hdr_a[256];
    snprintf(hdr_a, sizeof(hdr_a), "GOROS WebView2 Shim | %s",
             wv2_state.status[0] ? wv2_state.status : "Hazir");
    graphics_draw_string(x + 8, y + 8, hdr_a, 0xFF1E293BU, 0, 1);

    int32_t ty = y + 32;
    int max_chars = (w > 24) ? ((w - 16) / 6) : 40;
    if (max_chars > 120) max_chars = 120;
    const char* p = wv2_state.text;
    while (*p != '\0' && ty + 14 <= y + h - 4)
    {
        char line[128];
        int li = 0;
        while (*p != '\0' && *p != '\n' && li < max_chars)
            line[li++] = *p++;
        if (*p == '\n') p++;
        line[li] = '\0';
        graphics_draw_string(x + 8, ty, line, 0xFF0F172AU, 0, 1);
        ty += 14;
    }
}

static void wv2_render(void)
{
    if (!wv2_state.visible || wv2_state.parent_hwnd == NULL)
        return;
    w32_invalidate_window(wv2_state.parent_hwnd);
}

static void wv2_do_navigate(const char* url)
{
    if (url == NULL) url = "";
    strncpy(wv2_state.url, url, sizeof(wv2_state.url) - 1);
    wv2_state.url[sizeof(wv2_state.url) - 1] = '\0';
    wv2_state.http_status = 0;
    wv2_state.title[0] = '\0';

    const net_device_t* dev = net_get_device();
    char host[128];
    char path[160];
    uint16_t port = 80;
    int use_tls = 0;
    int prc = wv2_parse_url(wv2_state.url, host, sizeof(host), &port, path, sizeof(path), &use_tls);

    if (prc == -2)
    {
        snprintf(wv2_state.status, sizeof(wv2_state.status), "about:blank");
        wv2_state.text[0] = '\0';
        wv2_render();
        return;
    }
    if (prc == 0)
    {
        snprintf(wv2_state.status, sizeof(wv2_state.status), "Gecersiz URL");
        snprintf(wv2_state.text, sizeof(wv2_state.text), "Gecersiz URL: %s", wv2_state.url);
        wv2_render();
        return;
    }
    if (dev == NULL || !dev->present || !dev->link_up)
    {
        snprintf(wv2_state.status, sizeof(wv2_state.status), "Ag karti hazir degil");
        snprintf(wv2_state.text, sizeof(wv2_state.text),
                 "Internet baglantisi bulunamadi.\n"
                 "QEMU ag karti (RTL8139/E1000) aktif oldugunda HTTP/HTTPS sayfalari yuklenir.\n"
                 "Istenen adres: %s", wv2_state.url);
        wv2_render();
        return;
    }

    if (use_tls)
    {
        snprintf(wv2_state.status, sizeof(wv2_state.status), "TLS 1.3 baglaniyor: %s ...", host);
        wv2_paint_logged = 0;
        wv2_render();
        int n = tls_https_get(host, port, path, wv2_state.raw, WV2_RAW_MAX);
        if (n <= 0)
        {
            snprintf(wv2_state.status, sizeof(wv2_state.status), "TLS 1.3 hatasi (kod=%d)", n);
            snprintf(wv2_state.text, sizeof(wv2_state.text),
                     "HTTPS baglantisi kurulamadi: %s:%u (kod=%d)", host, port, n);
            wv2_paint_logged = 0;
            wv2_render();
            return;
        }
        const char* body = strstr(wv2_state.raw, "\r\n\r\n");
        if (body != NULL) body += 4;
        else
        {
            body = strstr(wv2_state.raw, "\n\n");
            body = (body != NULL) ? (body + 2) : wv2_state.raw;
        }
        wv2_extract_title(body, wv2_state.title, sizeof(wv2_state.title));
        wv2_html_to_text(body, wv2_state.text, sizeof(wv2_state.text));
        snprintf(wv2_state.status, sizeof(wv2_state.status), "HTTPS | %s (%d byte)",
                 wv2_state.title[0] ? wv2_state.title : host, n);
        wv2_paint_logged = 0;
        wv2_render();
        return;
    }

    uint32_t ip = 0;
    int rc = tcpip_dns_resolve(host, &ip, 4000U);
    if (rc != GOROS_OK || ip == 0)
    {
        snprintf(wv2_state.status, sizeof(wv2_state.status), "DNS hatasi: %s", host);
        snprintf(wv2_state.text, sizeof(wv2_state.text),
                 "Alan adi cozumlenemedi: %s (kod=%d)", host, rc);
        wv2_render();
        return;
    }

    int sock = tcpip_tcp_connect(ip, port, 5000U);
    if (sock < 0)
    {
        snprintf(wv2_state.status, sizeof(wv2_state.status), "TCP baglanti hatasi");
        snprintf(wv2_state.text, sizeof(wv2_state.text),
                 "Sunucuya baglanilamadi: %s:%u (kod=%d)", host, port, sock);
        wv2_render();
        return;
    }

    char req[512];
    int req_len = snprintf(req, sizeof(req),
                           "GET %s HTTP/1.0\r\n"
                           "Host: %s\r\n"
                           "User-Agent: GOROS-WebView2/1.0\r\n"
                           "Accept: text/html,text/plain,*/*\r\n"
                           "Connection: close\r\n\r\n",
                           path, host);
    if (req_len <= 0 || tcpip_tcp_send(sock, req, (uint32_t)req_len) <= 0)
    {
        tcpip_tcp_close(sock);
        snprintf(wv2_state.status, sizeof(wv2_state.status), "HTTP istek hatasi");
        wv2_render();
        return;
    }

    size_t total = 0;
    while (total < WV2_RAW_MAX)
    {
        uint32_t space = (uint32_t)(WV2_RAW_MAX - total);
        if (space > 1024U) space = 1024U;
        int got = tcpip_tcp_recv(sock, wv2_state.raw + total, space, 3500U);
        if (got <= 0) break;
        total += (size_t)got;
    }
    wv2_state.raw[total] = '\0';
    tcpip_tcp_close(sock);

    if (total == 0)
    {
        snprintf(wv2_state.status, sizeof(wv2_state.status), "Bos yanit");
        snprintf(wv2_state.text, sizeof(wv2_state.text), "Bos yanit: %s", host);
        wv2_render();
        return;
    }

    const char* body = strstr(wv2_state.raw, "\r\n\r\n");
    if (body != NULL) body += 4;
    else
    {
        body = strstr(wv2_state.raw, "\n\n");
        body = (body != NULL) ? (body + 2) : wv2_state.raw;
    }

    wv2_extract_title(body, wv2_state.title, sizeof(wv2_state.title));
    wv2_html_to_text(body, wv2_state.text, sizeof(wv2_state.text));
    snprintf(wv2_state.status, sizeof(wv2_state.status), "%s (%u byte)",
             wv2_state.title[0] ? wv2_state.title : host, (unsigned)total);
    log_info("webview2: yuklendi %s (%u byte)", wv2_state.url, (unsigned)total);
    wv2_render();
}

/* ==================== COM Ortak ==================== */

static int32_t MSABI wv2_QueryInterface(void* self, const void* riid, void** ppvObject)
{
    GOROS_UNUSED(riid);
    if (ppvObject == NULL) return WV2_E_POINTER;
    *ppvObject = self;
    if (self != NULL) ((wv2_com_obj_t*)self)->ref_count++;
    return WV2_S_OK;
}

static uint32_t MSABI wv2_AddRef(void* self)
{
    if (self == NULL) return 1;
    return ++((wv2_com_obj_t*)self)->ref_count;
}

static uint32_t MSABI wv2_Release(void* self)
{
    if (self == NULL) return 0;
    wv2_com_obj_t* o = (wv2_com_obj_t*)self;
    if (o->ref_count > 1) o->ref_count--;
    return o->ref_count;
}

static int32_t MSABI wv2_stub_ok(void* self)
{
    GOROS_UNUSED(self);
    return WV2_S_OK;
}

/* ==================== ICoreWebView2 ==================== */

static int32_t MSABI wv2_core_get_Settings(void* self, void** settings)
{
    GOROS_UNUSED(self);
    if (settings == NULL) return WV2_E_POINTER;
    *settings = &wv2_settings_obj;
    wv2_settings_obj.ref_count++;
    return WV2_S_OK;
}

static int32_t MSABI wv2_core_get_Source(void* self, PWSTR* uri)
{
    GOROS_UNUSED(self);
    if (uri == NULL) return WV2_E_POINTER;
    *uri = wv2_alloc_wide_copy(wv2_state.url);
    return WV2_S_OK;
}

static int32_t MSABI wv2_core_Navigate(void* self, PCWSTR uri)
{
    GOROS_UNUSED(self);
    char utf8[WV2_URL_MAX];
    w32_wide_to_utf8(uri, utf8, sizeof(utf8));
    log_info("webview2: Navigate(%s)", utf8);
    wv2_do_navigate(utf8);
    return WV2_S_OK;
}

static int32_t MSABI wv2_core_NavigateToString(void* self, PCWSTR htmlContent)
{
    GOROS_UNUSED(self);
    if (htmlContent != NULL)
    {
        size_t len = w32_wide_to_utf8(htmlContent, wv2_state.raw, WV2_RAW_MAX);
        wv2_state.raw[len] = '\0';
        wv2_extract_title(wv2_state.raw, wv2_state.title, sizeof(wv2_state.title));
        wv2_html_to_text(wv2_state.raw, wv2_state.text, sizeof(wv2_state.text));
        snprintf(wv2_state.status, sizeof(wv2_state.status), "%s",
                 wv2_state.title[0] ? wv2_state.title : "HTML");
        log_info("webview2: NavigateToString (%u byte)", (unsigned)len);
        wv2_render();
    }
    return WV2_S_OK;
}

static void* wv2_core_vtbl[64];
static void* wv2_ctrl_vtbl[32];
static void* wv2_env_vtbl[16];
static void* wv2_settings_vtbl[24];

/* ==================== ICoreWebView2Controller ==================== */

static int32_t MSABI wv2_ctrl_get_IsVisible(void* self, BOOL* isVisible)
{
    GOROS_UNUSED(self);
    if (isVisible == NULL) return WV2_E_POINTER;
    *isVisible = wv2_state.visible ? TRUE : FALSE;
    return WV2_S_OK;
}

static int32_t MSABI wv2_ctrl_put_IsVisible(void* self, BOOL isVisible)
{
    GOROS_UNUSED(self);
    log_info("webview2: put_IsVisible(%d)", isVisible ? 1 : 0);
    wv2_state.visible = isVisible ? 1 : 0;
    wv2_paint_logged = 0;
    if (wv2_state.visible) wv2_render();
    return WV2_S_OK;
}

static int32_t MSABI wv2_ctrl_get_Bounds(void* self, RECT* bounds)
{
    GOROS_UNUSED(self);
    if (bounds == NULL) return WV2_E_POINTER;
    *bounds = wv2_state.bounds;
    return WV2_S_OK;
}

static int32_t MSABI wv2_ctrl_put_Bounds(void* self, const RECT* bounds)
{
    GOROS_UNUSED(self);
    if (bounds != NULL)
    {
        wv2_state.bounds = *bounds;
        log_info("webview2: put_Bounds(%d,%d,%d,%d)",
                 (int)bounds->left, (int)bounds->top, (int)bounds->right, (int)bounds->bottom);
    }
    wv2_paint_logged = 0;
    wv2_render();
    return WV2_S_OK;
}

static int32_t MSABI wv2_ctrl_get_ParentWindow(void* self, HWND* parentWindow)
{
    GOROS_UNUSED(self);
    if (parentWindow == NULL) return WV2_E_POINTER;
    *parentWindow = wv2_state.parent_hwnd;
    return WV2_S_OK;
}

static int32_t MSABI wv2_ctrl_put_ParentWindow(void* self, HWND parentWindow)
{
    GOROS_UNUSED(self);
    wv2_state.parent_hwnd = parentWindow;
    wv2_render();
    return WV2_S_OK;
}

static int32_t MSABI wv2_ctrl_get_CoreWebView2(void* self, void** coreWebView2)
{
    GOROS_UNUSED(self);
    if (coreWebView2 == NULL) return WV2_E_POINTER;
    *coreWebView2 = &wv2_core_obj;
    wv2_core_obj.ref_count++;
    return WV2_S_OK;
}

/* ==================== ICoreWebView2Environment ==================== */

static int32_t MSABI wv2_env_CreateController(void* self, HWND parentWindow, void* handler)
{
    GOROS_UNUSED(self);
    wv2_state.parent_hwnd = parentWindow;
    wv2_state.visible = 1;
    if (wv2_state.bounds.right <= wv2_state.bounds.left)
    {
        wv2_state.bounds.left = 0;
        wv2_state.bounds.top = 0;
        wv2_state.bounds.right = 780;
        wv2_state.bounds.bottom = 460;
    }
    log_info("webview2: CreateCoreWebView2Controller(hwnd=0x%llx)",
             (unsigned long long)(uintptr_t)parentWindow);

    wv2_render();

    if (handler != NULL)
    {
        void** hvtbl = *(void***)handler;
        if (hvtbl != NULL && hvtbl[3] != NULL)
        {
            wv2_ctrl_handler_invoke_fn invoke = (wv2_ctrl_handler_invoke_fn)hvtbl[3];
            wv2_ctrl_obj.ref_count++;
            invoke(handler, WV2_S_OK, &wv2_ctrl_obj);
        }
    }
    return WV2_S_OK;
}

static int32_t MSABI wv2_env_get_BrowserVersionString(void* self, PWSTR* versionInfo)
{
    GOROS_UNUSED(self);
    if (versionInfo == NULL) return WV2_E_POINTER;
    *versionInfo = wv2_alloc_wide_copy("120.0.0.0 (GOROS)");
    return WV2_S_OK;
}

static void wv2_init_once(void)
{
    static int inited = 0;
    if (inited) return;
    inited = 1;

    memset(&wv2_state, 0, sizeof(wv2_state));
    strcpy(wv2_state.status, "Hazir (GOROS WebView2 Shim)");
    strcpy(wv2_state.text, "GOROS yerlesik WebView2 shim hazir.\nDuz HTTP sayfalari desteklenir.");

    for (int i = 0; i < 64; i++) wv2_core_vtbl[i] = (void*)wv2_stub_ok;
    wv2_core_vtbl[0] = (void*)wv2_QueryInterface;
    wv2_core_vtbl[1] = (void*)wv2_AddRef;
    wv2_core_vtbl[2] = (void*)wv2_Release;
    wv2_core_vtbl[3] = (void*)wv2_core_get_Settings;
    wv2_core_vtbl[4] = (void*)wv2_core_get_Source;
    wv2_core_vtbl[5] = (void*)wv2_core_Navigate;
    wv2_core_vtbl[6] = (void*)wv2_core_NavigateToString;

    for (int i = 0; i < 32; i++) wv2_ctrl_vtbl[i] = (void*)wv2_stub_ok;
    wv2_ctrl_vtbl[0]  = (void*)wv2_QueryInterface;
    wv2_ctrl_vtbl[1]  = (void*)wv2_AddRef;
    wv2_ctrl_vtbl[2]  = (void*)wv2_Release;
    wv2_ctrl_vtbl[3]  = (void*)wv2_ctrl_get_IsVisible;
    wv2_ctrl_vtbl[4]  = (void*)wv2_ctrl_put_IsVisible;
    wv2_ctrl_vtbl[5]  = (void*)wv2_ctrl_get_Bounds;
    wv2_ctrl_vtbl[6]  = (void*)wv2_ctrl_put_Bounds;
    wv2_ctrl_vtbl[17] = (void*)wv2_ctrl_get_ParentWindow;
    wv2_ctrl_vtbl[18] = (void*)wv2_ctrl_put_ParentWindow;
    wv2_ctrl_vtbl[25] = (void*)wv2_ctrl_get_CoreWebView2;

    for (int i = 0; i < 16; i++) wv2_env_vtbl[i] = (void*)wv2_stub_ok;
    wv2_env_vtbl[0] = (void*)wv2_QueryInterface;
    wv2_env_vtbl[1] = (void*)wv2_AddRef;
    wv2_env_vtbl[2] = (void*)wv2_Release;
    wv2_env_vtbl[3] = (void*)wv2_env_CreateController;
    wv2_env_vtbl[5] = (void*)wv2_env_get_BrowserVersionString;

    for (int i = 0; i < 24; i++) wv2_settings_vtbl[i] = (void*)wv2_stub_ok;
    wv2_settings_vtbl[0] = (void*)wv2_QueryInterface;
    wv2_settings_vtbl[1] = (void*)wv2_AddRef;
    wv2_settings_vtbl[2] = (void*)wv2_Release;

    wv2_env_obj.vtbl = wv2_env_vtbl;
    wv2_env_obj.ref_count = 1;
    wv2_ctrl_obj.vtbl = wv2_ctrl_vtbl;
    wv2_ctrl_obj.ref_count = 1;
    wv2_core_obj.vtbl = wv2_core_vtbl;
    wv2_core_obj.ref_count = 1;
    wv2_settings_obj.vtbl = wv2_settings_vtbl;
    wv2_settings_obj.ref_count = 1;
}

/* ==================== WebView2Loader.dll Export Fonksiyonlari ==================== */

static int32_t MSABI wv2_CreateCoreWebView2EnvironmentWithOptions(
    PCWSTR browserExecutableFolder,
    PCWSTR userDataFolder,
    void* environmentOptions,
    void* environmentCreatedHandler)
{
    GOROS_UNUSED(browserExecutableFolder);
    GOROS_UNUSED(userDataFolder);
    GOROS_UNUSED(environmentOptions);
    wv2_init_once();
    log_info("webview2: CreateCoreWebView2EnvironmentWithOptions (builtin shim)");

    if (environmentCreatedHandler != NULL)
    {
        void** hvtbl = *(void***)environmentCreatedHandler;
        if (hvtbl != NULL && hvtbl[3] != NULL)
        {
            wv2_env_handler_invoke_fn invoke = (wv2_env_handler_invoke_fn)hvtbl[3];
            wv2_env_obj.ref_count++;
            invoke(environmentCreatedHandler, WV2_S_OK, &wv2_env_obj);
        }
    }
    return WV2_S_OK;
}

static int32_t MSABI wv2_CreateCoreWebView2Environment(void* environmentCreatedHandler)
{
    return wv2_CreateCoreWebView2EnvironmentWithOptions(NULL, NULL, NULL, environmentCreatedHandler);
}

static int32_t MSABI wv2_GetAvailableCoreWebView2BrowserVersionString(
    PCWSTR browserExecutableFolder, PWSTR* versionInfo)
{
    GOROS_UNUSED(browserExecutableFolder);
    if (versionInfo == NULL) return WV2_E_POINTER;
    wv2_init_once();
    size_t n = w32_wide_len(wv2_version_w);
    WCHAR* out = (WCHAR*)win32_heap_alloc((n + 1) * sizeof(WCHAR), 1);
    if (out != NULL) w32_wcsncpy(out, wv2_version_w, n + 1);
    *versionInfo = out;
    log_info("webview2: GetAvailableCoreWebView2BrowserVersionString -> 120.0.0.0 (GOROS)");
    return WV2_S_OK;
}

static int32_t MSABI wv2_GetAvailableCoreWebView2BrowserVersionStringWithOptions(
    PCWSTR browserExecutableFolder, void* environmentOptions, PWSTR* versionInfo)
{
    GOROS_UNUSED(environmentOptions);
    return wv2_GetAvailableCoreWebView2BrowserVersionString(browserExecutableFolder, versionInfo);
}

static int32_t MSABI wv2_CompareBrowserVersions(PCWSTR version1, PCWSTR version2, int* result)
{
    GOROS_UNUSED(version1);
    GOROS_UNUSED(version2);
    if (result == NULL) return WV2_E_POINTER;
    *result = 0;
    return WV2_S_OK;
}

const win32_export_t win32_webview2_exports[] = {
    { "CreateCoreWebView2EnvironmentWithOptions",                 (uint64_t)(uintptr_t)wv2_CreateCoreWebView2EnvironmentWithOptions },
    { "CreateCoreWebView2Environment",                            (uint64_t)(uintptr_t)wv2_CreateCoreWebView2Environment },
    { "GetAvailableCoreWebView2BrowserVersionString",             (uint64_t)(uintptr_t)wv2_GetAvailableCoreWebView2BrowserVersionString },
    { "GetAvailableCoreWebView2BrowserVersionStringWithOptions",  (uint64_t)(uintptr_t)wv2_GetAvailableCoreWebView2BrowserVersionStringWithOptions },
    { "CompareBrowserVersions",                                   (uint64_t)(uintptr_t)wv2_CompareBrowserVersions },
    { NULL, 0 }
};
