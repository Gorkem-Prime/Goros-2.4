#include "kernel.h"
#include "net.h"
#include "tls.h"
#include "browser_engine.h"
#include "browser_js.h"

/*
 * GOROS 2.4 - HTML/CSS document renderer for the Goros desktop.
 *
 * This is a compact, freestanding renderer for the kernel GUI API. It is NOT
 * a standards-complete browser engine: JavaScript, CSS Grid/Flexbox, SVG raster
 * rendering, image codecs, audio/video playback, Canvas and the full HTML5
 * parsing algorithm require services that the current Goros GUI does not expose.
 *
 * Implemented here: forgiving tag scanning, common semantic HTML, block/inline
 * text flow, simple CSS cascade (tag/class/id and tag.class), basic box styles,
 * links, ordered/unordered lists, simple tables, form-control appearance,
 * media placeholders, URL/history handling, HTTP/1.1 and the existing TLS API.
 */

#define BROWSER_URL_MAX       256
#define BROWSER_RAW_MAX       524288
#define BROWSER_STATUS_MAX    160
#define BROWSER_TITLE_MAX     96
#define BROWSER_HISTORY_MAX   40

#define HTML_MAX_LINKS        512
#define HTML_MAX_CMDS         8192
#define HTML_TEXT_POOL_MAX    196608
#define HTML_MAX_CSS_RULES    384
#define HTML_MAX_STYLE_DEPTH  48
#define HTML_MAX_TABLE_COLS   12

typedef enum
{
    RCMD_BOX = 1,
    RCMD_TEXT,
    RCMD_LINE,
    RCMD_BULLET
} render_cmd_type_t;

typedef struct
{
    uint8_t  type;
    uint8_t  scale;       /* 1, 2, 3 */
    uint8_t  bold;
    uint8_t  underline;
    uint8_t  strike;
    uint8_t  italic;
    int16_t  link_idx;    /* -1 = baglanti degil */
    int32_t  x;
    int32_t  y;
    int32_t  w;
    int32_t  h;
    uint32_t color;       /* metin / dolgu / cizgi rengi */
    uint32_t bg_color;    /* opsiyonel arka plan (0 = seffaf) */
    uint32_t border_col;  /* opsiyonel kenarlik (0 = yok) */
    uint32_t text_off;    /* text_pool icindeki baslangic */
    uint16_t text_len;
} render_cmd_t;

typedef struct
{
    uint32_t color;
    uint32_t bg_color;
    uint32_t border_col;
    uint8_t  has_color;
    uint8_t  has_bg;
    uint8_t  has_border;
    uint8_t  bold;
    uint8_t  underline;
    uint8_t  strike;
    uint8_t  italic;
    uint8_t  display_none;
    uint8_t  align;       /* 0=left, 1=center, 2=right */
    uint8_t  scale;       /* 1, 2, 3 */
    int16_t  pad;
    int16_t  margin_v;
    int16_t  link_idx;
    char     tag[16];
    uint8_t  is_list_ol;
    int16_t  list_counter;
} html_style_t;

typedef struct
{
    char         selector[48];
    uint32_t     color;
    uint32_t     bg_color;
    uint32_t     border_col;
    uint8_t      has_color;
    uint8_t      has_bg;
    uint8_t      has_border;
    uint8_t      bold;
    uint8_t      underline;
    uint8_t      strike;
    uint8_t      italic;
    uint8_t      display_none;
    uint8_t      align;
    uint8_t      scale;
} css_rule_t;

#define BE_JOB_MAX_IMAGES  6
#define BE_JOB_MAX_SCRIPTS 6
#define BROWSER_COOKIE_MAX 24

typedef struct browser_load_job
{
    volatile uint32_t done;
    volatile uint32_t orphaned;
    char url[BROWSER_URL_MAX];
    char final_url[BROWSER_URL_MAX];
    char error[BROWSER_STATUS_MAX];
    char response[BROWSER_RAW_MAX + 1];
    char css_response[65537];
    char external_css[65537];
    uint32_t raw_bytes;
    uint32_t css_bytes;
    struct
    {
        char     src[BROWSER_URL_MAX];
        uint8_t* data;
        uint32_t len;
    } images[BE_JOB_MAX_IMAGES];
    int img_count;
    struct
    {
        char     src[BROWSER_URL_MAX];
        char*    data;
        uint32_t len;
    } scripts[BE_JOB_MAX_SCRIPTS];
    int script_count;
    int result;
    int http_status;
    int is_https;
} browser_load_job_t;

static volatile int browser_network_busy;

typedef struct
{
    char         url[BROWSER_URL_MAX];
    int          url_focused;
    int          cursor_pos;
    int          select_all;
    char         title[BROWSER_TITLE_MAX];
    char         status[BROWSER_STATUS_MAX];
    char         raw[BROWSER_RAW_MAX + 1];
    browser_load_job_t* load_job;
    int          scroll_y;
    int          content_height;
    int          last_view_w;
    int          http_status;
    int          is_https;
    uint32_t     page_bg;
    int          link_count;
    char         links[HTML_MAX_LINKS][BROWSER_URL_MAX];
    render_cmd_t cmds[HTML_MAX_CMDS];
    int          cmd_count;
    char         text_pool[HTML_TEXT_POOL_MAX];
    uint32_t     text_pool_used;
    css_rule_t   css_rules[HTML_MAX_CSS_RULES];
    int          css_rule_count;
    char         history[BROWSER_HISTORY_MAX][BROWSER_URL_MAX];
    int          history_count;
    int          history_pos;
    uint32_t     raw_bytes;
    /* NetSurf-benzeri sayfa ici arama (Ctrl+F) */
    int          search_active;
    char         search_query[48];
    int          search_match_idx;
    int          search_match_total;
    be_engine_t* engine;
    int          use_engine;
} browser_state_t;

#define BROWSER_HOME_URL "https://example.com/"

/* ==================== NetSurf Mimarisi: Plotter / MIME / URLDB / Cookie / Search ==================== */

typedef struct
{
    void (*rect)(int32_t x, int32_t y, uint32_t w, uint32_t h, uint32_t fill, uint32_t border);
    void (*line)(int32_t x1, int32_t y1, int32_t x2, int32_t y2, uint32_t color);
    void (*text)(int32_t x, int32_t y, const char* s, uint32_t color, uint8_t scale, uint8_t bold);
    void (*bullet)(int32_t x, int32_t y, uint32_t color, int num);
} ns_plotter_t;

static void ns_plot_rect_impl(int32_t x, int32_t y, uint32_t w, uint32_t h, uint32_t fill, uint32_t border)
{
    if (fill != 0U) graphics_fill_rect(x, y, w, h, fill);
    if (border != 0U) graphics_draw_rect(x, y, w, h, border);
}

static void ns_plot_line_impl(int32_t x1, int32_t y1, int32_t x2, int32_t y2, uint32_t color)
{
    graphics_draw_line(x1, y1, x2, y2, color);
}

static void ns_plot_text_impl(int32_t x, int32_t y, const char* s, uint32_t color, uint8_t scale, uint8_t bold)
{
    graphics_draw_string(x, y, s, color, 0, scale ? scale : 1);
    if (bold) graphics_draw_string(x + 1, y, s, color, 0, scale ? scale : 1);
}

static void ns_plot_bullet_impl(int32_t x, int32_t y, uint32_t color, int num)
{
    if (num > 0)
    {
        char nb[12];
        snprintf(nb, sizeof(nb), "%d.", num);
        graphics_draw_string(x - 6, y - 4, nb, color, 0, 1);
    }
    else
    {
        graphics_fill_rect(x, y, 4, 4, color);
    }
}

static const ns_plotter_t ns_plot = {
    ns_plot_rect_impl, ns_plot_line_impl, ns_plot_text_impl, ns_plot_bullet_impl
};

typedef enum
{
    NS_MIME_HTML = 0,
    NS_MIME_TEXT = 1,
    NS_MIME_JSON = 2,
    NS_MIME_BINARY = 3
} ns_mime_type_t;

#define NS_URLDB_MAX  32
#define NS_COOKIE_MAX 24

typedef struct
{
    char     url[BROWSER_URL_MAX];
    char     title[BROWSER_TITLE_MAX];
    int      http_status;
    uint32_t visits;
    uint8_t  bookmarked;
    uint8_t  used;
} ns_urldb_entry_t;

typedef struct
{
    char    domain[64];
    char    name[32];
    char    value[96];
    uint8_t used;
} ns_cookie_t;

static ns_urldb_entry_t ns_urldb[NS_URLDB_MAX];
static ns_cookie_t ns_cookies[NS_COOKIE_MAX];
static int ns_cookie_count;

static int br_contains_ci(const char* hay, const char* needle);
static int br_starts_ci(const char* s, const char* prefix);
static int br_eq_ci(const char* a, const char* b);
static int br_tolower(int c);
static uint32_t br_pool_store(browser_state_t* st, const char* s, size_t len);
static render_cmd_t* br_push_cmd(browser_state_t* st, uint8_t type);

static ns_mime_type_t ns_mimesniff(const char* headers, const char* body, size_t body_len)
{
    const char* p = headers;
    while (p != NULL && p < body && *p != '\0')
    {
        if (br_starts_ci(p, "content-type:"))
        {
            const char* v = p + 13;
            while (v < body && (*v == ' ' || *v == '\t')) v++;
            if (br_starts_ci(v, "text/html") || br_starts_ci(v, "application/xhtml+xml"))
                return NS_MIME_HTML;
            if (br_starts_ci(v, "application/json") || br_starts_ci(v, "text/json"))
                return NS_MIME_JSON;
            if (br_starts_ci(v, "text/plain") || br_starts_ci(v, "text/csv"))
                return NS_MIME_TEXT;
            if (br_starts_ci(v, "image/") || br_starts_ci(v, "audio/") ||
                br_starts_ci(v, "video/") || br_starts_ci(v, "application/octet-stream") ||
                br_starts_ci(v, "application/pdf") || br_starts_ci(v, "application/zip"))
                return NS_MIME_BINARY;
            break;
        }
        while (p < body && *p != '\n' && *p != '\0') p++;
        if (*p == '\n') p++;
    }
    if (body != NULL && body_len >= 4)
    {
        const uint8_t* b = (const uint8_t*)body;
        if (b[0] == '%' && b[1] == 'P' && b[2] == 'D' && b[3] == 'F') return NS_MIME_BINARY;
        if (b[0] == 0x89 && b[1] == 'P' && b[2] == 'N' && b[3] == 'G') return NS_MIME_BINARY;
        if (b[0] == 'G' && b[1] == 'I' && b[2] == 'F' && b[3] == '8') return NS_MIME_BINARY;
        if (b[0] == 0xFF && b[1] == 0xD8 && b[2] == 0xFF) return NS_MIME_BINARY;
        if (b[0] == 'P' && b[1] == 'K' && b[2] == 0x03 && b[3] == 0x04) return NS_MIME_BINARY;
        if (b[0] == 'B' && b[1] == 'M') return NS_MIME_BINARY;
    }
    if (body != NULL)
    {
        size_t i = 0;
        while (i < body_len && (body[i] == ' ' || body[i] == '\t' || body[i] == '\r' || body[i] == '\n')) i++;
        if (i < body_len)
        {
            if (br_starts_ci(body + i, "<!doctype") || br_starts_ci(body + i, "<html") ||
                br_starts_ci(body + i, "<head") || br_starts_ci(body + i, "<body"))
                return NS_MIME_HTML;
            if (body[i] == '{' || body[i] == '[')
                return NS_MIME_JSON;
        }
    }
    return NS_MIME_HTML;
}

static void ns_urldb_record(const char* url, const char* title, int http_status)
{
    if (url == NULL || url[0] == '\0') return;
    int slot = -1;
    for (int i = 0; i < NS_URLDB_MAX; i++)
    {
        if (ns_urldb[i].used && strcmp(ns_urldb[i].url, url) == 0)
        {
            slot = i;
            break;
        }
        if (!ns_urldb[i].used && slot < 0) slot = i;
    }
    if (slot < 0) slot = 0;
    ns_urldb_entry_t* e = &ns_urldb[slot];
    if (!e->used || strcmp(e->url, url) != 0)
    {
        uint8_t bm = (strcmp(e->url, url) == 0) ? e->bookmarked : 0;
        memset(e, 0, sizeof(*e));
        strncpy(e->url, url, sizeof(e->url) - 1U);
        e->used = 1;
        e->bookmarked = bm;
    }
    if (title != NULL && title[0] != '\0')
    {
        strncpy(e->title, title, sizeof(e->title) - 1U);
        e->title[sizeof(e->title) - 1U] = '\0';
    }
    e->http_status = http_status;
    e->visits++;
}

static int ns_urldb_is_bookmarked(const char* url)
{
    if (url == NULL || url[0] == '\0') return 0;
    for (int i = 0; i < NS_URLDB_MAX; i++)
        if (ns_urldb[i].used && strcmp(ns_urldb[i].url, url) == 0)
            return ns_urldb[i].bookmarked;
    return 0;
}

static int ns_urldb_toggle_bookmark(const char* url, const char* title)
{
    if (url == NULL || url[0] == '\0') return 0;
    ns_urldb_record(url, title, 0);
    for (int i = 0; i < NS_URLDB_MAX; i++)
    {
        if (ns_urldb[i].used && strcmp(ns_urldb[i].url, url) == 0)
        {
            ns_urldb[i].bookmarked = (uint8_t)!ns_urldb[i].bookmarked;
            return ns_urldb[i].bookmarked;
        }
    }
    return 0;
}

static void ns_cookie_parse_headers(const char* host, const char* headers, const char* body)
{
    if (host == NULL || headers == NULL || body == NULL) return;
    const char* p = headers;
    while (p < body && *p != '\0')
    {
        if (br_starts_ci(p, "set-cookie:"))
        {
            const char* v = p + 11;
            while (v < body && (*v == ' ' || *v == '\t')) v++;
            char name[32], value[96];
            size_t ni = 0, vi = 0;
            while (v < body && *v != '=' && *v != ';' && *v != '\r' && *v != '\n' && ni + 1 < sizeof(name))
                name[ni++] = *v++;
            name[ni] = '\0';
            if (v < body && *v == '=')
            {
                v++;
                while (v < body && *v != ';' && *v != '\r' && *v != '\n' && vi + 1 < sizeof(value))
                    value[vi++] = *v++;
            }
            value[vi] = '\0';
            if (ni > 0)
            {
                int slot = -1;
                for (int i = 0; i < NS_COOKIE_MAX; i++)
                {
                    if (ns_cookies[i].used && br_eq_ci(ns_cookies[i].domain, host) &&
                        strcmp(ns_cookies[i].name, name) == 0) { slot = i; break; }
                    if (!ns_cookies[i].used && slot < 0) slot = i;
                }
                if (slot < 0) slot = 0;
                if (!ns_cookies[slot].used) ns_cookie_count++;
                memset(&ns_cookies[slot], 0, sizeof(ns_cookies[slot]));
                strncpy(ns_cookies[slot].domain, host, sizeof(ns_cookies[slot].domain) - 1U);
                strncpy(ns_cookies[slot].name, name, sizeof(ns_cookies[slot].name) - 1U);
                strncpy(ns_cookies[slot].value, value, sizeof(ns_cookies[slot].value) - 1U);
                ns_cookies[slot].used = 1;
            }
        }
        while (p < body && *p != '\n' && *p != '\0') p++;
        if (*p == '\n') p++;
    }
}

static void ns_textsearch_recount(browser_state_t* st)
{
    st->search_match_total = 0;
    if (st->search_query[0] == '\0') return;
    for (int i = 0; i < st->cmd_count; i++)
    {
        if (st->cmds[i].type == RCMD_TEXT &&
            br_contains_ci(st->text_pool + st->cmds[i].text_off, st->search_query))
            st->search_match_total++;
    }
}

static void ns_textsearch_next(browser_state_t* st)
{
    if (st->search_query[0] == '\0' || st->search_match_total <= 0) return;
    int target = st->search_match_idx % st->search_match_total;
    int seen = 0;
    for (int i = 0; i < st->cmd_count; i++)
    {
        if (st->cmds[i].type == RCMD_TEXT &&
            br_contains_ci(st->text_pool + st->cmds[i].text_off, st->search_query))
        {
            if (seen == target)
            {
                st->scroll_y = (st->cmds[i].y > 40) ? (st->cmds[i].y - 40) : 0;
                break;
            }
            seen++;
        }
    }
    st->search_match_idx = (target + 1) % st->search_match_total;
}

static void ns_render_plain_text(browser_state_t* st, const char* body, size_t len,
                                 const char* label, int32_t view_w)
{
    st->cmd_count = 0;
    st->link_count = 0;
    st->text_pool_used = 0;
    st->page_bg = 0xFF202124U;
    strncpy(st->title, label, sizeof(st->title) - 1U);

    int max_chars = (view_w > 40) ? ((view_w - 28) / 6) : 60;
    if (max_chars > 140) max_chars = 140;
    int32_t y = 12;
    size_t pos = 0;
    char line[160];
    while (pos < len && st->cmd_count < HTML_MAX_CMDS - 2)
    {
        int li = 0;
        while (pos < len && li < max_chars && body[pos] != '\n')
        {
            char ch = body[pos++];
            if (ch == '\r') continue;
            if (ch == '\t') ch = ' ';
            if ((uint8_t)ch < 32 || (uint8_t)ch > 126) ch = '?';
            line[li++] = ch;
        }
        if (pos < len && body[pos] == '\n') pos++;
        line[li] = '\0';
        if (li > 0)
        {
            uint32_t off = br_pool_store(st, line, (size_t)li);
            render_cmd_t* tx = br_push_cmd(st, RCMD_TEXT);
            if (tx != NULL)
            {
                tx->x = 12; tx->y = y; tx->w = li * 6; tx->h = 14;
                tx->scale = 1; tx->link_idx = -1; tx->color = 0xFF0F172AU;
                tx->text_off = off; tx->text_len = (uint16_t)li;
            }
        }
        y += 14;
    }
    st->content_height = y + 24;
    if (st->content_height < 100) st->content_height = 100;
}

static int br_tolower(int c)
{
    return (c >= 'A' && c <= 'Z') ? (c + 32) : c;
}

static int br_starts_ci(const char* s, const char* prefix)
{
    while (*prefix != '\0')
    {
        if (br_tolower((uint8_t)*s++) != br_tolower((uint8_t)*prefix++))
            return 0;
    }
    return 1;
}

static int br_eq_ci(const char* a, const char* b)
{
    while (*a != '\0' && *b != '\0')
    {
        if (br_tolower((uint8_t)*a++) != br_tolower((uint8_t)*b++))
            return 0;
    }
    return *a == *b;
}

static int br_contains_ci(const char* hay, const char* needle)
{
    if (hay == NULL || needle == NULL || needle[0] == '\0') return 0;
    for (const char* p = hay; *p != '\0'; p++)
    {
        const char* a = p;
        const char* b = needle;
        while (*a != '\0' && *b != '\0' && br_tolower((uint8_t)*a) == br_tolower((uint8_t)*b))
        { a++; b++; }
        if (*b == '\0') return 1;
    }
    return 0;
}

static int br_is_google_logo_attrs(const char* url, const char* attrs)
{
    if (br_contains_ci(attrs, "googlelogo")) return 1;
    if (br_contains_ci(url, "google."))
    {
        if (br_contains_ci(attrs, "alt=\"google") || br_contains_ci(attrs, "alt='google") ||
            br_contains_ci(attrs, "aria-label=\"google") || br_contains_ci(attrs, "aria-label='google") ||
            br_contains_ci(attrs, "branding") || br_contains_ci(attrs, "lnxdpd") ||
            br_contains_ci(attrs, "hp_logo") || br_contains_ci(attrs, "hplogo") ||
            br_contains_ci(attrs, "logo"))
            return 1;
    }
    return 0;
}

static const char* br_skip_ws(const char* p)
{
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return p;
}

static int br_parse_url(const char* url, int* out_https, char* host, size_t host_size,
                        uint16_t* out_port, char* path, size_t path_size)
{
    if (url == NULL || url[0] == '\0' || !out_https || !host || !path || !out_port)
        return 0;

    const char* p = br_skip_ws(url);
    int use_https = 1;
    if (br_starts_ci(p, "https:"))
    {
        use_https = 1;
        p += 6;
        while (*p == '/') p++;
    }
    else if (br_starts_ci(p, "http:"))
    {
        use_https = 0;
        p += 5;
        while (*p == '/') p++;
    }
    if (*p == '\0') return 0;

    size_t hi = 0;
    while (*p != '\0' && *p != '/' && *p != ':' && *p != '?' && *p != '#' && hi + 1 < host_size)
        host[hi++] = *p++;
    host[hi] = '\0';
    if (hi == 0) return 0;

    uint16_t port = use_https ? 443U : 80U;
    if (*p == ':')
    {
        p++;
        uint32_t pv = 0;
        while (*p >= '0' && *p <= '9') { pv = pv * 10U + (uint32_t)(*p - '0'); p++; }
        if (pv > 0 && pv <= 65535U) port = (uint16_t)pv;
    }
    *out_https = use_https;
    *out_port = port;

    if (*p == '\0' || *p == '#')
    {
        strncpy(path, "/", path_size - 1);
        path[path_size - 1] = '\0';
    }
    else
    {
        size_t pi = 0;
        if (*p != '/' && pi + 1 < path_size) path[pi++] = '/';
        while (*p != '\0' && *p != '#' && pi + 1 < path_size) path[pi++] = *p++;
        path[pi] = '\0';
    }
    return 1;
}

static void br_normalize_path(const char* input, char* out, size_t out_size)
{
    size_t marks[48];
    size_t depth = 0;
    size_t used = 0;
    int trailing_slash = 0;
    if (out_size == 0) return;
    if (out_size < 2) { out[0] = '\0'; return; }
    out[0] = '/'; out[1] = '\0'; used = 1;
    if (input == NULL || input[0] == '\0') return;
    size_t in_len = strlen(input);
    trailing_slash = (in_len > 0 && input[in_len - 1] == '/');

    const char* p = input;
    while (*p == '/') p++;
    while (*p)
    {
        const char* a = p;
        while (*p && *p != '/') p++;
        size_t n = (size_t)(p - a);
        while (*p == '/') p++;
        if (n == 0) continue;
        if (n == 1 && a[0] == '.') { trailing_slash = 1; continue; }
        if (n == 2 && a[0] == '.' && a[1] == '.')
        {
            if (depth > 0)
            {
                used = marks[--depth];
                out[used] = '\0';
            }
            trailing_slash = 1;
            continue;
        }
        if (depth >= 48) continue;
        size_t previous = used;
        if (used > 1 && used + 1 < out_size) out[used++] = '/';
        marks[depth++] = previous;
        for (size_t i = 0; i < n && used + 1 < out_size; i++) out[used++] = a[i];
        out[used] = '\0';
        trailing_slash = (*p == '\0' && in_len > 0 && input[in_len - 1] == '/');
    }
    if (trailing_slash && used > 1 && used + 1 < out_size) out[used++] = '/';
    out[used] = '\0';
}

static void br_resolve_url(const char* base, const char* ref, char* out, size_t out_size)
{
    if (out == NULL || out_size == 0) return;
    out[0] = '\0';
    if (ref == NULL) return;
    ref = br_skip_ws(ref);
    if (ref[0] == '\0')
    {
        strncpy(out, base ? base : "", out_size - 1);
        out[out_size - 1] = '\0';
        return;
    }
    if (br_starts_ci(ref, "http://") || br_starts_ci(ref, "https://"))
    {
        strncpy(out, ref, out_size - 1);
        out[out_size - 1] = '\0';
        return;
    }
    if (ref[0] == '/' && ref[1] == '/')
    {
        int use_https = br_starts_ci(base, "https:");
        snprintf(out, out_size, "%s:%s", use_https ? "https" : "http", ref);
        return;
    }

    int use_https = 1;
    char host[128], base_path[160];
    uint16_t port = 443U;
    if (!br_parse_url(base, &use_https, host, sizeof(host), &port, base_path, sizeof(base_path)))
    {
        strncpy(out, ref, out_size - 1);
        out[out_size - 1] = '\0';
        return;
    }

    char port_str[12] = "";
    if ((use_https && port != 443U) || (!use_https && port != 80U))
        snprintf(port_str, sizeof(port_str), ":%u", (unsigned)port);

    char path_part[256], suffix[96];
    size_t ri = 0, si = 0;
    while (ref[ri] && ref[ri] != '?' && ref[ri] != '#' && ri + 1 < sizeof(path_part))
    { path_part[ri] = ref[ri]; ri++; }
    path_part[ri] = '\0';
    if (ref[ri] == '?' || ref[ri] == '#')
    {
        while (ref[ri] && si + 1 < sizeof(suffix)) suffix[si++] = ref[ri++];
    }
    suffix[si] = '\0';

    char assembled[320];
    if (path_part[0] == '\0')
    {
        /* Query-only / fragment-only reference keeps the current path. */
        strncpy(assembled, base_path, sizeof(assembled) - 1);
        assembled[sizeof(assembled) - 1] = '\0';
        if (ref[0] == '?')
        {
            char* q = strchr(assembled, '?'); if (q) *q = '\0';
        }
        else if (ref[0] == '#')
        {
            /* base_path is fragment-free already; retain any current query. */
        }
    }
    else if (path_part[0] == '/')
    {
        strncpy(assembled, path_part, sizeof(assembled) - 1);
        assembled[sizeof(assembled) - 1] = '\0';
    }
    else
    {
        char* q = strchr(base_path, '?'); if (q) *q = '\0';
        char* slash = strrchr(base_path, '/');
        if (slash) *(slash + 1) = '\0';
        else strcpy(base_path, "/");
        snprintf(assembled, sizeof(assembled), "%s%s", base_path, path_part);
    }

    char normalized[256];
    br_normalize_path(assembled, normalized, sizeof(normalized));
    if (path_part[0] == '\0')
    {
        /* A fragment-only reference should not discard the query string. */
        if (ref[0] == '#')
            snprintf(out, out_size, "%s://%s%s%s%s", use_https ? "https" : "http", host, port_str, assembled, suffix);
        else
            snprintf(out, out_size, "%s://%s%s%s%s", use_https ? "https" : "http", host, port_str, normalized, suffix);
    }
    else
        snprintf(out, out_size, "%s://%s%s%s%s", use_https ? "https" : "http", host, port_str, normalized, suffix);
}

static char br_utf8_tr_to_ascii(uint8_t b1, uint8_t b2)
{
    if (b1 == 0xC3)
    {
        switch (b2)
        {
            case 0xA7: return 'c';
            case 0x87: return 'C';
            case 0xB6: return 'o';
            case 0x96: return 'O';
            case 0xBC: return 'u';
            case 0x9C: return 'U';
            case 0xA9: return 'e';
            case 0xA1: return 'a';
            case 0xA2: return 'a';
            case 0xAE: return 'i';
            case 0xBB: return 'u';
            default:   return 0;
        }
    }
    if (b1 == 0xC4)
    {
        switch (b2)
        {
            case 0x9F: return 'g';
            case 0x9E: return 'G';
            case 0xB1: return 'i';
            case 0xB0: return 'I';
            default:   return 0;
        }
    }
    if (b1 == 0xC5)
    {
        switch (b2)
        {
            case 0x9F: return 's';
            case 0x9E: return 'S';
            default:   return 0;
        }
    }
    return 0;
}

static char br_decode_entity(const char** pp)
{
    const char* p = *pp; /* p points right after '&' */
    if (*p == '#')
    {
        p++;
        uint32_t val = 0;
        if (*p == 'x' || *p == 'X')
        {
            p++;
            while ((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f') || (*p >= 'A' && *p <= 'F'))
            {
                uint32_t d = (*p <= '9') ? (uint32_t)(*p - '0') : (uint32_t)(br_tolower(*p) - 'a' + 10);
                val = (val << 4) | d;
                p++;
            }
        }
        else
        {
            while (*p >= '0' && *p <= '9') { val = val * 10U + (uint32_t)(*p - '0'); p++; }
        }
        if (*p == ';') p++;
        *pp = p;
        if (val >= 32U && val <= 126U) return (char)val;
        if (val == 160U) return ' ';
        if (val == 169U) return 'c';
        if (val == 171U) return '<';
        if (val == 187U) return '>';
        if (val == 183U || val == 8226U) return '*';
        if (val == 8211U || val == 8212U) return '-';
        if (val == 8216U || val == 8217U) return '\'';
        if (val == 8220U || val == 8221U) return '"';
        if (val == 231U) return 'c';
        if (val == 199U) return 'C';
        if (val == 246U) return 'o';
        if (val == 214U) return 'O';
        if (val == 252U) return 'u';
        if (val == 220U) return 'U';
        if (val == 287U) return 'g';
        if (val == 286U) return 'G';
        if (val == 305U) return 'i';
        if (val == 304U) return 'I';
        if (val == 351U) return 's';
        if (val == 350U) return 'S';
        return ' ';
    }
    if (br_starts_ci(p, "amp;"))    { *pp = p + 4; return '&'; }
    if (br_starts_ci(p, "lt;"))     { *pp = p + 3; return '<'; }
    if (br_starts_ci(p, "gt;"))     { *pp = p + 3; return '>'; }
    if (br_starts_ci(p, "quot;"))   { *pp = p + 5; return '"'; }
    if (br_starts_ci(p, "apos;"))   { *pp = p + 5; return '\''; }
    if (br_starts_ci(p, "nbsp;"))   { *pp = p + 5; return ' '; }
    if (br_starts_ci(p, "copy;"))   { *pp = p + 5; return 'c'; }
    if (br_starts_ci(p, "reg;"))    { *pp = p + 4; return 'R'; }
    if (br_starts_ci(p, "trade;"))  { *pp = p + 6; return 'T'; }
    if (br_starts_ci(p, "middot;")) { *pp = p + 7; return '-'; }
    if (br_starts_ci(p, "bull;"))   { *pp = p + 5; return '*'; }
    if (br_starts_ci(p, "mdash;"))  { *pp = p + 6; return '-'; }
    if (br_starts_ci(p, "ndash;"))  { *pp = p + 6; return '-'; }
    if (br_starts_ci(p, "hellip;")) { *pp = p + 7; return '.'; }
    if (br_starts_ci(p, "laquo;"))  { *pp = p + 6; return '<'; }
    if (br_starts_ci(p, "raquo;"))  { *pp = p + 6; return '>'; }
    if (br_starts_ci(p, "rarr;"))   { *pp = p + 5; return '>'; }
    if (br_starts_ci(p, "larr;"))   { *pp = p + 5; return '<'; }
    return '&';
}

/* ==================== CSS Parser ==================== */

static int br_hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int br_parse_color(const char* val, uint32_t* out_color)
{
    val = br_skip_ws(val);
    if (val[0] == '\0') return 0;
    if (br_starts_ci(val, "transparent") || br_starts_ci(val, "none") || br_starts_ci(val, "inherit"))
        return 0;

    if (val[0] == '#')
    {
        const char* h = val + 1;
        int n = 0;
        while (br_hex_val(h[n]) >= 0 && n < 8) n++;
        if (n == 3)
        {
            uint32_t r = (uint32_t)br_hex_val(h[0]) * 17U;
            uint32_t g = (uint32_t)br_hex_val(h[1]) * 17U;
            uint32_t b = (uint32_t)br_hex_val(h[2]) * 17U;
            *out_color = 0xFF000000U | (r << 16) | (g << 8) | b;
            return 1;
        }
        if (n >= 6)
        {
            uint32_t r = (uint32_t)((br_hex_val(h[0]) << 4) | br_hex_val(h[1]));
            uint32_t g = (uint32_t)((br_hex_val(h[2]) << 4) | br_hex_val(h[3]));
            uint32_t b = (uint32_t)((br_hex_val(h[4]) << 4) | br_hex_val(h[5]));
            *out_color = 0xFF000000U | (r << 16) | (g << 8) | b;
            return 1;
        }
        return 0;
    }

    if (br_starts_ci(val, "rgb(") || br_starts_ci(val, "rgba("))
    {
        const char* p = val + (br_starts_ci(val, "rgba(") ? 5 : 4);
        uint32_t rgb[3] = { 0, 0, 0 };
        for (int i = 0; i < 3; i++)
        {
            p = br_skip_ws(p);
            uint32_t v = 0;
            while (*p >= '0' && *p <= '9') { v = v * 10U + (uint32_t)(*p - '0'); p++; }
            if (*p == '%') { v = (v > 100U ? 100U : v) * 255U / 100U; }
            if (v > 255U) v = 255U;
            rgb[i] = v;
            while (*p != '\0' && *p != ',' && *p != ')') p++;
            if (*p == ',') p++;
        }
        *out_color = 0xFF000000U | (rgb[0] << 16) | (rgb[1] << 8) | rgb[2];
        return 1;
    }

    static const struct { const char* name; uint32_t argb; } named[] = {
        { "black", 0xFF000000U }, { "white", 0xFFFFFFFFU }, { "red", 0xFFD93025U },
        { "green", 0xFF1E8E3EU }, { "blue", 0xFF1A73E8U },  { "navy", 0xFF001F3FU },
        { "teal", 0xFF008080U },  { "gray", 0xFF6B7280U },  { "grey", 0xFF6B7280U },
        { "silver", 0xFFC0C0C0U },{ "orange", 0xFFEA580CU },{ "yellow", 0xFFFEF08AU },
        { "purple", 0xFF7E22CEU },{ "cyan", 0xFF0891B2U },  { "aqua", 0xFF06B6D4U },
        { "maroon", 0xFF800000U },{ "olive", 0xFF808000U }, { "lime", 0xFF22C55EU },
        { "gold", 0xFFEAB308U },  { "pink", 0xFFEC4899U },  { "brown", 0xFF92400EU },
        { "indigo", 0xFF4338CAU },{ "slate", 0xFF475569U }, { "darkgray", 0xFF374151U },
        { "lightgray", 0xFFE5E7EBU }, { "lightgrey", 0xFFE5E7EBU },
        { "lightblue", 0xFFDBEAFEU }, { "darkblue", 0xFF1E3A8AU }
    };
    for (size_t i = 0; i < GOROS_ARRAY_SIZE(named); i++)
    {
        if (br_starts_ci(val, named[i].name))
        {
            *out_color = named[i].argb;
            return 1;
        }
    }
    return 0;
}

static void br_apply_css_decl(const char* prop, const char* val, html_style_t* st)
{
    prop = br_skip_ws(prop);
    val = br_skip_ws(val);
    if (br_eq_ci(prop, "color"))
    {
        uint32_t c = 0;
        if (br_parse_color(val, &c)) { st->color = c; st->has_color = 1; }
    }
    else if (br_eq_ci(prop, "background") || br_eq_ci(prop, "background-color"))
    {
        uint32_t c = 0;
        if (br_parse_color(val, &c)) { st->bg_color = c; st->has_bg = 1; }
    }
    else if (br_eq_ci(prop, "border-color"))
    {
        uint32_t c = 0;
        if (br_parse_color(val, &c)) { st->border_col = c; st->has_border = 1; }
    }
    else if (br_eq_ci(prop, "border"))
    {
        if (br_starts_ci(val, "none") || br_starts_ci(val, "0"))
        {
            st->has_border = 0;
        }
        else
        {
            /* Try to find color token inside shorthand like "1px solid #ccc" */
            const char* p = val;
            while (*p != '\0')
            {
                if (*p == '#' || br_starts_ci(p, "rgb(") || br_starts_ci(p, "rgba("))
                {
                    uint32_t c = 0;
                    if (br_parse_color(p, &c)) { st->border_col = c; st->has_border = 1; break; }
                }
                p++;
            }
            if (!st->has_border) { st->border_col = 0xFFCBD5E1U; st->has_border = 1; }
        }
    }
    else if (br_eq_ci(prop, "font-weight"))
    {
        if (br_starts_ci(val, "bold") || br_starts_ci(val, "6") ||
            br_starts_ci(val, "7") || br_starts_ci(val, "8") || br_starts_ci(val, "9"))
            st->bold = 1;
        else if (br_starts_ci(val, "normal") || br_starts_ci(val, "4"))
            st->bold = 0;
    }
    else if (br_eq_ci(prop, "font-size"))
    {
        uint32_t px = 0;
        const char* p = val;
        while (*p >= '0' && *p <= '9') { px = px * 10U + (uint32_t)(*p - '0'); p++; }
        if (px >= 28U) st->scale = 3;
        else if (px >= 20U) st->scale = 2;
        else if (px > 0U) st->scale = 1;
    }
    else if (br_eq_ci(prop, "text-align"))
    {
        if (br_starts_ci(val, "center")) st->align = 1;
        else if (br_starts_ci(val, "right")) st->align = 2;
        else st->align = 0;
    }
    else if (br_eq_ci(prop, "display"))
    {
        if (br_starts_ci(val, "none")) st->display_none = 1;
    }
    else if (br_eq_ci(prop, "font-style"))
    {
        st->italic = (uint8_t)!br_starts_ci(val, "normal");
    }
    else if (br_eq_ci(prop, "text-decoration"))
    {
        if (br_starts_ci(val, "none")) { st->underline = 0; st->strike = 0; }
        else
        {
            if (br_contains_ci(val, "underline")) st->underline = 1;
            if (br_contains_ci(val, "line-through")) st->strike = 1;
        }
    }
    else if (br_eq_ci(prop, "padding") || br_eq_ci(prop, "padding-top") ||
             br_eq_ci(prop, "padding-bottom"))
    {
        int px = 0;
        const char* p = val;
        while (*p >= '0' && *p <= '9') { px = px * 10 + (*p - '0'); p++; }
        if (px > 32) px = 32;
        st->pad = (int16_t)px;
    }
    else if (br_eq_ci(prop, "margin") || br_eq_ci(prop, "margin-top") ||
             br_eq_ci(prop, "margin-bottom"))
    {
        int px = 0;
        const char* p = val;
        while (*p >= '0' && *p <= '9') { px = px * 10 + (*p - '0'); p++; }
        if (px > 32) px = 32;
        st->margin_v = (int16_t)px;
    }
}

static void br_apply_inline_style(const char* style_str, html_style_t* st)
{
    if (style_str == NULL || style_str[0] == '\0') return;
    const char* p = style_str;
    while (*p != '\0')
    {
        p = br_skip_ws(p);
        char prop[32];
        size_t pi = 0;
        while (*p != '\0' && *p != ':' && *p != ';' && pi + 1 < sizeof(prop))
            prop[pi++] = *p++;
        while (pi > 0 && (prop[pi - 1] == ' ' || prop[pi - 1] == '\t')) pi--;
        prop[pi] = '\0';
        if (*p != ':') { while (*p != '\0' && *p != ';') p++; if (*p == ';') p++; continue; }
        p++;
        char val[64];
        size_t vi = 0;
        while (*p != '\0' && *p != ';' && vi + 1 < sizeof(val))
            val[vi++] = *p++;
        while (vi > 0 && (val[vi - 1] == ' ' || val[vi - 1] == '\t')) vi--;
        val[vi] = '\0';
        if (*p == ';') p++;
        if (prop[0] != '\0' && val[0] != '\0')
            br_apply_css_decl(prop, val, st);
    }
}

static void br_parse_stylesheet(browser_state_t* st, const char* css, size_t len)
{
    size_t i = 0;
    while (i < len && st->css_rule_count < HTML_MAX_CSS_RULES)
    {
        while (i < len && (css[i] == ' ' || css[i] == '\t' || css[i] == '\r' || css[i] == '\n')) i++;
        if (i + 1 < len && css[i] == '/' && css[i + 1] == '*')
        {
            i += 2;
            while (i + 1 < len && !(css[i] == '*' && css[i + 1] == '/')) i++;
            if (i + 1 < len) i += 2;
            continue;
        }
        if (i >= len) break;

        /* Unsupported at-rules are skipped with balanced braces. */
        if (css[i] == '@')
        {
            while (i < len && css[i] != '{' && css[i] != ';') i++;
            if (i < len && css[i] == '{')
            {
                int depth = 1; i++;
                while (i < len && depth > 0)
                {
                    if (css[i] == '{') depth++;
                    else if (css[i] == '}') depth--;
                    i++;
                }
            }
            else if (i < len) i++;
            continue;
        }

        char selectors[160];
        size_t si = 0;
        while (i < len && css[i] != '{' && css[i] != '}' && si + 1 < sizeof(selectors))
            selectors[si++] = css[i++];
        selectors[si] = '\0';
        while (si > 0 && (selectors[si - 1] == ' ' || selectors[si - 1] == '\t' ||
                           selectors[si - 1] == '\r' || selectors[si - 1] == '\n'))
            selectors[--si] = '\0';
        while (i < len && css[i] != '{' && css[i] != '}') i++;
        if (i >= len || css[i] != '{') { if (i < len) i++; continue; }
        i++;

        char body[512];
        size_t bi = 0;
        int brace_depth = 1;
        char quote = 0;
        while (i < len && brace_depth > 0)
        {
            char c = css[i++];
            if (quote)
            {
                if (c == quote && (i < 2 || css[i - 2] != '\\')) quote = 0;
            }
            else if (c == '\'' || c == '"') quote = c;
            else if (c == '{') brace_depth++;
            else if (c == '}') { brace_depth--; if (brace_depth == 0) break; }
            if (bi + 1 < sizeof(body)) body[bi++] = c;
        }
        body[bi] = '\0';
        if (selectors[0] == '\0' || body[0] == '\0') continue;

        html_style_t tmp;
        memset(&tmp, 0, sizeof(tmp));
        br_apply_inline_style(body, &tmp);

        /* CSS selector lists: add one rule for each simple selector. */
        char* cur = selectors;
        while (*cur != '\0' && st->css_rule_count < HTML_MAX_CSS_RULES)
        {
            char* comma = strchr(cur, ',');
            if (comma) *comma = '\0';
            while (*cur == ' ' || *cur == '\t' || *cur == '\r' || *cur == '\n') cur++;
            char* tail = cur + strlen(cur);
            while (tail > cur && (tail[-1] == ' ' || tail[-1] == '\t' || tail[-1] == '\r' || tail[-1] == '\n'))
                *--tail = '\0';
            if (*cur)
            {
                css_rule_t* r = &st->css_rules[st->css_rule_count++];
                memset(r, 0, sizeof(*r));
                strncpy(r->selector, cur, sizeof(r->selector) - 1);
                r->color = tmp.color; r->has_color = tmp.has_color;
                r->bg_color = tmp.bg_color; r->has_bg = tmp.has_bg;
                r->border_col = tmp.border_col; r->has_border = tmp.has_border;
                r->bold = tmp.bold; r->underline = tmp.underline;
                r->strike = tmp.strike; r->italic = tmp.italic;
                r->display_none = tmp.display_none;
                r->align = tmp.align; r->scale = tmp.scale;
            }
            if (!comma) break;
            cur = comma + 1;
        }
    }
}

static int br_class_has_token(const char* classes, const char* token)
{
    if (classes == NULL || token == NULL || token[0] == '\0') return 0;
    size_t n = strlen(token);
    const char* p = classes;
    while (*p)
    {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        const char* a = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
        if ((size_t)(p - a) == n && memcmp(a, token, n) == 0) return 1;
    }
    return 0;
}

static int br_css_selector_matches(const char* selector, const char* tag,
                                   const char* cls_attr, const char* id_attr)
{
    char sel[48];
    size_t n = strlen(selector);
    if (n == 0 || n >= sizeof(sel)) return 0;
    memcpy(sel, selector, n + 1);

    /* Descendant/combinator selectors are deliberately not claimed. */
    if (strchr(sel, ' ') || strchr(sel, '>') || strchr(sel, '+') || strchr(sel, '~')) return 0;

    char* class_part = strchr(sel, '.');
    char* id_part = strchr(sel, '#');
    if (class_part && id_part) return 0;
    if (class_part)
    {
        *class_part++ = '\0';
        if (!br_class_has_token(cls_attr, class_part)) return 0;
    }
    else if (id_part)
    {
        *id_part++ = '\0';
        if (id_attr == NULL || !br_eq_ci(id_attr, id_part)) return 0;
    }

    if (sel[0] != '\0' && !br_eq_ci(sel, tag)) return 0;
    return (sel[0] != '\0' || class_part != NULL || id_part != NULL);
}

static void br_apply_css_rules(const browser_state_t* st, const char* tag,
                               const char* cls_attr, const char* id_attr, html_style_t* cur)
{
    for (int i = 0; i < st->css_rule_count; i++)
    {
        const css_rule_t* r = &st->css_rules[i];
        if (!br_css_selector_matches(r->selector, tag, cls_attr, id_attr)) continue;
        if (r->has_color) { cur->color = r->color; cur->has_color = 1; }
        if (r->has_bg) { cur->bg_color = r->bg_color; cur->has_bg = 1; }
        if (r->has_border) { cur->border_col = r->border_col; cur->has_border = 1; }
        if (r->bold) cur->bold = 1;
        if (r->underline) cur->underline = 1;
        if (r->strike) cur->strike = 1;
        if (r->italic) cur->italic = 1;
        if (r->display_none) cur->display_none = 1;
        if (r->align) cur->align = r->align;
        if (r->scale) cur->scale = r->scale;
    }
}

/* ==================== HTML5 Layout & Display List ==================== */

static int br_get_attr(const char* attrs, const char* name, char* out, size_t out_size)
{
    if (out == NULL || out_size == 0) return 0;
    out[0] = '\0';
    if (attrs == NULL) return 0;
    const char* p = attrs;
    size_t nlen = strlen(name);
    while (*p != '\0')
    {
        p = br_skip_ws(p);
        if (*p == '\0') break;
        const char* kstart = p;
        while (*p != '\0' && *p != '=' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' && *p != '/') p++;
        size_t klen = (size_t)(p - kstart);
        p = br_skip_ws(p);
        if (*p != '=')
        {
            /* Boolean attributes have no value. Consume a trailing self-close slash. */
            if (*p == '/') p++;
            continue;
        }
        p++;
        p = br_skip_ws(p);

        char quote = 0;
        if (*p == '"' || *p == '\'') { quote = *p++; }
        const char* vstart = p;
        while (*p != '\0')
        {
            if (quote) { if (*p == quote) break; }
            else { if (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == '>') break; }
            p++;
        }
        size_t vlen = (size_t)(p - vstart);
        if (quote && *p == quote) p++;

        if (klen == nlen && br_starts_ci(kstart, name))
        {
            if (vlen >= out_size) vlen = out_size - 1;
            memcpy(out, vstart, vlen);
            out[vlen] = '\0';
            return 1;
        }
    }
    return 0;
}

/* Decode helper is implemented in the HTTP section below. */
static size_t browser_decode_chunked_http(char* buf, size_t total_len);

/* External stylesheets are fetched by the browser worker, never by the GUI thread. */
static void br_load_external_stylesheets(browser_state_t* st, const char* css)
{
    if (st != NULL && css != NULL && css[0] != '\0')
        br_parse_stylesheet(st, css, strlen(css));
}

static render_cmd_t* br_push_cmd(browser_state_t* st, uint8_t type)
{
    if (st->cmd_count >= HTML_MAX_CMDS) return NULL;
    render_cmd_t* c = &st->cmds[st->cmd_count++];
    memset(c, 0, sizeof(*c));
    c->type = type;
    c->scale = 1;
    c->link_idx = -1;
    return c;
}

static uint32_t br_pool_store(browser_state_t* st, const char* s, size_t len)
{
    if (len + 1U > HTML_TEXT_POOL_MAX || st->text_pool_used > HTML_TEXT_POOL_MAX - (uint32_t)(len + 1U))
        return 0;
    uint32_t off = st->text_pool_used;
    memcpy(st->text_pool + off, s, len);
    st->text_pool[off + len] = '\0';
    st->text_pool_used += (uint32_t)(len + 1);
    return off;
}

static int br_add_link(browser_state_t* st, const char* href)
{
    if (href == NULL || href[0] == '\0' || href[0] == '#' || br_starts_ci(href, "javascript:"))
        return -1;
    if (st->link_count >= HTML_MAX_LINKS) return -1;
    int idx = st->link_count++;
    br_resolve_url(st->url, href, st->links[idx], sizeof(st->links[idx]));
    return idx;
}

typedef struct
{
    browser_state_t* st;
    int32_t  view_w;
    int32_t  margin_x;
    int32_t  cur_x;
    int32_t  cur_y;
    int32_t  line_h;
    int32_t  indent_x;
    int32_t  max_y;
    int      at_line_start;
    int      in_pre;
    int      in_table;
    int      table_row_x;
    int      table_col;
    int      table_col_w;
    int      table_row_start_y;
    int      table_row_h;
    int      table_cell_is_th;
    char     line_buf[180];
    int      line_len;
    html_style_t stack[HTML_MAX_STYLE_DEPTH];
    int      depth;
    int      box_start_cmd[HTML_MAX_STYLE_DEPTH];
    int32_t  box_start_y[HTML_MAX_STYLE_DEPTH];
} html_layout_t;

static html_style_t* hl_cur(html_layout_t* hl)
{
    return &hl->stack[hl->depth > 0 ? hl->depth : 0];
}

static int32_t hl_line_height(const html_style_t* s)
{
    if (s->scale >= 3) return 30;
    if (s->scale == 2) return 22;
    return 15;
}

static int32_t hl_char_width(const html_style_t* s)
{
    return (s->scale >= 3) ? 18 : (s->scale == 2) ? 12 : 6;
}

static void hl_flush_line(html_layout_t* hl)
{
    if (hl->line_len == 0)
        return;

    /* Trim trailing spaces (except in <pre>) */
    while (!hl->in_pre && hl->line_len > 0 && hl->line_buf[hl->line_len - 1] == ' ')
        hl->line_len--;
    if (hl->line_len == 0) return;

    html_style_t* s = hl_cur(hl);
    int32_t cw = hl_char_width(s);
    int32_t tw = hl->line_len * cw;
    int32_t avail_w = hl->view_w - hl->margin_x * 2 - hl->indent_x;
    if (hl->in_table) avail_w = hl->table_col_w - 8;
    if (avail_w < 40) avail_w = 40;

    int32_t draw_x = hl->cur_x;
    if (hl->at_line_start && s->align == 1 && tw < avail_w)
        draw_x = hl->margin_x + hl->indent_x + (avail_w - tw) / 2;
    else if (hl->at_line_start && s->align == 2 && tw < avail_w)
        draw_x = hl->margin_x + hl->indent_x + (avail_w - tw);

    uint32_t off = br_pool_store(hl->st, hl->line_buf, (size_t)hl->line_len);
    render_cmd_t* cmd = br_push_cmd(hl->st, RCMD_TEXT);
    if (cmd != NULL)
    {
        cmd->x = draw_x;
        cmd->y = hl->cur_y;
        cmd->w = tw;
        cmd->h = hl_line_height(s);
        cmd->scale = s->scale ? s->scale : 1;
        cmd->bold = s->bold;
        cmd->underline = s->underline;
        cmd->strike = s->strike;
        cmd->italic = s->italic;
        cmd->link_idx = s->link_idx;
        cmd->color = s->has_color ? s->color : 0xFF1F2937U;
        cmd->bg_color = (s->has_bg && !hl->in_table) ? s->bg_color : 0U;
        cmd->text_off = off;
        cmd->text_len = (uint16_t)hl->line_len;
    }

    hl->cur_x = draw_x + tw;
    hl->at_line_start = 0;
    int32_t lh = hl_line_height(s);
    if (lh > hl->line_h) hl->line_h = lh;
    if (hl->cur_y + hl->line_h > hl->max_y) hl->max_y = hl->cur_y + hl->line_h;
    hl->line_len = 0;
}

static void hl_newline(html_layout_t* hl, int32_t extra_gap)
{
    hl_flush_line(hl);
    int32_t lh = (hl->line_h > 0) ? hl->line_h : hl_line_height(hl_cur(hl));
    hl->cur_y += lh + extra_gap;
    hl->cur_x = hl->in_table ? (hl->table_row_x + hl->table_col * hl->table_col_w + 6)
                             : (hl->margin_x + hl->indent_x);
    hl->line_h = 0;
    hl->at_line_start = 1;
    if (hl->cur_y > hl->max_y) hl->max_y = hl->cur_y;
}

static void hl_emit_google_logo(html_layout_t* hl)
{
    static const char letters[6] = { 'G', 'o', 'o', 'g', 'l', 'e' };
    static const uint32_t colors[6] = {
        0xFF4285F4U, 0xFFEA4335U, 0xFFFBBC05U,
        0xFF4285F4U, 0xFF34A853U, 0xFFEA4335U
    };
    if (!hl->at_line_start) hl_newline(hl, 6);
    else hl->cur_y += 6;

    int32_t word_w = 6 * 22;
    int32_t avail = hl->view_w - hl->margin_x * 2 - hl->indent_x;
    int32_t start_x = hl->margin_x + hl->indent_x;
    if (avail > word_w + 20) start_x += (avail - word_w) / 2;

    int16_t li = hl_cur(hl)->link_idx;
    render_cmd_t* bx = br_push_cmd(hl->st, RCMD_BOX);
    if (bx != NULL)
    {
        bx->x = start_x - 16;
        bx->y = hl->cur_y - 4;
        bx->w = word_w + 32;
        bx->h = 40;
        bx->color = 0xFFFFFFFFU;
        bx->border_col = 0xFFE2E8F0U;
        bx->link_idx = li;
    }
    for (int i = 0; i < 6; i++)
    {
        char s[2] = { letters[i], '\0' };
        uint32_t off = br_pool_store(hl->st, s, 1);
        render_cmd_t* tx = br_push_cmd(hl->st, RCMD_TEXT);
        if (tx != NULL)
        {
            tx->x = start_x + i * 22;
            tx->y = hl->cur_y + 4;
            tx->w = 18;
            tx->h = 26;
            tx->scale = 3;
            tx->bold = 1;
            tx->link_idx = li;
            tx->color = colors[i];
            tx->text_off = off;
            tx->text_len = 1;
        }
    }
    hl->cur_y += 46;
    hl->cur_x = hl->margin_x + hl->indent_x;
    hl->at_line_start = 1;
    if (hl->cur_y > hl->max_y) hl->max_y = hl->cur_y;
}

static void hl_emit_char(html_layout_t* hl, char c)
{
    html_style_t* s = hl_cur(hl);
    if (s->display_none) return;

    if (c == '\r') return;
    if (c == '\n')
    {
        if (hl->in_pre) { hl_newline(hl, 0); return; }
        c = ' ';
    }
    if (c == '\t') c = ' ';

    if (!hl->in_pre && c == ' ')
    {
        if (hl->at_line_start && hl->line_len == 0) return;
        if (hl->line_len > 0 && hl->line_buf[hl->line_len - 1] == ' ') return;
    }
    if (c < 32 || c > 126) return;

    int32_t cw = hl_char_width(s);
    int32_t right_edge = hl->in_table
                             ? (hl->table_row_x + (hl->table_col + 1) * hl->table_col_w - 6)
                             : (hl->view_w - hl->margin_x);
    if (right_edge < hl->cur_x + cw + 4) right_edge = hl->cur_x + cw + 4;

    if (hl->cur_x + (hl->line_len + 1) * cw > right_edge && hl->line_len > 0)
    {
        /* Word wrap: break at last space if possible */
        int brk = -1;
        for (int i = hl->line_len - 1; i > 0; i--)
        {
            if (hl->line_buf[i] == ' ') { brk = i; break; }
        }
        if (brk > 0 && !hl->in_pre)
        {
            char saved[180];
            int slen = hl->line_len - (brk + 1);
            memcpy(saved, hl->line_buf + brk + 1, (size_t)slen);
            hl->line_len = brk;
            hl_newline(hl, 1);
            memcpy(hl->line_buf, saved, (size_t)slen);
            hl->line_len = slen;
        }
        else
        {
            hl_newline(hl, 1);
        }
        if (!hl->in_pre && c == ' ') return;
    }

    if (hl->line_len < (int)sizeof(hl->line_buf) - 1)
        hl->line_buf[hl->line_len++] = c;
}

static void hl_emit_text(html_layout_t* hl, const char* txt)
{
    while (*txt != '\0') hl_emit_char(hl, *txt++);
}

static void br_build_layout(browser_state_t* st, const char* html, int32_t view_w, const char* external_css)
{
    st->last_view_w = view_w;
    if (st->engine != NULL)
    {
        int rc = be_run_pipeline(st->engine, html, external_css, view_w);
        if (rc >= 0)
        {
            st->use_engine = 1;
            st->cmd_count = 0;
            st->text_pool_used = 0;
            st->page_bg = st->engine->page_bg;
            st->content_height = st->engine->content_height;
            st->link_count = st->engine->link_count;
            strncpy(st->title, st->engine->title, sizeof(st->title) - 1U);
            st->title[sizeof(st->title) - 1U] = '\0';
            return;
        }
    }
    st->use_engine = 0;
    st->cmd_count = 0;
    st->text_pool_used = 0;
    st->link_count = 0;
    st->css_rule_count = 0;
    st->title[0] = '\0';
    st->page_bg = 0xFFFFFFFFU;

    /* External CSS first; inline <style> rules later override it in source order. */
    br_load_external_stylesheets(st, external_css);

    /* Pass 1: extract <style> blocks and <title> */
    const char* p = html;
    while (*p != '\0')
    {
        if (*p == '<' && br_starts_ci(p, "<style"))
        {
            const char* gt = strchr(p, '>');
            if (!gt) break;
            gt++;
            const char* end = gt;
            while (*end != '\0' && !(*end == '<' && br_starts_ci(end, "</style"))) end++;
            br_parse_stylesheet(st, gt, (size_t)(end - gt));
            p = end;
            continue;
        }
        if (*p == '<' && br_starts_ci(p, "<title") && st->title[0] == '\0')
        {
            const char* gt = strchr(p, '>');
            if (!gt) break;
            gt++;
            size_t ti = 0;
            while (*gt != '\0' && !(*gt == '<' && br_starts_ci(gt, "</title")) && ti + 1 < sizeof(st->title))
            {
                uint8_t c = (uint8_t)*gt++;
                if ((c == 0xC3 || c == 0xC4 || c == 0xC5) && *gt != '\0')
                {
                    char tr = br_utf8_tr_to_ascii(c, (uint8_t)*gt);
                    if (tr) { gt++; st->title[ti++] = tr; continue; }
                }
                if (c == '&') c = (uint8_t)br_decode_entity(&gt);
                if (c == '\r' || c == '\n' || c == '\t') c = ' ';
                if (c >= 32 && c <= 126) st->title[ti++] = (char)c;
            }
            st->title[ti] = '\0';
            p = gt;
            continue;
        }
        p++;
    }

    /* Pass 2: Tokenize HTML5 + compute layout display list */
    static html_layout_t hl;
    memset(&hl, 0, sizeof(hl));
    hl.st = st;
    hl.view_w = (view_w > 120) ? view_w : 640;
    hl.margin_x = 18;
    hl.cur_x = hl.margin_x;
    hl.cur_y = 14;
    hl.at_line_start = 1;
    hl.depth = 0;
    for (int i = 0; i < HTML_MAX_STYLE_DEPTH; i++) hl.box_start_cmd[i] = -1;

    html_style_t* root = &hl.stack[0];
    root->color = 0xFF1F2937U;
    root->has_color = 1;
    root->scale = 1;
    root->link_idx = -1;
    strcpy(root->tag, "body");
    br_apply_css_rules(st, "body", NULL, NULL, root);
    if (root->has_bg) st->page_bg = root->bg_color;

    int skip_script = 0, skip_style = 0, skip_head = 0, skip_replaced_content = 0;
    int list_depth = 0;

    p = html;
    while (*p != '\0' && st->cmd_count < HTML_MAX_CMDS - 4)
    {
        /* HTML Comment <!-- ... --> */
        if (p[0] == '<' && p[1] == '!' && p[2] == '-' && p[3] == '-')
        {
            p += 4;
            while (*p != '\0' && !(p[0] == '-' && p[1] == '-' && p[2] == '>')) p++;
            if (*p != '\0') p += 3;
            continue;
        }
        /* Doctype / processing instruction */
        if (p[0] == '<' && (p[1] == '!' || p[1] == '?'))
        {
            while (*p != '\0' && *p != '>') p++;
            if (*p == '>') p++;
            continue;
        }

        if (*p == '<')
        {
            p++;
            int is_close = 0;
            if (*p == '/') { is_close = 1; p++; }
            p = br_skip_ws(p);

            char tag[20];
            size_t ti = 0;
            while (*p != '\0' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' &&
                   *p != '>' && *p != '/' && ti + 1 < sizeof(tag))
                tag[ti++] = (char)br_tolower((uint8_t)*p++);
            tag[ti] = '\0';

            /* Capture attribute substring */
            char attrs[320];
            size_t ai = 0;
            int in_q = 0; char qc = 0;
            while (*p != '\0')
            {
                if (!in_q && *p == '>') break;
                if (!in_q && (*p == '"' || *p == '\'')) { in_q = 1; qc = *p; }
                else if (in_q && *p == qc) in_q = 0;
                if (ai + 1 < sizeof(attrs)) attrs[ai++] = *p;
                p++;
            }
            attrs[ai] = '\0';
            if (*p == '>') p++;

            /* HTML5 RAWTEXT: <script> ve <style> icini JS/CSS tirnaklarina takilmadan hizlica atla */
            if (br_eq_ci(tag, "script"))
            {
                if (!is_close)
                {
                    while (*p != '\0' && !(*p == '<' && br_starts_ci(p, "</script"))) p++;
                    if (*p != '\0') { const char* gt = strchr(p, '>'); p = gt ? (gt + 1) : (p + 8); }
                }
                continue;
            }
            if (br_eq_ci(tag, "style"))
            {
                if (!is_close)
                {
                    while (*p != '\0' && !(*p == '<' && br_starts_ci(p, "</style"))) p++;
                    if (*p != '\0') { const char* gt = strchr(p, '>'); p = gt ? (gt + 1) : (p + 7); }
                }
                continue;
            }
            if (br_eq_ci(tag, "head")) { skip_head = !is_close; continue; }
            /* <body> goruldugunde takili kalmis <head> bayragini zorla kapat */
            if (br_eq_ci(tag, "body") && !is_close) { skip_head = 0; skip_script = 0; skip_style = 0; }
            if (skip_replaced_content > 1)
            {
                int match_close = (is_close &&
                    ((skip_replaced_content == 2 && br_eq_ci(tag, "video")) ||
                     (skip_replaced_content == 3 && br_eq_ci(tag, "audio")) ||
                     (skip_replaced_content == 4 && br_eq_ci(tag, "canvas")) ||
                     (skip_replaced_content == 5 && br_eq_ci(tag, "iframe")) ||
                     (skip_replaced_content == 6 && (br_eq_ci(tag, "object") || br_eq_ci(tag, "embed")))));
                if (match_close) skip_replaced_content = 0;
                continue;
            }
            if (br_eq_ci(tag, "svg"))
            {
                if (!is_close)
                {
                    if (br_is_google_logo_attrs(st->url, attrs))
                        hl_emit_google_logo(&hl);
                    else
                    {
                        char aria[64];
                        br_get_attr(attrs, "aria-label", aria, sizeof(aria));
                        if (aria[0] != '\0')
                        {
                            if (!hl.at_line_start) hl_newline(&hl, 3);
                            char lbl[80];
                            snprintf(lbl, sizeof(lbl), "[SVG] %s", aria);
                            int32_t bw = (int32_t)strlen(lbl) * 6 + 20;
                            if (bw > hl.view_w - hl.margin_x * 2) bw = hl.view_w - hl.margin_x * 2;
                            int16_t li = hl_cur(&hl)->link_idx;
                            render_cmd_t* bx = br_push_cmd(st, RCMD_BOX);
                            if (bx != NULL)
                            {
                                bx->x = hl.margin_x + hl.indent_x;
                                bx->y = hl.cur_y;
                                bx->w = bw;
                                bx->h = 22;
                                bx->color = 0xFFF1F5F9U;
                                bx->border_col = 0xFFCBD5E1U;
                                bx->link_idx = li;
                            }
                            uint32_t off = br_pool_store(st, lbl, strlen(lbl));
                            render_cmd_t* tx = br_push_cmd(st, RCMD_TEXT);
                            if (tx != NULL)
                            {
                                tx->x = hl.margin_x + hl.indent_x + 10;
                                tx->y = hl.cur_y + 5;
                                tx->w = bw - 16;
                                tx->h = 14;
                                tx->scale = 1;
                                tx->link_idx = li;
                                tx->color = 0xFF334155U;
                                tx->text_off = off;
                                tx->text_len = (uint16_t)strlen(lbl);
                            }
                            hl.cur_y += 28;
                            hl.cur_x = hl.margin_x + hl.indent_x;
                            hl.at_line_start = 1;
                        }
                    }
                }
                skip_replaced_content = !is_close;
                continue;
            }
            if (skip_script || skip_style || skip_head || skip_replaced_content) continue;

            if (br_eq_ci(tag, "body") && !is_close)
            {
                char cls[64], id[40], sty[192];
                br_get_attr(attrs, "class", cls, sizeof(cls));
                br_get_attr(attrs, "id", id, sizeof(id));
                br_apply_css_rules(st, "body", cls[0] ? cls : NULL, id[0] ? id : NULL, root);
                if (br_get_attr(attrs, "style", sty, sizeof(sty))) br_apply_inline_style(sty, root);
                if (root->has_bg) st->page_bg = root->bg_color;
                continue;
            }
            if (br_eq_ci(tag, "meta") || br_eq_ci(tag, "link") || br_eq_ci(tag, "title") ||
                br_eq_ci(tag, "html") || br_eq_ci(tag, "body") || br_eq_ci(tag, "source"))
                continue;

            /* Closing tag */
            if (is_close)
            {
                if (br_eq_ci(tag, "pre") || br_eq_ci(tag, "code"))
                    hl.in_pre = 0;

                if (br_eq_ci(tag, "br")) continue;

                int is_block = (br_eq_ci(tag, "p") || br_eq_ci(tag, "div") || br_eq_ci(tag, "section") ||
                                br_eq_ci(tag, "article") || br_eq_ci(tag, "header") || br_eq_ci(tag, "footer") ||
                                br_eq_ci(tag, "nav") || br_eq_ci(tag, "main") || br_eq_ci(tag, "aside") ||
                                br_eq_ci(tag, "h1") || br_eq_ci(tag, "h2") || br_eq_ci(tag, "h3") ||
                                br_eq_ci(tag, "h4") || br_eq_ci(tag, "h5") || br_eq_ci(tag, "h6") ||
                                br_eq_ci(tag, "li") || br_eq_ci(tag, "ul") || br_eq_ci(tag, "ol") ||
                                br_eq_ci(tag, "blockquote") || br_eq_ci(tag, "pre") ||
                                br_eq_ci(tag, "table") || br_eq_ci(tag, "tr") || br_eq_ci(tag, "form") ||
                                br_eq_ci(tag, "center") || br_eq_ci(tag, "figure") ||
                                br_eq_ci(tag, "address") || br_eq_ci(tag, "details") ||
                                br_eq_ci(tag, "fieldset") || br_eq_ci(tag, "legend") ||
                                br_eq_ci(tag, "dl") || br_eq_ci(tag, "dt") || br_eq_ci(tag, "dd") ||
                                br_eq_ci(tag, "summary"));

                if (br_eq_ci(tag, "a") || br_eq_ci(tag, "strong") || br_eq_ci(tag, "b") ||
                    br_eq_ci(tag, "em") || br_eq_ci(tag, "i") || br_eq_ci(tag, "u") ||
                    br_eq_ci(tag, "span") || br_eq_ci(tag, "code") || br_eq_ci(tag, "mark") ||
                    br_eq_ci(tag, "small") || br_eq_ci(tag, "label") || br_eq_ci(tag, "font") ||
                    br_eq_ci(tag, "s") || br_eq_ci(tag, "del") || br_eq_ci(tag, "ins"))
                {
                    hl_flush_line(&hl);
                }

                if (is_block && !hl.at_line_start)
                    hl_newline(&hl, br_eq_ci(tag, "p") ? 6 : 3);
                else if (is_block && (br_eq_ci(tag, "h1") || br_eq_ci(tag, "h2") || br_eq_ci(tag, "p")))
                    hl.cur_y += 4;
                if (is_block && hl_cur(&hl)->margin_v > 0) hl.cur_y += hl_cur(&hl)->margin_v;

                if (br_eq_ci(tag, "ul") || br_eq_ci(tag, "ol"))
                {
                    if (list_depth > 0) list_depth--;
                    hl.indent_x -= 20;
                    if (hl.indent_x < 0) hl.indent_x = 0;
                    hl.cur_y += 4;
                }
                else if (br_eq_ci(tag, "blockquote"))
                {
                    hl_flush_line(&hl);
                    render_cmd_t* bar = br_push_cmd(st, RCMD_BOX);
                    if (bar != NULL)
                    {
                        bar->x = hl.margin_x + hl.indent_x - 12;
                        bar->y = hl.box_start_y[hl.depth];
                        bar->w = 4;
                        bar->h = (hl.cur_y > bar->y) ? (hl.cur_y - bar->y) : 16;
                        bar->color = 0xFF3B82F6U;
                    }
                    hl.indent_x -= 18;
                    if (hl.indent_x < 0) hl.indent_x = 0;
                    hl.cur_y += 6;
                }
                else if (br_eq_ci(tag, "tr") && hl.in_table)
                {
                    hl_flush_line(&hl);
                    if (hl.table_row_h < 22) hl.table_row_h = 22;
                    hl.cur_y = hl.table_row_start_y + hl.table_row_h;
                    hl.cur_x = hl.margin_x + hl.indent_x;
                    hl.at_line_start = 1;
                    hl.table_col = 0;
                }
                else if (br_eq_ci(tag, "td") || br_eq_ci(tag, "th"))
                {
                    hl_flush_line(&hl);
                    int32_t cell_h = hl.cur_y - hl.table_row_start_y + 18;
                    if (cell_h > hl.table_row_h) hl.table_row_h = cell_h;
                    render_cmd_t* cell = br_push_cmd(st, RCMD_BOX);
                    if (cell != NULL)
                    {
                        cell->x = hl.table_row_x + hl.table_col * hl.table_col_w;
                        cell->y = hl.table_row_start_y;
                        cell->w = hl.table_col_w;
                        cell->h = 22;
                        cell->color = 0U;
                        cell->border_col = 0xFFCBD5E1U;
                    }
                    hl.table_col++;
                    if (hl.table_col >= HTML_MAX_TABLE_COLS) hl.table_col = HTML_MAX_TABLE_COLS - 1;
                    hl.cur_y = hl.table_row_start_y + 4;
                    hl.cur_x = hl.table_row_x + hl.table_col * hl.table_col_w + 6;
                    hl.at_line_start = 1;
                }
                else if (br_eq_ci(tag, "table"))
                {
                    hl.in_table = 0;
                    hl.cur_y += 6;
                    hl.cur_x = hl.margin_x + hl.indent_x;
                    hl.at_line_start = 1;
                }

                /* HTML is frequently imperfect. A closing tag unwinds to the
                 * nearest matching ancestor instead of leaving stale styles on
                 * the rest of the document (e.g. <b><p>text</b>...). */
                int match_depth = hl.depth;
                while (match_depth > 0 && !br_eq_ci(hl.stack[match_depth].tag, tag))
                    match_depth--;
                if (match_depth > 0)
                {
                    while (hl.depth >= match_depth)
                    {
                        int bcmd = hl.box_start_cmd[hl.depth];
                        if (bcmd >= 0 && bcmd < st->cmd_count)
                        {
                            int32_t bh = hl.cur_y - hl.box_start_y[hl.depth] + 6;
                            if (bh < 20) bh = 20;
                            st->cmds[bcmd].h = bh;
                        }
                        hl.box_start_cmd[hl.depth] = -1;
                        hl.depth--;
                    }
                }
                continue;
            }

            /* Opening tags */
            if (br_eq_ci(tag, "br"))
            {
                hl_newline(&hl, 1);
                continue;
            }
            if (br_eq_ci(tag, "hr"))
            {
                if (!hl.at_line_start) hl_newline(&hl, 4);
                else hl.cur_y += 4;
                render_cmd_t* ln = br_push_cmd(st, RCMD_LINE);
                if (ln != NULL)
                {
                    ln->x = hl.margin_x + hl.indent_x;
                    ln->y = hl.cur_y;
                    ln->w = hl.view_w - hl.margin_x * 2 - hl.indent_x;
                    ln->h = 1;
                    ln->color = 0xFFCBD5E1U;
                }
                hl.cur_y += 10;
                hl.cur_x = hl.margin_x + hl.indent_x;
                hl.at_line_start = 1;
                continue;
            }
            if (br_eq_ci(tag, "img"))
            {
                if (br_is_google_logo_attrs(st->url, attrs))
                {
                    hl_emit_google_logo(&hl);
                    continue;
                }
                char alt[80], w_a[16], h_a[16];
                br_get_attr(attrs, "alt", alt, sizeof(alt));
                br_get_attr(attrs, "width", w_a, sizeof(w_a));
                br_get_attr(attrs, "height", h_a, sizeof(h_a));
                if (alt[0] == '\0') strcpy(alt, "Image");
                if (!hl.at_line_start) hl_newline(&hl, 4);
                char label[112];
                if (w_a[0] != '\0' && h_a[0] != '\0')
                    snprintf(label, sizeof(label), "[IMG %sx%s] %s", w_a, h_a, alt);
                else
                    snprintf(label, sizeof(label), "[IMG] %s", alt);
                int32_t bw = (int32_t)strlen(label) * 6 + 24;
                if (bw > hl.view_w - hl.margin_x * 2) bw = hl.view_w - hl.margin_x * 2;
                int16_t li = hl_cur(&hl)->link_idx;
                render_cmd_t* bx = br_push_cmd(st, RCMD_BOX);
                if (bx != NULL)
                {
                    bx->x = hl.margin_x + hl.indent_x;
                    bx->y = hl.cur_y;
                    bx->w = bw;
                    bx->h = 26;
                    bx->color = (li >= 0) ? 0xFFDBEAFEU : 0xFFEFF6FFU;
                    bx->border_col = (li >= 0) ? 0xFF2563EBU : 0xFF93C5FDU;
                    bx->link_idx = li;
                }
                uint32_t off = br_pool_store(st, label, strlen(label));
                render_cmd_t* tx = br_push_cmd(st, RCMD_TEXT);
                if (tx != NULL)
                {
                    tx->x = hl.margin_x + hl.indent_x + 12;
                    tx->y = hl.cur_y + 7;
                    tx->w = bw - 16;
                    tx->h = 14;
                    tx->scale = 1;
                    tx->link_idx = li;
                    tx->color = 0xFF1E40AFU;
                    tx->text_off = off;
                    tx->text_len = (uint16_t)strlen(label);
                }
                hl.cur_y += 32;
                hl.cur_x = hl.margin_x + hl.indent_x;
                hl.at_line_start = 1;
                continue;
            }
            if (br_eq_ci(tag, "video") || br_eq_ci(tag, "audio") || br_eq_ci(tag, "canvas") ||
                br_eq_ci(tag, "iframe") || br_eq_ci(tag, "object") || br_eq_ci(tag, "embed"))
            {
                char label[112], title_a[72], w_a[16], h_a[16];
                br_get_attr(attrs, "title", title_a, sizeof(title_a));
                br_get_attr(attrs, "aria-label", title_a, sizeof(title_a));
                br_get_attr(attrs, "width", w_a, sizeof(w_a));
                br_get_attr(attrs, "height", h_a, sizeof(h_a));
                const char* kind = br_eq_ci(tag, "video") ? "VIDEO" :
                                   br_eq_ci(tag, "audio") ? "AUDIO" :
                                   br_eq_ci(tag, "canvas") ? "CANVAS" :
                                   br_eq_ci(tag, "iframe") ? "IFRAME" : "EMBED";
                if (title_a[0]) snprintf(label, sizeof(label), "[%s] %s", kind, title_a);
                else snprintf(label, sizeof(label), "[%s - destek servisi gerekli]", kind);
                if (!hl.at_line_start) hl_newline(&hl, 4);
                int32_t bw = 280;
                if (w_a[0]) { int q = 0; for (int z=0; w_a[z]>='0' && w_a[z]<='9'; z++) q=q*10+(w_a[z]-'0'); if (q>=80 && q<=600) bw=q; }
                if (bw > hl.view_w - hl.margin_x * 2) bw = hl.view_w - hl.margin_x * 2;
                int32_t bh = br_eq_ci(tag, "audio") ? 42 : 112;
                if (h_a[0]) { int q = 0; for (int z=0; h_a[z]>='0' && h_a[z]<='9'; z++) q=q*10+(h_a[z]-'0'); if (q>=24 && q<=400) bh=q; }
                render_cmd_t* bx = br_push_cmd(st, RCMD_BOX);
                if (bx) { bx->x=hl.margin_x+hl.indent_x; bx->y=hl.cur_y; bx->w=bw; bx->h=bh; bx->color=0xFFF1F5F9U; bx->border_col=0xFF94A3B8U; }
                uint32_t off = br_pool_store(st, label, strlen(label));
                render_cmd_t* tx = br_push_cmd(st, RCMD_TEXT);
                if (tx) { tx->x=hl.margin_x+hl.indent_x+10; tx->y=hl.cur_y+8; tx->w=bw-20; tx->h=14; tx->scale=1; tx->color=0xFF334155U; tx->text_off=off; tx->text_len=(uint16_t)strlen(label); }
                hl.cur_y += bh + 8; hl.cur_x=hl.margin_x+hl.indent_x; hl.at_line_start=1;
                if (hl.cur_y > hl.max_y) hl.max_y=hl.cur_y;
                if (!br_eq_ci(tag, "embed"))
                {
                    /* Children of replaced elements are not laid out as visible content. */
                    if (br_eq_ci(tag, "video")) skip_replaced_content = 2;
                    else if (br_eq_ci(tag, "audio")) skip_replaced_content = 3;
                    else if (br_eq_ci(tag, "canvas")) skip_replaced_content = 4;
                    else if (br_eq_ci(tag, "iframe")) skip_replaced_content = 5;
                    else skip_replaced_content = 6;
                }
                continue;
            }
            if (br_eq_ci(tag, "input"))
            {
                char type_a[24], val_a[64], ph_a[64];
                br_get_attr(attrs, "type", type_a, sizeof(type_a));
                br_get_attr(attrs, "value", val_a, sizeof(val_a));
                br_get_attr(attrs, "placeholder", ph_a, sizeof(ph_a));
                if (br_eq_ci(type_a, "hidden")) continue;
                const char* show = val_a[0] ? val_a : (ph_a[0] ? ph_a : (br_eq_ci(type_a, "submit") ? "Submit" : "   "));
                int is_btn = (br_eq_ci(type_a, "submit") || br_eq_ci(type_a, "button"));
                int32_t bw = (int32_t)strlen(show) * 6 + 20;
                if (!is_btn && bw < 140) bw = 140;
                int16_t li = hl_cur(&hl)->link_idx;
                hl_flush_line(&hl);
                render_cmd_t* bx = br_push_cmd(st, RCMD_BOX);
                if (bx != NULL)
                {
                    bx->x = hl.cur_x + 2;
                    bx->y = hl.cur_y - 1;
                    bx->w = bw;
                    bx->h = 20;
                    bx->color = is_btn ? 0xFFE2E8F0U : 0xFFFFFFFFU;
                    bx->border_col = 0xFF64748BU;
                    bx->link_idx = li;
                }
                uint32_t off = br_pool_store(st, show, strlen(show));
                render_cmd_t* tx = br_push_cmd(st, RCMD_TEXT);
                if (tx != NULL)
                {
                    tx->x = hl.cur_x + 10;
                    tx->y = hl.cur_y + 3;
                    tx->w = bw - 8;
                    tx->h = 14;
                    tx->scale = 1;
                    tx->link_idx = li;
                    tx->color = is_btn ? 0xFF0F172AU : (val_a[0] ? 0xFF1F2937U : 0xFF64748BU);
                    tx->text_off = off;
                    tx->text_len = (uint16_t)strlen(show);
                }
                hl.cur_x += bw + 8;
                hl.at_line_start = 0;
                if (hl.line_h < 22) hl.line_h = 22;
                continue;
            }

            /* Push style onto stack */
            html_style_t next = *hl_cur(&hl);
            strncpy(next.tag, tag, sizeof(next.tag) - 1);
            next.tag[sizeof(next.tag) - 1] = '\0';
            next.has_bg = 0;
            next.bg_color = 0;
            next.has_border = 0;
            next.pad = 0;
            next.margin_v = 0;

            /* HTML semantic defaults */
            int is_block = 0;
            if (br_eq_ci(tag, "h1")) { next.scale = 3; next.bold = 1; next.color = 0xFF0F2C59U; next.has_color = 1; is_block = 1; }
            else if (br_eq_ci(tag, "h2")) { next.scale = 2; next.bold = 1; next.color = 0xFF1E3A8AU; next.has_color = 1; is_block = 1; }
            else if (br_eq_ci(tag, "h3") || br_eq_ci(tag, "h4") || br_eq_ci(tag, "h5") || br_eq_ci(tag, "h6"))
            { next.scale = 1; next.bold = 1; next.color = 0xFF1D4ED8U; next.has_color = 1; is_block = 1; }
            else if (br_eq_ci(tag, "p") || br_eq_ci(tag, "div") || br_eq_ci(tag, "section") ||
                     br_eq_ci(tag, "article") || br_eq_ci(tag, "header") || br_eq_ci(tag, "footer") ||
                     br_eq_ci(tag, "nav") || br_eq_ci(tag, "main") || br_eq_ci(tag, "aside") ||
                     br_eq_ci(tag, "form") || br_eq_ci(tag, "figure") || br_eq_ci(tag, "figcaption"))
            { is_block = 1; }
            else if (br_eq_ci(tag, "center")) { is_block = 1; next.align = 1; }
            else if (br_eq_ci(tag, "strong") || br_eq_ci(tag, "b") || br_eq_ci(tag, "summary") || br_eq_ci(tag, "dt")) { next.bold = 1; }
            else if (br_eq_ci(tag, "em") || br_eq_ci(tag, "i") || br_eq_ci(tag, "address")) { next.italic = 1; if (br_eq_ci(tag, "address")) is_block = 1; }
            else if (br_eq_ci(tag, "u") || br_eq_ci(tag, "ins")) { next.underline = 1; }
            else if (br_eq_ci(tag, "s") || br_eq_ci(tag, "del") || br_eq_ci(tag, "strike")) { next.strike = 1; }
            else if (br_eq_ci(tag, "small")) { if (next.scale > 1) next.scale--; }
            else if (br_eq_ci(tag, "mark")) { next.bg_color = 0xFFFEF08AU; next.has_bg = 1; }
            else if (br_eq_ci(tag, "code") || br_eq_ci(tag, "kbd"))
            { next.bg_color = 0xFFF1F5F9U; next.has_bg = 1; next.color = 0xFFBE123CU; next.has_color = 1; }
            else if (br_eq_ci(tag, "pre"))
            { next.bg_color = 0xFFF1F5F9U; next.has_bg = 1; next.border_col = 0xFFCBD5E1U; next.has_border = 1; next.pad = 8; is_block = 1; hl.in_pre = 1; }
            else if (br_eq_ci(tag, "blockquote"))
            { is_block = 1; next.color = 0xFF475569U; next.has_color = 1; }
            else if (br_eq_ci(tag, "a"))
            {
                char href[BROWSER_URL_MAX];
                if (br_get_attr(attrs, "href", href, sizeof(href)))
                {
                    int li = br_add_link(st, href);
                    if (li >= 0)
                    {
                        next.link_idx = (int16_t)li;
                        next.color = 0xFF1D4ED8U;
                        next.has_color = 1;
                        next.underline = 1;
                    }
                }
            }
            else if (br_eq_ci(tag, "button"))
            {
                next.bg_color = 0xFF2563EBU; next.has_bg = 1;
                next.color = 0xFFFFFFFFU; next.has_color = 1;
                next.bold = 1;
            }
            else if (br_eq_ci(tag, "font"))
            {
                char cstr[32];
                if (br_get_attr(attrs, "color", cstr, sizeof(cstr)))
                {
                    uint32_t c = 0;
                    if (br_parse_color(cstr, &c)) { next.color = c; next.has_color = 1; }
                }
            }
            else if (br_eq_ci(tag, "ul") || br_eq_ci(tag, "ol"))
            {
                is_block = 1;
                next.is_list_ol = (uint8_t)br_eq_ci(tag, "ol");
                next.list_counter = 0;
                list_depth++;
            }
            else if (br_eq_ci(tag, "li"))
            {
                is_block = 1;
            }
            else if (br_eq_ci(tag, "table"))
            {
                is_block = 1;
                hl.in_table = 1;
                hl.table_row_x = hl.margin_x + hl.indent_x;
                hl.table_col = 0;
                hl.table_col_w = (hl.view_w - hl.margin_x * 2 - hl.indent_x) / 3;
                if (hl.table_col_w < 90) hl.table_col_w = 90;
            }
            else if (br_eq_ci(tag, "th"))
            {
                next.bold = 1;
                next.bg_color = 0xFFE2E8F0U;
                next.has_bg = 1;
                hl.table_cell_is_th = 1;
            }
            else if (br_eq_ci(tag, "td"))
            {
                hl.table_cell_is_th = 0;
            }

            /* Apply CSS rules & inline style="..." */
            char cls_a[64], id_a[40], sty_a[192];
            br_get_attr(attrs, "class", cls_a, sizeof(cls_a));
            br_get_attr(attrs, "id", id_a, sizeof(id_a));
            br_apply_css_rules(st, tag, cls_a[0] ? cls_a : NULL, id_a[0] ? id_a : NULL, &next);
            if (br_get_attr(attrs, "style", sty_a, sizeof(sty_a)))
                br_apply_inline_style(sty_a, &next);

            if (br_eq_ci(tag, "a") || br_eq_ci(tag, "strong") || br_eq_ci(tag, "b") ||
                br_eq_ci(tag, "em") || br_eq_ci(tag, "i") || br_eq_ci(tag, "u") ||
                br_eq_ci(tag, "s") || br_eq_ci(tag, "del") || br_eq_ci(tag, "ins") ||
                br_eq_ci(tag, "span") || br_eq_ci(tag, "code") || br_eq_ci(tag, "mark") ||
                br_eq_ci(tag, "button") || br_eq_ci(tag, "font") || br_eq_ci(tag, "small"))
            {
                hl_flush_line(&hl);
            }

            if (is_block && !hl.at_line_start)
                hl_newline(&hl, br_eq_ci(tag, "h1") ? 8 : 4);
            if (is_block && next.margin_v > 0) hl.cur_y += next.margin_v;
            else if (br_eq_ci(tag, "h1")) hl.cur_y += 6;
            else if (br_eq_ci(tag, "h2")) hl.cur_y += 4;

            if (br_eq_ci(tag, "ul") || br_eq_ci(tag, "ol"))
                hl.indent_x += 20;
            if (br_eq_ci(tag, "blockquote"))
                hl.indent_x += 18;

            if (br_eq_ci(tag, "li"))
            {
                /* Increment parent list counter */
                if (hl.depth > 0 && hl.stack[hl.depth].is_list_ol)
                    hl.stack[hl.depth].list_counter++;
                render_cmd_t* bul = br_push_cmd(st, RCMD_BULLET);
                if (bul != NULL)
                {
                    bul->x = hl.margin_x + hl.indent_x - 12;
                    bul->y = hl.cur_y + 5;
                    bul->w = 4;
                    bul->h = 4;
                    bul->color = 0xFF2563EBU;
                    bul->link_idx = (hl.depth > 0 && hl.stack[hl.depth].is_list_ol)
                                        ? hl.stack[hl.depth].list_counter : -1;
                }
            }
            if (br_eq_ci(tag, "tr") && hl.in_table)
            {
                hl.table_row_start_y = hl.cur_y;
                hl.table_row_h = 22;
                hl.table_col = 0;
                hl.cur_x = hl.table_row_x + 6;
                hl.cur_y = hl.table_row_start_y + 4;
                hl.at_line_start = 1;
            }

            if (hl.depth + 1 < HTML_MAX_STYLE_DEPTH)
            {
                hl.depth++;
                hl.stack[hl.depth] = next;
                hl.box_start_y[hl.depth] = hl.cur_y;
                hl.box_start_cmd[hl.depth] = -1;

                /* Create background/border box for styled block containers */
                if (is_block && (next.has_bg || next.has_border) && !next.display_none)
                {
                    render_cmd_t* bx = br_push_cmd(st, RCMD_BOX);
                    if (bx != NULL)
                    {
                        bx->x = hl.margin_x + hl.indent_x - 4;
                        bx->y = hl.cur_y - 2;
                        bx->w = hl.view_w - (hl.margin_x + hl.indent_x) * 2 + 8;
                        bx->h = 22;
                        bx->color = next.has_bg ? next.bg_color : 0U;
                        bx->border_col = next.has_border ? next.border_col : 0U;
                        hl.box_start_cmd[hl.depth] = st->cmd_count - 1;
                        if (next.pad > 0) hl.cur_y += next.pad / 2;
                    }
                }
            }
            continue;
        }

        if (skip_script || skip_style || skip_head || skip_replaced_content)
        {
            p++;
            continue;
        }

        uint8_t c = (uint8_t)*p++;
        if ((c == 0xC3 || c == 0xC4 || c == 0xC5) && *p != '\0')
        {
            char tr = br_utf8_tr_to_ascii(c, (uint8_t)*p);
            if (tr != 0)
            {
                p++;
                hl_emit_char(&hl, tr);
                continue;
            }
        }
        if (c == '&')
        {
            c = (uint8_t)br_decode_entity(&p);
        }
        hl_emit_char(&hl, (char)c);
    }

    hl_flush_line(&hl);
    if (st->cmd_count == 0)
    {
        int32_t bx_w = (hl.view_w > 60) ? (hl.view_w - 40) : 320;
        render_cmd_t* bx = br_push_cmd(st, RCMD_BOX);
        if (bx) { bx->x = 18; bx->y = 20; bx->w = bx_w; bx->h = 56; bx->color = 0xFFF8FAFCU; bx->border_col = 0xFFCBD5E1U; bx->link_idx = -1; }
        char h1[128], h2[128];
        snprintf(h1, sizeof(h1), "%s", st->title[0] ? st->title : st->url);
        snprintf(h2, sizeof(h2), "No visible HTML content found in %u received bytes.", (unsigned)st->raw_bytes);
        uint32_t o1 = br_pool_store(st, h1, strlen(h1));
        uint32_t o2 = br_pool_store(st, h2, strlen(h2));
        render_cmd_t* t1 = br_push_cmd(st, RCMD_TEXT);
        if (t1) { t1->x = 30; t1->y = 30; t1->w = bx_w - 24; t1->h = 14; t1->scale = 1; t1->bold = 1; t1->link_idx = -1; t1->color = 0xFF0F172AU; t1->text_off = o1; t1->text_len = (uint16_t)strlen(h1); }
        render_cmd_t* t2 = br_push_cmd(st, RCMD_TEXT);
        if (t2) { t2->x = 30; t2->y = 48; t2->w = bx_w - 24; t2->h = 14; t2->scale = 1; t2->link_idx = -1; t2->color = 0xFF475569U; t2->text_off = o2; t2->text_len = (uint16_t)strlen(h2); }
        hl.max_y = 92;
    }
    st->content_height = hl.max_y + 24;
    if (st->content_height < 100) st->content_height = 100;
}

/* ==================== History & Navigation ==================== */

static void browser_history_push(browser_state_t* st, const char* url)
{
    if (st->history_pos >= 0 && st->history_pos < st->history_count &&
        strcmp(st->history[st->history_pos], url) == 0)
        return;

    int next_pos = st->history_pos + 1;
    if (next_pos >= BROWSER_HISTORY_MAX)
    {
        for (int i = 1; i < BROWSER_HISTORY_MAX; i++)
            strncpy(st->history[i - 1], st->history[i], BROWSER_URL_MAX - 1);
        next_pos = BROWSER_HISTORY_MAX - 1;
    }
    strncpy(st->history[next_pos], url, BROWSER_URL_MAX - 1);
    st->history[next_pos][BROWSER_URL_MAX - 1] = '\0';
    st->history_pos = next_pos;
    st->history_count = next_pos + 1;
}

static int browser_extract_redirect(const char* headers, const char* body,
                                    char* out_loc, size_t out_size)
{
    out_loc[0] = '\0';
    const char* p = headers;
    while (p != NULL && p < body && *p != '\0')
    {
        if (br_starts_ci(p, "location:"))
        {
            p += 9;
            while (*p == ' ' || *p == '\t') p++;
            size_t i = 0;
            while (*p != '\0' && *p != '\r' && *p != '\n' && i + 1 < out_size)
                out_loc[i++] = *p++;
            out_loc[i] = '\0';
            return (i > 0) ? 1 : 0;
        }
        while (p < body && *p != '\n' && *p != '\0') p++;
        if (*p == '\n') p++;
    }
    return 0;
}

static size_t browser_decode_chunked_http(char* buf, size_t total_len)
{
    if (buf == NULL || total_len < 4U) return total_len;
    size_t hdr = 0;
    for (size_t i = 0; i + 3U < total_len; i++)
    {
        if (buf[i] == '\r' && buf[i + 1] == '\n' &&
            buf[i + 2] == '\r' && buf[i + 3] == '\n')
        { hdr = i + 4U; break; }
    }
    if (hdr == 0) return total_len;

    int is_chunked = 0;
    for (size_t p = 0; p < hdr; )
    {
        if (br_starts_ci(buf + p, "transfer-encoding:"))
        {
            const char* v = buf + p + 18;
            while ((size_t)(v - buf) < hdr && (*v == ' ' || *v == '\t')) v++;
            if ((size_t)(v - buf) < hdr && br_starts_ci(v, "chunked")) is_chunked = 1;
        }
        while (p < hdr && buf[p] != '\n') p++;
        if (p < hdr) p++;
    }
    if (!is_chunked) return total_len;

    size_t body_len = total_len - hdr;
    size_t rpos = 0, wpos = 0;
    while (rpos < body_len)
    {
        size_t csz = 0;
        int got_digit = 0;
        while (rpos < body_len)
        {
            int hv = br_hex_val(buf[hdr + rpos]);
            if (hv < 0) break;
            if (csz > ((size_t)~(size_t)0 >> 4)) return hdr + wpos;
            csz = (csz << 4) | (size_t)hv;
            got_digit = 1;
            rpos++;
        }
        if (!got_digit) break;
        while (rpos < body_len && buf[hdr + rpos] != '\n') rpos++;
        if (rpos < body_len) rpos++;
        if (csz == 0) break;
        if (rpos > body_len || csz > body_len - rpos) break;
        if (wpos > body_len || csz > body_len - wpos) break;
        memmove(buf + hdr + wpos, buf + hdr + rpos, csz);
        wpos += csz;
        rpos += csz;
        if (rpos < body_len && buf[hdr + rpos] == '\r') rpos++;
        if (rpos < body_len && buf[hdr + rpos] == '\n') rpos++;
    }
    buf[hdr + wpos] = '\0';
    return hdr + wpos;
}

static char* browser_find_http_body(char* response, size_t length)
{
    if (response == NULL) return NULL;
    for (size_t i = 0; i + 3U < length; i++)
    {
        if (response[i] == '\r' && response[i + 1] == '\n' &&
            response[i + 2] == '\r' && response[i + 3] == '\n')
            return response + i + 4U;
        if (i + 1U < length && response[i] == '\n' && response[i + 1] == '\n')
            return response + i + 2U;
    }
    return response;
}

static int browser_http_status_code(const char* response)
{
    if (response == NULL || strncmp(response, "HTTP/", 5) != 0) return 0;
    const char* p = strchr(response, ' ');
    if (p == NULL) return 0;
    while (*p == ' ') p++;
    int code = 0;
    for (int i = 0; i < 3 && *p >= '0' && *p <= '9'; i++, p++)
        code = code * 10 + (*p - '0');
    return code;
}

typedef struct
{
    char host[96];
    char name[48];
    char value[128];
    int  used;
} browser_cookie_t;

static browser_cookie_t browser_cookies[BROWSER_COOKIE_MAX];

static void browser_store_cookie(const char* host, const char* name, const char* value)
{
    if (!host || !name || !name[0]) return;
    int free_idx = -1;
    for (int i = 0; i < BROWSER_COOKIE_MAX; i++)
    {
        if (browser_cookies[i].used &&
            br_eq_ci(browser_cookies[i].host, host) &&
            strcmp(browser_cookies[i].name, name) == 0)
        {
            strncpy(browser_cookies[i].value, value ? value : "", sizeof(browser_cookies[i].value) - 1U);
            browser_cookies[i].value[sizeof(browser_cookies[i].value) - 1U] = '\0';
            return;
        }
        if (!browser_cookies[i].used && free_idx < 0) free_idx = i;
    }
    int slot = (free_idx >= 0) ? free_idx : 0;
    browser_cookies[slot].used = 1;
    strncpy(browser_cookies[slot].host, host, sizeof(browser_cookies[slot].host) - 1U);
    browser_cookies[slot].host[sizeof(browser_cookies[slot].host) - 1U] = '\0';
    strncpy(browser_cookies[slot].name, name, sizeof(browser_cookies[slot].name) - 1U);
    browser_cookies[slot].name[sizeof(browser_cookies[slot].name) - 1U] = '\0';
    strncpy(browser_cookies[slot].value, value ? value : "", sizeof(browser_cookies[slot].value) - 1U);
    browser_cookies[slot].value[sizeof(browser_cookies[slot].value) - 1U] = '\0';
}

static void browser_store_cookies_from_response(const char* host, const char* resp, size_t resp_len)
{
    if (!host || !resp || resp_len == 0) return;
    const char* body = browser_find_http_body((char*)resp, resp_len);
    const char* p = resp;
    while (p < body)
    {
        const char* nl = p;
        while (nl < body && *nl != '\r' && *nl != '\n') nl++;
        if ((size_t)(nl - p) > 12U && br_starts_ci(p, "Set-Cookie:"))
        {
            const char* cv = p + 11;
            while (cv < nl && (*cv == ' ' || *cv == '\t')) cv++;
            const char* eq = cv;
            while (eq < nl && *eq != '=' && *eq != ';') eq++;
            if (eq < nl && *eq == '=')
            {
                char cname[48], cval[128];
                size_t nlen = (size_t)(eq - cv);
                if (nlen >= sizeof(cname)) nlen = sizeof(cname) - 1U;
                memcpy(cname, cv, nlen);
                cname[nlen] = '\0';
                const char* vs = eq + 1;
                const char* ve = vs;
                while (ve < nl && *ve != ';') ve++;
                size_t vlen = (size_t)(ve - vs);
                if (vlen >= sizeof(cval)) vlen = sizeof(cval) - 1U;
                memcpy(cval, vs, vlen);
                cval[vlen] = '\0';
                browser_store_cookie(host, cname, cval);
            }
        }
        p = nl;
        while (p < body && (*p == '\r' || *p == '\n')) p++;
    }
}

static size_t browser_build_cookie_header(const char* host, char* out, size_t out_size)
{
    if (!out || out_size == 0) return 0;
    out[0] = '\0';
    if (!host || !host[0]) return 0;
    size_t used = 0;
    for (int i = 0; i < BROWSER_COOKIE_MAX; i++)
    {
        if (!browser_cookies[i].used || !br_eq_ci(browser_cookies[i].host, host))
            continue;
        size_t need = strlen(browser_cookies[i].name) + 1U + strlen(browser_cookies[i].value) + (used ? 2U : 0U);
        if (used + need + 1U >= out_size) break;
        if (used > 0) { out[used++] = ';'; out[used++] = ' '; }
        int n = snprintf(out + used, out_size - used, "%s=%s",
                         browser_cookies[i].name, browser_cookies[i].value);
        if (n > 0) used += (size_t)n;
    }
    return used;
}

static int browser_worker_fetch_once(const char* url, char* output, size_t output_size,
                                    int* out_https, int* out_status,
                                    char* error, size_t error_size)
{
    if (output == NULL || output_size < 2U) return GOROS_ERR_INVALID;
    output[0] = '\0';
    char host[128], path[160];
    uint16_t port = 443U;
    int use_https = 1;
    if (!br_parse_url(url, &use_https, host, sizeof(host), &port, path, sizeof(path)))
    {
        if (error && error_size) snprintf(error, error_size, "Gecersiz URL.");
        return GOROS_ERR_INVALID;
    }
    if (out_https) *out_https = use_https;

    size_t total = 0;
    if (use_https)
    {
        int got = tls_https_get(host, port, path, output, output_size - 1U);
        if (got <= 0)
        {
            const char* why = tls_get_last_error();
            if (error && error_size)
                snprintf(error, error_size, "HTTPS %s:%u: %s", host, (unsigned)port,
                         (why && why[0]) ? why : "TLS connection failed.");
            return got;
        }
        total = (size_t)got;
        if (total >= output_size) total = output_size - 1U;
    }
    else
    {
        uint32_t ip = 0;
        int rc = tcpip_dns_resolve(host, &ip, 4500U);
        if (rc != GOROS_OK || ip == 0)
        {
            if (error && error_size) snprintf(error, error_size, "DNS lookup failed: %s (code=%d)", host, rc);
            return GOROS_ERR_NOT_FOUND;
        }
        int sock = tcpip_tcp_connect(ip, port, 6000U);
        if (sock < 0)
        {
            if (error && error_size) snprintf(error, error_size, "TCP connection failed: %s (code=%d)", host, sock);
            return sock;
        }
        char cookie_hdr[384];
        size_t clen = browser_build_cookie_header(host, cookie_hdr, sizeof(cookie_hdr));
        char req[1024];
        int req_len;
        if (clen > 0)
        {
            req_len = snprintf(req, sizeof(req),
                "GET %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n"
                "Cookie: %s\r\n"
                "User-Agent: Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0.0.0 Safari/537.36\r\n"
                "Accept-Encoding: identity\r\n\r\n", path, host, cookie_hdr);
        }
        else
        {
            req_len = snprintf(req, sizeof(req),
                "GET %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n"
                "User-Agent: Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0.0.0 Safari/537.36\r\n"
                "Accept-Encoding: identity\r\n\r\n", path, host);
        }
        if (req_len <= 0 || (size_t)req_len >= sizeof(req) ||
            tcpip_tcp_send(sock, req, (uint32_t)req_len) <= 0)
        {
            tcpip_tcp_close(sock);
            if (error && error_size) snprintf(error, error_size, "Failed to send HTTP request.");
            return GOROS_ERR_IO;
        }
        while (total < output_size - 1U)
        {
            uint32_t space = (uint32_t)(output_size - 1U - total);
            if (space > 2048U) space = 2048U;
            int got = tcpip_tcp_recv(sock, output + total, space, 1200U);
            if (got <= 0) break;
            total += (size_t)got;
        }
        tcpip_tcp_close(sock);
    }

    output[total] = '\0';
    browser_store_cookies_from_response(host, output, total);
    total = browser_decode_chunked_http(output, total);
    output[total] = '\0';
    if (out_status) *out_status = browser_http_status_code(output);
    return (int)total;
}

static void browser_worker_fetch_stylesheets(browser_load_job_t* job, const char* html_body)
{
    if (job == NULL || html_body == NULL) return;
    const char* p = html_body;
    int fetched = 0;
    while (*p && fetched < 8 && job->css_bytes < sizeof(job->external_css) - 2U)
    {
        if (*p == '<' && br_starts_ci(p, "<link"))
        {
            const char* gt = strchr(p, '>');
            if (gt == NULL) break;
            char attrs[384];
            size_t n = (size_t)(gt - (p + 5));
            if (n >= sizeof(attrs)) n = sizeof(attrs) - 1U;
            memcpy(attrs, p + 5, n);
            attrs[n] = '\0';
            char rel[64], as_attr[32], href[BROWSER_URL_MAX];
            rel[0] = as_attr[0] = href[0] = '\0';
            (void)br_get_attr(attrs, "rel", rel, sizeof(rel));
            (void)br_get_attr(attrs, "as", as_attr, sizeof(as_attr));
            (void)br_get_attr(attrs, "href", href, sizeof(href));
            if (href[0] && (br_contains_ci(rel, "stylesheet") ||
                            (br_contains_ci(rel, "preload") && br_eq_ci(as_attr, "style"))))
            {
                char absolute[BROWSER_URL_MAX];
                br_resolve_url(job->final_url, href, absolute, sizeof(absolute));
                int css_https = 1, css_status = 0;
                char css_error[96];
                int got = browser_worker_fetch_once(absolute, job->css_response,
                    sizeof(job->css_response), &css_https, &css_status,
                    css_error, sizeof(css_error));
                fetched++;
                if (got > 0 && (css_status == 0 || (css_status >= 200 && css_status < 400)))
                {
                    size_t css_len = (size_t)got;
                    char* body = browser_find_http_body(job->css_response, css_len);
                    size_t offset = (size_t)(body - job->css_response);
                    if (offset <= css_len)
                    {
                        size_t body_len = css_len - offset;
                        size_t room = sizeof(job->external_css) - 1U - job->css_bytes;
                        if (body_len > room) body_len = room;
                        memcpy(job->external_css + job->css_bytes, body, body_len);
                        job->css_bytes += (uint32_t)body_len;
                        if (job->css_bytes < sizeof(job->external_css) - 1U)
                            job->external_css[job->css_bytes++] = '\n';
                    }
                }
            }
            p = gt + 1;
        }
        else p++;
    }
    job->external_css[job->css_bytes] = '\0';
}

static void browser_worker_fetch_images(browser_load_job_t* job, const char* html_body)
{
    if (job == NULL || html_body == NULL) return;
    const size_t scratch_size = 65536U;
    char* scratch = (char*)kmalloc(scratch_size);
    if (scratch == NULL) return;

    const char* p = html_body;
    while (*p && job->img_count < BE_JOB_MAX_IMAGES && !job->orphaned)
    {
        if (*p == '<' && br_starts_ci(p, "<img"))
        {
            const char* gt = strchr(p, '>');
            if (gt == NULL) break;
            char attrs[512];
            size_t n = (size_t)(gt - (p + 4));
            if (n >= sizeof(attrs)) n = sizeof(attrs) - 1U;
            memcpy(attrs, p + 4, n);
            attrs[n] = '\0';

            char src[BROWSER_URL_MAX];
            src[0] = '\0';
            (void)br_get_attr(attrs, "src", src, sizeof(src));
            if (src[0] != '\0' && !br_starts_ci(src, "data:"))
            {
                char fetch_url[BROWSER_URL_MAX];
                br_resolve_url(job->final_url, src, fetch_url, sizeof(fetch_url));

                int got = 0, status = 0, img_https = 1;
                char img_err[96];
                for (int depth = 0; depth < 3 && !job->orphaned; depth++)
                {
                    got = browser_worker_fetch_once(fetch_url, scratch, scratch_size,
                                                    &img_https, &status, img_err, sizeof(img_err));
                    if (got <= 0) break;
                    if (status == 301 || status == 302 || status == 303 ||
                        status == 307 || status == 308)
                    {
                        char* hdr_body = browser_find_http_body(scratch, (size_t)got);
                        char loc[BROWSER_URL_MAX];
                        if (browser_extract_redirect(scratch, hdr_body, loc, sizeof(loc)))
                        {
                            char next_url[BROWSER_URL_MAX];
                            br_resolve_url(fetch_url, loc, next_url, sizeof(next_url));
                            strncpy(fetch_url, next_url, sizeof(fetch_url) - 1U);
                            fetch_url[sizeof(fetch_url) - 1U] = '\0';
                            continue;
                        }
                    }
                    break;
                }

                if (got > 0 && (status == 0 || (status >= 200 && status < 300)))
                {
                    char* body = browser_find_http_body(scratch, (size_t)got);
                    size_t offset = (size_t)(body - scratch);
                    if (offset < (size_t)got)
                    {
                        size_t blen = (size_t)got - offset;
                        uint8_t* copy = (uint8_t*)kmalloc(blen);
                        if (copy != NULL)
                        {
                            memcpy(copy, body, blen);
                            int slot = job->img_count++;
                            strncpy(job->images[slot].src, src, sizeof(job->images[slot].src) - 1U);
                            job->images[slot].src[sizeof(job->images[slot].src) - 1U] = '\0';
                            job->images[slot].data = copy;
                            job->images[slot].len = (uint32_t)blen;
                        }
                    }
                }
            }
            p = gt + 1;
        }
        else p++;
    }

    kfree(scratch);
}

static void browser_worker_fetch_scripts(browser_load_job_t* job, const char* html_body)
{
    if (job == NULL || html_body == NULL) return;
    const size_t scratch_size = 65536U;
    char* scratch = (char*)kmalloc(scratch_size);
    if (scratch == NULL) return;

    const char* p = html_body;
    while (*p && job->script_count < BE_JOB_MAX_SCRIPTS && !job->orphaned)
    {
        if (*p == '<' && br_starts_ci(p, "<script"))
        {
            const char* gt = strchr(p, '>');
            if (gt == NULL) break;
            char attrs[512];
            size_t n = (size_t)(gt - (p + 7));
            if (n >= sizeof(attrs)) n = sizeof(attrs) - 1U;
            memcpy(attrs, p + 7, n);
            attrs[n] = '\0';

            char src[BROWSER_URL_MAX];
            src[0] = '\0';
            (void)br_get_attr(attrs, "src", src, sizeof(src));
            if (src[0] != '\0' && !br_starts_ci(src, "data:"))
            {
                char fetch_url[BROWSER_URL_MAX];
                br_resolve_url(job->final_url, src, fetch_url, sizeof(fetch_url));

                int got = 0, status = 0, js_https = 1;
                char js_err[96];
                for (int depth = 0; depth < 3 && !job->orphaned; depth++)
                {
                    got = browser_worker_fetch_once(fetch_url, scratch, scratch_size,
                                                    &js_https, &status, js_err, sizeof(js_err));
                    if (got <= 0) break;
                    if (status == 301 || status == 302 || status == 303 ||
                        status == 307 || status == 308)
                    {
                        char* hdr_body = browser_find_http_body(scratch, (size_t)got);
                        char loc[BROWSER_URL_MAX];
                        if (browser_extract_redirect(scratch, hdr_body, loc, sizeof(loc)))
                        {
                            char next_url[BROWSER_URL_MAX];
                            br_resolve_url(fetch_url, loc, next_url, sizeof(next_url));
                            strncpy(fetch_url, next_url, sizeof(fetch_url) - 1U);
                            fetch_url[sizeof(fetch_url) - 1U] = '\0';
                            continue;
                        }
                    }
                    break;
                }

                if (got > 0 && (status == 0 || (status >= 200 && status < 300)))
                {
                    char* body = browser_find_http_body(scratch, (size_t)got);
                    size_t offset = (size_t)(body - scratch);
                    if (offset < (size_t)got &&
                        !((unsigned char)body[0] == 0x1FU && (unsigned char)body[1] == 0x8BU))
                    {
                        size_t blen = (size_t)got - offset;
                        char* copy = (char*)kmalloc(blen + 1U);
                        if (copy != NULL)
                        {
                            memcpy(copy, body, blen);
                            copy[blen] = '\0';
                            int slot = job->script_count++;
                            strncpy(job->scripts[slot].src, src, sizeof(job->scripts[slot].src) - 1U);
                            job->scripts[slot].src[sizeof(job->scripts[slot].src) - 1U] = '\0';
                            job->scripts[slot].data = copy;
                            job->scripts[slot].len = (uint32_t)blen;
                        }
                    }
                }
            }
            p = gt + 1;
        }
        else p++;
    }

    kfree(scratch);
}

static void browser_load_worker(void* argument)
{
    browser_load_job_t* job = (browser_load_job_t*)argument;
    if (job == NULL) return;

    job->result = 0;
    for (int depth = 0; depth <= 6; depth++)
    {
        if (job->orphaned) break;
        int got_https = 1, status = 0;
        int got = browser_worker_fetch_once(job->url, job->response,
            sizeof(job->response), &got_https, &status,
            job->error, sizeof(job->error));
        if (got <= 0) break;
        job->raw_bytes = (uint32_t)got;
        job->http_status = status;
        job->is_https = got_https;

        char* body = browser_find_http_body(job->response, job->raw_bytes);
        if ((status == 301 || status == 302 || status == 303 ||
             status == 307 || status == 308) && depth < 6)
        {
            char location[BROWSER_URL_MAX];
            if (browser_extract_redirect(job->response, body, location, sizeof(location)))
            {
                char redirected[BROWSER_URL_MAX];
                br_resolve_url(job->url, location, redirected, sizeof(redirected));
                strncpy(job->url, redirected, sizeof(job->url) - 1U);
                job->url[sizeof(job->url) - 1U] = '\0';
                continue;
            }
        }
        if ((unsigned char)body[0] == 0x1FU && (unsigned char)body[1] == 0x8BU)
        {
            snprintf(job->error, sizeof(job->error),
                     "Sunucu gzip sikistirmali yanit gonderdi (Accept-Encoding: identity yoksayildi).");
            break;
        }
        strncpy(job->final_url, job->url, sizeof(job->final_url) - 1U);
        job->final_url[sizeof(job->final_url) - 1U] = '\0';
        job->result = 1;
        browser_worker_fetch_stylesheets(job, body);
        browser_worker_fetch_images(job, body);
        browser_worker_fetch_scripts(job, body);
        break;
    }
    if (job->result == 0 && job->error[0] == '\0')
        snprintf(job->error, sizeof(job->error), "Server did not respond or request was canceled.");

    uint64_t flags = read_rflags();
    cli();
    browser_network_busy = 0;
    if (job->orphaned)
    {
        if (flags & (1ULL << 9)) sti();
        for (int ii = 0; ii < job->img_count; ii++)
        {
            if (job->images[ii].data != NULL) kfree(job->images[ii].data);
        }
        for (int si = 0; si < job->script_count; si++)
        {
            if (job->scripts[si].data != NULL) kfree(job->scripts[si].data);
        }
        kfree(job);
        return;
    }
    __asm__ volatile("" ::: "memory");
    job->done = 1;
    if (flags & (1ULL << 9)) sti();
    compositor_invalidate();
}


static void browser_render_error_html(browser_state_t* st, const char* heading,
                                      const char* detail, const char* alt_url)
{
    char html[1024];
    if (alt_url != NULL && alt_url[0] != '\0')
    {
        snprintf(html, sizeof(html),
                 "<html><head><title>Connection Error</title></head><body>"
                 "<div style=\"background:#fef2f2;border:1px solid #fca5a5;padding:10px;\">"
                 "<h2 style=\"color:#b91c1c;\">%s</h2>"
                 "<p>%s</p>"
                 "</div><br>"
                 "<p><a href=\"%s\">HTTP ile tekrar dene: %s</a></p>"
                 "</body></html>",
                 heading, detail, alt_url, alt_url);
    }
    else
    {
        snprintf(html, sizeof(html),
                 "<html><head><title>Connection Error</title></head><body>"
                 "<div style=\"background:#fef2f2;border:1px solid #fca5a5;padding:10px;\">"
                 "<h2 style=\"color:#b91c1c;\">%s</h2>"
                 "<p>%s</p>"
                 "</div></body></html>",
                 heading, detail);
    }
    br_build_layout(st, html, (st->last_view_w > 100) ? st->last_view_w : 820, NULL);
}

/* ==================== Dosya Indirme (Downloads) ==================== */

static const char* browser_downloads_dir(void)
{
    if (vfs_lookup("/C/Users/GOROS/Downloads") != NULL)
        return "/C/Users/GOROS/Downloads";
    if (vfs_lookup("/C/Users/GOROS") != NULL)
    {
        if (vfs_create("/C/Users/GOROS/Downloads", VFS_TYPE_DIRECTORY) == GOROS_OK)
            return "/C/Users/GOROS/Downloads";
    }
    if (vfs_lookup("/Home/Downloads") == NULL)
        (void)vfs_create("/Home/Downloads", VFS_TYPE_DIRECTORY);
    return "/Home/Downloads";
}

static void browser_sanitize_filename(const char* src, char* out, size_t out_size)
{
    size_t w = 0;
    for (size_t i = 0; src[i] != '\0' && w + 1 < out_size; i++)
    {
        uint8_t c = (uint8_t)src[i];
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' ||
            c == '"' || c == '<' || c == '>' || c == '|' || c < 32 || c > 126)
            out[w++] = '_';
        else
            out[w++] = (char)c;
    }
    while (w > 0 && (out[w - 1] == ' ' || out[w - 1] == '.')) w--;
    out[w] = '\0';
}

static void browser_extract_filename(const char* url, const char* headers, const char* body,
                                     char* out, size_t out_size)
{
    char raw_name[64];
    raw_name[0] = '\0';

    /* 1) Content-Disposition: ... filename=... */
    const char* p = headers;
    while (p != NULL && p < body && *p != '\0')
    {
        if (br_starts_ci(p, "content-disposition:"))
        {
            const char* fn = p + 20;
            while (fn < body && *fn != '\r' && *fn != '\n')
            {
                if (br_starts_ci(fn, "filename="))
                {
                    fn += 9;
                    if (*fn == '"' || *fn == '\'') fn++;
                    size_t i = 0;
                    while (fn < body && *fn != '"' && *fn != '\'' && *fn != ';' &&
                           *fn != '\r' && *fn != '\n' && i + 1 < sizeof(raw_name))
                        raw_name[i++] = *fn++;
                    raw_name[i] = '\0';
                    break;
                }
                fn++;
            }
            break;
        }
        while (p < body && *p != '\n' && *p != '\0') p++;
        if (*p == '\n') p++;
    }

    /* 2) URL path basename */
    if (raw_name[0] == '\0' && url != NULL)
    {
        const char* path = strstr(url, "://");
        path = (path != NULL) ? strchr(path + 3, '/') : strchr(url, '/');
        if (path != NULL)
        {
            const char* end = strchr(path, '?');
            if (end == NULL) end = strchr(path, '#');
            if (end == NULL) end = path + strlen(path);
            const char* last_slash = end;
            while (last_slash > path && *(last_slash - 1) != '/') last_slash--;
            size_t len = (size_t)(end - last_slash);
            if (len > 0 && len < sizeof(raw_name))
            {
                memcpy(raw_name, last_slash, len);
                raw_name[len] = '\0';
            }
        }
    }

    if (raw_name[0] == '\0')
        strncpy(raw_name, "page.html", sizeof(raw_name) - 1);

    browser_sanitize_filename(raw_name, out, out_size);
    if (out[0] == '\0')
        strncpy(out, "downloaded_file.bin", out_size - 1);
    out[out_size - 1] = '\0';
}

static int browser_url_has_dl_ext(const char* url)
{
    if (url == NULL) return 0;
    const char* q = strchr(url, '?');
    size_t len = (q != NULL) ? (size_t)(q - url) : strlen(url);
    static const char* const exts[] = {
        ".zip", ".txt", ".bin", ".elf", ".exe", ".pdf",
        ".png", ".jpg", ".jpeg", ".gif", ".bmp",
        ".wav", ".mp3", ".json", ".csv", ".tar", ".gz", ".iso"
    };
    for (size_t i = 0; i < GOROS_ARRAY_SIZE(exts); i++)
    {
        size_t el = strlen(exts[i]);
        if (len >= el)
        {
            const char* tail = url + (len - el);
            int match = 1;
            for (size_t k = 0; k < el; k++)
            {
                if (br_tolower((uint8_t)tail[k]) != exts[i][k]) { match = 0; break; }
            }
            if (match) return 1;
        }
    }
    return 0;
}

static int browser_should_download(const char* url, const char* headers, const char* body)
{
    if (browser_url_has_dl_ext(url)) return 1;

    const char* p = headers;
    while (p != NULL && p < body && *p != '\0')
    {
        if (br_starts_ci(p, "content-disposition:") && br_contains_ci(p, "attachment"))
            return 1;
        if (br_starts_ci(p, "content-type:"))
        {
            const char* v = p + 13;
            while (v < body && (*v == ' ' || *v == '\t')) v++;
            if (br_starts_ci(v, "application/octet-stream") ||
                br_starts_ci(v, "application/zip") ||
                br_starts_ci(v, "application/pdf") ||
                br_starts_ci(v, "application/x-") ||
                br_starts_ci(v, "image/") ||
                br_starts_ci(v, "audio/") ||
                br_starts_ci(v, "video/"))
                return 1;
        }
        while (p < body && *p != '\n' && *p != '\0') p++;
        if (*p == '\n') p++;
    }
    return 0;
}

static int browser_save_download(browser_state_t* st, const char* filename,
                                 const char* data, size_t len)
{
    const char* dir = browser_downloads_dir();
    char final_name[64];
    char full_path[VFS_PATH_MAX];
    strncpy(final_name, filename, sizeof(final_name) - 1);
    final_name[sizeof(final_name) - 1] = '\0';
    snprintf(full_path, sizeof(full_path), "%s/%s", dir, final_name);

    /* Ayni isimde dosya varsa _1, _2 ... ekle */
    if (vfs_lookup(full_path) != NULL)
    {
        char base[48], ext[16];
        const char* dot = strrchr(filename, '.');
        if (dot != NULL && dot != filename && strlen(dot) < sizeof(ext))
        {
            size_t bl = (size_t)(dot - filename);
            if (bl >= sizeof(base)) bl = sizeof(base) - 1;
            memcpy(base, filename, bl);
            base[bl] = '\0';
            strncpy(ext, dot, sizeof(ext) - 1);
            ext[sizeof(ext) - 1] = '\0';
        }
        else
        {
            strncpy(base, filename, sizeof(base) - 1);
            base[sizeof(base) - 1] = '\0';
            ext[0] = '\0';
        }
        for (int n = 1; n < 100; n++)
        {
            snprintf(final_name, sizeof(final_name), "%s_%d%s", base, n, ext);
            snprintf(full_path, sizeof(full_path), "%s/%s", dir, final_name);
            if (vfs_lookup(full_path) == NULL) break;
        }
    }

    if (vfs_create(full_path, VFS_TYPE_FILE) != GOROS_OK)
    {
        snprintf(st->status, sizeof(st->status), "Download error: could not create file (%s)", full_path);
        return -1;
    }
    vfs_node_t* node = vfs_lookup(full_path);
    if (node == NULL)
    {
        snprintf(st->status, sizeof(st->status), "Download error: file not found.");
        return -1;
    }

    size_t written = 0;
    while (written < len)
    {
        size_t chunk = len - written;
        if (chunk > 4096U) chunk = 4096U;
        int w = vfs_write(node, data + written, (uint32_t)chunk, (uint32_t)written);
        if (w <= 0)
        {
            snprintf(st->status, sizeof(st->status), "Download write error (%u/%u B)", (unsigned)written, (unsigned)len);
            return -1;
        }
        written += (size_t)w;
    }

    snprintf(st->status, sizeof(st->status), "Downloaded: %s (%u bytes)", full_path, (unsigned)written);

    char card[1024];
    snprintf(card, sizeof(card),
             "<html><head><title>Download Complete</title></head><body>"
             "<div style=\"background:#ecfdf5;border:1px solid #6ee7b7;padding:10px;\">"
             "<h2 style=\"color:#065f46;\">File Downloaded</h2>"
             "<p><b>File:</b> %s</p>"
             "<p><b>Path:</b> %s</p>"
             "<p><b>Size:</b> %u bytes</p>"
             "</div><br>"
             "<p>You can find this file in your Downloads folder.</p>"
             "<p><a href=\"%s\">Back to Home</a></p>"
             "</body></html>",
             final_name, full_path, (unsigned)written, BROWSER_HOME_URL);
    br_build_layout(st, card, (st->last_view_w > 120) ? st->last_view_w : 820, NULL);
    return 0;
}

static void browser_download_current(browser_state_t* st)
{
    if (st == NULL || st->raw_bytes == 0)
    {
        if (st != NULL) snprintf(st->status, sizeof(st->status), "No content to download. Open a page first.");
        return;
    }
    const char* body = st->raw;
    for (const char* p = st->raw; (size_t)(p - st->raw) < st->raw_bytes; p++)
    {
        if (p[0] == '\r' && p[1] == '\n' && p[2] == '\r' && p[3] == '\n') { body = p + 4; break; }
        if (p[0] == '\n' && p[1] == '\n') { body = p + 2; break; }
    }
    size_t hdr_len = (size_t)(body - st->raw);
    size_t body_len = (st->raw_bytes > hdr_len) ? (st->raw_bytes - hdr_len) : 0;
    char fname[64];
    browser_extract_filename(st->url, st->raw, body, fname, sizeof(fname));
    (void)browser_save_download(st, fname, body, body_len);
}

static void browser_normalize_omnibox(char* url, size_t url_size)
{
    if (url == NULL || url_size < 32U) return;

    const char* s = br_skip_ws(url);
    char trimmed[BROWSER_URL_MAX];
    strncpy(trimmed, s, sizeof(trimmed) - 1U);
    trimmed[sizeof(trimmed) - 1U] = '\0';
    size_t len = strlen(trimmed);
    while (len > 0 && (trimmed[len - 1] == ' ' || trimmed[len - 1] == '\t' ||
                       trimmed[len - 1] == '\r' || trimmed[len - 1] == '\n'))
        trimmed[--len] = '\0';
    if (len == 0) return;

    /* Zaten http:// veya https:// ile basliyorsa yalnizca google.com -> www.google.com normalize et */
    if (br_starts_ci(trimmed, "http://") || br_starts_ci(trimmed, "https://"))
    {
        if (br_starts_ci(trimmed, "https://google.com/") || strcmp(trimmed, "https://google.com") == 0)
        {
            const char* rest = trimmed + 18;
            snprintf(url, url_size, "https://www.google.com%s", rest[0] ? rest : "/");
        }
        else if (br_starts_ci(trimmed, "http://google.com/") || strcmp(trimmed, "http://google.com") == 0)
        {
            const char* rest = trimmed + 17;
            snprintf(url, url_size, "https://www.google.com%s", rest[0] ? rest : "/");
        }
        else
        {
            strncpy(url, trimmed, url_size - 1U);
            url[url_size - 1U] = '\0';
        }
        return;
    }

    int has_dot = (strchr(trimmed, '.') != NULL);
    int has_space = (strchr(trimmed, ' ') != NULL);
    int is_local = (br_starts_ci(trimmed, "localhost") || br_starts_ci(trimmed, "127.0.0.1"));

    /* Bosluk varsa veya hic nokta (.com vb.) yoksa dogrudan arama motoruna yonlendir */
    if ((!has_dot && !is_local) || has_space)
    {
        static const char hex[] = "0123456789ABCDEF";
        char enc[BROWSER_URL_MAX];
        size_t pos = 0;
        for (size_t i = 0; trimmed[i] != '\0' && pos + 4U < sizeof(enc); i++)
        {
            unsigned char c = (unsigned char)trimmed[i];
            int safe = ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~');
            if (safe) enc[pos++] = (char)c;
            else if (c == ' ') enc[pos++] = '+';
            else
            {
                enc[pos++] = '%';
                enc[pos++] = hex[(c >> 4) & 0x0FU];
                enc[pos++] = hex[c & 0x0FU];
            }
        }
        enc[pos] = '\0';
        snprintf(url, url_size, "https://www.google.com/search?q=%s", enc);
        return;
    }

    /* Domain girildi: google.com ise www.google.com yap ve https:// ekle */
    if (br_starts_ci(trimmed, "google.com/") || strcmp(trimmed, "google.com") == 0)
    {
        const char* rest = trimmed + 10;
        snprintf(url, url_size, "https://www.google.com%s", rest[0] ? rest : "/");
    }
    else if (is_local)
    {
        snprintf(url, url_size, "http://%s", trimmed);
    }
    else
    {
        snprintf(url, url_size, "https://%s", trimmed);
    }
}

static void browser_navigate_ex(browser_state_t* st, int record_history, int redirect_depth)
{
    GOROS_UNUSED(redirect_depth);
    if (st == NULL) return;

    browser_normalize_omnibox(st->url, sizeof(st->url));

    st->scroll_y = 0;
    st->http_status = 0;
    st->title[0] = '\0';
    st->select_all = 0;
    st->raw_bytes = 0;

    const net_device_t* dev = net_get_device();
    if (dev == NULL || !dev->present || !dev->link_up)
    {
        snprintf(st->status, sizeof(st->status), "No network connection.");
        browser_render_error_html(st, "No internet connection",
            "Check your network connection and click Refresh.", NULL);
        return;
    }

    char host[128], path[160];
    uint16_t port = 443U;
    int use_https = 1;
    if (!br_parse_url(st->url, &use_https, host, sizeof(host), &port, path, sizeof(path)))
    {
        snprintf(st->status, sizeof(st->status), "Gecersiz URL.");
        browser_render_error_html(st, "Gecersiz URL",
            "Enter a valid URL starting with http:// or https://.", NULL);
        return;
    }

    /* Önceki istek pencere kapatilmadan degistirildiyse artik sahipsizdir. */
    if (st->load_job != NULL)
    {
        browser_load_job_t* old = st->load_job;
        st->load_job = NULL;
        uint64_t flags = read_rflags();
        cli();
        if (old->done)
        {
            if (flags & (1ULL << 9)) sti();
            kfree(old);
        }
        else
        {
            old->orphaned = 1;
            if (flags & (1ULL << 9)) sti();
        }
    }

    if (record_history) browser_history_push(st, st->url);
    st->is_https = use_https;
    st->cursor_pos = (int)strlen(st->url);

    uint64_t flags = read_rflags();
    cli();
    if (browser_network_busy)
    {
        if (flags & (1ULL << 9)) sti();
        snprintf(st->status, sizeof(st->status), "Previous network request is still finishing; try again shortly.");
        compositor_invalidate();
        return;
    }
    browser_network_busy = 1;
    if (flags & (1ULL << 9)) sti();

    browser_load_job_t* job = (browser_load_job_t*)kcalloc(1, sizeof(*job));
    if (job == NULL)
    {
        browser_network_busy = 0;
        snprintf(st->status, sizeof(st->status), "Out of memory: could not start page request.");
        browser_render_error_html(st, "Bellek Yetersiz", st->status, NULL);
        return;
    }
    strncpy(job->url, st->url, sizeof(job->url) - 1U);
    strncpy(job->final_url, st->url, sizeof(job->final_url) - 1U);
    st->load_job = job;
    snprintf(st->status, sizeof(st->status), "Connecting via %s in background: %s",
             use_https ? "HTTPS/TLS" : "HTTP", host);

    int tid = thread_create(0, "browser-net", browser_load_worker, job, 2);
    if (tid < 0)
    {
        st->load_job = NULL;
        browser_network_busy = 0;
        kfree(job);
        snprintf(st->status, sizeof(st->status), "Ag gorevi baslatilamadi (kod=%d).", tid);
        browser_render_error_html(st, "Failed to Start Browser Thread", st->status, NULL);
    }
    compositor_invalidate();
}

static void browser_complete_load(browser_state_t* st)
{
    if (st == NULL || st->load_job == NULL) return;
    browser_load_job_t* job = st->load_job;
    if (!job->done) return;
    __asm__ volatile("" ::: "memory");
    st->load_job = NULL;

    if (job->result <= 0 || job->raw_bytes == 0)
    {
        snprintf(st->status, sizeof(st->status), "Failed to load page: %.110s", job->error);
        char alt_url[BROWSER_URL_MAX];
        alt_url[0] = '\0';
        if (st->is_https)
        {
            char host[128], path[160]; uint16_t port; int https;
            if (br_parse_url(st->url, &https, host, sizeof(host), &port, path, sizeof(path)))
                snprintf(alt_url, sizeof(alt_url), "http://%s%s", host, path);
        }
        browser_render_error_html(st, "Page Load Failed", job->error[0] ? job->error : "Unknown network error.",
                                  alt_url[0] ? alt_url : NULL);
        kfree(job);
        return;
    }

    memcpy(st->raw, job->response, job->raw_bytes);
    st->raw[job->raw_bytes] = '\0';
    st->raw_bytes = job->raw_bytes;
    st->http_status = job->http_status;
    st->is_https = job->is_https;
    if (job->final_url[0] != '\0' && strcmp(st->url, job->final_url) != 0)
    {
        strncpy(st->url, job->final_url, sizeof(st->url) - 1U);
        st->url[sizeof(st->url) - 1U] = '\0';
        browser_history_push(st, st->url);
    }
    st->cursor_pos = (int)strlen(st->url);

    char* body = browser_find_http_body(st->raw, st->raw_bytes);
    if (browser_should_download(st->url, st->raw, body))
    {
        size_t hdr_len = (size_t)(body - st->raw);
        size_t body_len = (st->raw_bytes > hdr_len) ? (st->raw_bytes - hdr_len) : 0;
        char filename[64];
        browser_extract_filename(st->url, st->raw, body, filename, sizeof(filename));
        (void)browser_save_download(st, filename, body, body_len);
        kfree(job);
        return;
    }

    char host_c[128], path_c[160]; uint16_t port_c = 80; int https_c = 0;
    if (br_parse_url(st->url, &https_c, host_c, sizeof(host_c), &port_c, path_c, sizeof(path_c)))
        ns_cookie_parse_headers(host_c, st->raw, body);

    size_t hdr_len = (size_t)(body - st->raw);
    size_t body_len = (st->raw_bytes > hdr_len) ? (st->raw_bytes - hdr_len) : 0;
    ns_mime_type_t mime = ns_mimesniff(st->raw, body, body_len);

    int32_t vw = (st->last_view_w > 120) ? st->last_view_w : 820;
    if (mime == NS_MIME_TEXT || mime == NS_MIME_JSON)
    {
        st->use_engine = 0;
        ns_render_plain_text(st, body, body_len, mime == NS_MIME_JSON ? "JSON" : "TEXT", vw);
    }
    else
    {
        /* HTML govdesindeki olasi 0x00 (null) baytlarini boslukla degistir ki
         * ayrıştırıcı tum body_len boyunca kesilmeden okuyabilsin. */
        for (size_t bi = 0; bi < body_len; bi++)
        {
            if (body[bi] == '\0')
                body[bi] = ' ';
        }
        body[body_len] = '\0';
        br_build_layout(st, body, vw, job->external_css);
        if (st->use_engine && st->engine != NULL)
        {
            int added_js = 0;
            for (int si = 0; si < job->script_count; si++)
            {
                if (job->scripts[si].data != NULL && job->scripts[si].len > 0)
                {
                    if (be_add_external_script(st->engine, job->scripts[si].data,
                                               job->scripts[si].len) == 0)
                        added_js++;
                }
            }
            if (added_js > 0 && st->engine->js_enabled)
            {
                be_js_run_all(st->engine);
                be_build_render_tree(st->engine);
                be_layout(st->engine, vw);
                st->page_bg = st->engine->page_bg;
                st->content_height = st->engine->content_height;
                st->link_count = st->engine->link_count;
            }
            for (int ii = 0; ii < job->img_count; ii++)
            {
                if (job->images[ii].data != NULL && job->images[ii].len > 0)
                {
                    (void)be_register_image(st->engine, job->images[ii].src,
                                            job->images[ii].data, job->images[ii].len);
                }
            }
        }
    }

    for (int ii = 0; ii < job->img_count; ii++)
    {
        if (job->images[ii].data != NULL)
        {
            kfree(job->images[ii].data);
            job->images[ii].data = NULL;
        }
    }
    for (int si = 0; si < job->script_count; si++)
    {
        if (job->scripts[si].data != NULL)
        {
            kfree(job->scripts[si].data);
            job->scripts[si].data = NULL;
        }
    }

    ns_urldb_record(st->url, st->title, st->http_status);
    st->search_match_idx = 0;
    ns_textsearch_recount(st);

    const char* proto = st->is_https ? "HTTPS" : "HTTP";
    if (st->use_engine && st->engine != NULL)
        snprintf(st->status, sizeof(st->status), "%s %d | DOM:%d CSS:%d RT:%d IMG:%d | %d links",
                 proto, st->http_status, (int)st->engine->dom_count,
                 (int)st->engine->css_rule_count, (int)st->engine->render_count,
                 (int)st->engine->image_count, st->link_count);
    else if (st->title[0] != '\0')
        snprintf(st->status, sizeof(st->status), "%s %d | %s | %u B | %d links | %d cookies",
                 proto, st->http_status, st->title, (unsigned)st->raw_bytes, st->link_count, ns_cookie_count);
    else
        snprintf(st->status, sizeof(st->status), "%s %d | %u B | %d links | %d cookies",
                 proto, st->http_status, (unsigned)st->raw_bytes, st->link_count, ns_cookie_count);
    kfree(job);
}

static void browser_navigate(browser_state_t* st)
{
    browser_navigate_ex(st, 1, 0);
}

static void browser_toolbar_layout(uint32_t cw, uint32_t* out_url_x, uint32_t* out_url_w,
                                   uint32_t* out_go_x, uint32_t* out_reload_x,
                                   uint32_t* out_dl_x, uint32_t* out_bm_x)
{
    uint32_t ux = 104U;
    uint32_t right_btns = 238U;
    uint32_t uw = (cw > ux + right_btns + 16U) ? (cw - ux - right_btns - 8U) : 120U;
    *out_url_x = ux;
    *out_url_w = uw;
    *out_bm_x = ux + uw + 6U;
    *out_go_x = ux + uw + 36U;
    *out_reload_x = ux + uw + 92U;
    *out_dl_x = ux + uw + 162U;
}

static void browser_draw(gui_window_t* window)
{
    browser_state_t* st = (browser_state_t*)window->user_data;
    if (st == NULL) return;
    browser_complete_load(st);

    int32_t ox = window->x + 2;
    int32_t oy = window->y + GUI_TITLEBAR_HEIGHT + 2;
    uint32_t cw = window->width - 4;
    uint32_t ch = window->height - GUI_TITLEBAR_HEIGHT - 4;

    graphics_fill_rect(ox, oy, cw, ch, 0xFF202124U);

    /* Arac cubugu */
    graphics_fill_rect(ox, oy, cw, 38, 0xFF35363AU);
    graphics_draw_line(ox, oy + 38, ox + (int32_t)cw, oy + 38, 0xFF2B2B2EU);

    uint32_t ux, uw, go_x, rel_x, dl_x, bm_x;
    browser_toolbar_layout(cw, &ux, &uw, &go_x, &rel_x, &dl_x, &bm_x);

    graphics_fill_rect(ox + 6, oy + 7, 26, 24, (st->history_pos > 0) ? 0xFF44464AU : 0xFF2D2E31U);
    graphics_draw_string(ox + 15, oy + 14, "<", (st->history_pos > 0) ? 0xFFE8EAEDU : 0xFF6E7175U, 0, 1);
    graphics_fill_rect(ox + 36, oy + 7, 26, 24, (st->history_pos + 1 < st->history_count) ? 0xFF44464AU : 0xFF2D2E31U);
    graphics_draw_string(ox + 45, oy + 14, ">", (st->history_pos + 1 < st->history_count) ? 0xFFE8EAEDU : 0xFF6E7175U, 0, 1);
    graphics_fill_rect(ox + 66, oy + 7, 32, 24, 0xFF44464AU);
    graphics_draw_string(ox + 70, oy + 14, "Home", 0xFFE8EAEDU, 0, 1);

    graphics_fill_rect(ox + (int32_t)ux, oy + 7, uw, 24, 0xFF202124U);
    graphics_draw_rect(ox + (int32_t)ux, oy + 7, uw, 24,
                       st->url_focused ? 0xFF8AB4F8U : 0xFF5F6368U);

    /* HTTPS kilit gostergesi */
    int32_t url_text_x = ox + (int32_t)ux + 6;
    if (st->is_https)
    {
        graphics_fill_rect(url_text_x, oy + 12, 10, 12, 0xFF16A34AU);
        graphics_draw_string(url_text_x + 2, oy + 14, "S", 0xFFFFFFFFU, 0, 1);
        url_text_x += 14;
    }

    int max_url_chars = (int)((uw > 28) ? (uw - 28) / 6 : 16);
    int ulen = (int)strlen(st->url);
    if (st->cursor_pos < 0) st->cursor_pos = 0;
    if (st->cursor_pos > ulen) st->cursor_pos = ulen;

    int start_idx = 0;
    if (st->cursor_pos >= max_url_chars)
        start_idx = st->cursor_pos - max_url_chars + 1;

    char url_vis[BROWSER_URL_MAX + 2];
    int vlen = 0;
    for (int i = start_idx; i < ulen && vlen < max_url_chars && vlen < (int)sizeof(url_vis) - 1; i++)
        url_vis[vlen++] = st->url[i];
    url_vis[vlen] = '\0';

    if (st->url_focused && st->select_all && vlen > 0)
    {
        uint32_t sel_w = (uint32_t)(vlen * 6 + 4);
        if (sel_w > uw - 24) sel_w = uw - 24;
        graphics_fill_rect(url_text_x - 2, oy + 11, sel_w, 16, 0xFF2B79B5);
        graphics_draw_string(url_text_x, oy + 15, url_vis, 0xFFFFFFFF, 0, 1);
    }
    else
    {
        graphics_draw_string(url_text_x, oy + 15, url_vis, 0xFFE8EAEDU, 0, 1);
        if (st->url_focused)
        {
            int cx = url_text_x + (st->cursor_pos - start_idx) * 6;
            graphics_draw_line(cx, oy + 12, cx, oy + 26, 0xFFE8EAEDU);
        }
    }

    graphics_fill_rect(ox + (int32_t)bm_x, oy + 7, 24, 24, 0xFF44464AU);
    graphics_draw_string(ox + (int32_t)bm_x + 9, oy + 14, ns_urldb_is_bookmarked(st->url) ? "*" : "+", ns_urldb_is_bookmarked(st->url) ? 0xFFFDD663U : 0xFFE8EAEDU, 0, 1);
    graphics_fill_rect(ox + (int32_t)go_x, oy + 7, 50, 24, 0xFF8AB4F8U);
    graphics_draw_string(ox + (int32_t)go_x + 19, oy + 14, "Go", 0xFF202124U, 0, 1);
    graphics_fill_rect(ox + (int32_t)rel_x, oy + 7, 64, 24, 0xFF44464AU);
    graphics_draw_string(ox + (int32_t)rel_x + 11, oy + 14, "Refresh", 0xFFE8EAEDU, 0, 1);
    graphics_fill_rect(ox + (int32_t)dl_x, oy + 7, 64, 24, 0xFF44464AU);
    graphics_draw_string(ox + (int32_t)dl_x + 18, oy + 14, "Save", 0xFFE8EAEDU, 0, 1);

    /* Document viewport */
    int32_t view_x = ox + 8;
    int32_t view_y = oy + 44;
    uint32_t view_w = (cw > 28) ? (cw - 28) : 100;
    uint32_t view_h = (ch > 76) ? (ch - 76) : 60;
    st->last_view_w = (int)view_w;

    graphics_fill_rect(view_x, view_y, view_w, view_h, st->page_bg);
    graphics_draw_rect(view_x, view_y, view_w, view_h, 0xFFCBD8E4U);

    int32_t vp_top = view_y + 2;
    int32_t vp_bot = view_y + (int32_t)view_h - 2;
    int32_t vp_left = view_x + 2;
    int32_t vp_right = view_x + (int32_t)view_w - 2;

    /* Clamp scroll */
    int max_scroll = st->content_height - (int)view_h;
    if (max_scroll < 0) max_scroll = 0;
    if (st->scroll_y > max_scroll) st->scroll_y = max_scroll;
    if (st->scroll_y < 0) st->scroll_y = 0;

    /* Asama 5: Boyama / Rasterization (Render Tree -> Framebuffer) */
    if (st->use_engine && st->engine != NULL && st->engine->render_root >= 0)
    {
        be_paint(st->engine, view_x, view_y, view_w, view_h, st->scroll_y,
                 st->search_active ? st->search_query : NULL);
    }
    else
    /* Draw display list (Boxes/Lines first, then Text/Bullets) */
    for (int pass = 0; pass < 2; pass++)
    {
        for (int i = 0; i < st->cmd_count; i++)
        {
            const render_cmd_t* c = &st->cmds[i];
            int32_t dx = view_x + c->x;
            int32_t dy = view_y + c->y - st->scroll_y;

            if (pass == 0)
            {
                if (c->type == RCMD_BOX)
                {
                    if (dy + c->h < vp_top || dy > vp_bot) continue;
                    int32_t cy1 = (dy < vp_top) ? vp_top : dy;
                    int32_t cy2 = (dy + c->h > vp_bot) ? vp_bot : (dy + c->h);
                    int32_t cw_b = c->w;
                    if (dx + cw_b > vp_right) cw_b = vp_right - dx;
                    if (cy2 > cy1 && cw_b > 0)
                    {
                        if (c->color != 0U)
                            graphics_fill_rect(dx, cy1, (uint32_t)cw_b, (uint32_t)(cy2 - cy1), c->color);
                        if (c->border_col != 0U)
                            graphics_draw_rect(dx, cy1, (uint32_t)cw_b, (uint32_t)(cy2 - cy1), c->border_col);
                    }
                }
                else if (c->type == RCMD_LINE)
                {
                    if (dy < vp_top || dy > vp_bot) continue;
                    int32_t x2 = dx + c->w;
                    if (x2 > vp_right) x2 = vp_right;
                    if (x2 > dx)
                        graphics_draw_line(dx, dy, x2, dy, c->color);
                }
            }
            else
            {
                if (c->type == RCMD_TEXT)
                {
                    if (dy + c->h < vp_top || dy > vp_bot - 6) continue;
                    if (dx < vp_left || dx > vp_right - 4) continue;
                    const char* txt = st->text_pool + c->text_off;
                    int is_hit = (st->search_active && st->search_query[0] != '\0' && br_contains_ci(txt, st->search_query));
                    if (is_hit)
                    {
                        int32_t bw = c->w + 4;
                        if (dx + bw > vp_right) bw = vp_right - dx;
                        if (bw > 0)
                            ns_plot.rect(dx - 2, dy - 1, (uint32_t)bw, (uint32_t)(c->h - 1), 0xFFFEF08AU, 0xFFCA8A04U);
                    }
                    else if (c->bg_color != 0U)
                    {
                        int32_t bw = c->w + 4;
                        if (dx + bw > vp_right) bw = vp_right - dx;
                        if (bw > 0)
                            ns_plot.rect(dx - 2, dy - 1, (uint32_t)bw, (uint32_t)(c->h - 1), c->bg_color, 0U);
                    }
                    ns_plot.text(dx, dy, txt, is_hit ? 0xFF0F172AU : c->color, c->scale, c->bold);
                    if (c->underline || c->strike)
                    {
                        int32_t ul_x2 = dx + c->w;
                        if (ul_x2 > vp_right) ul_x2 = vp_right;
                        if (ul_x2 > dx)
                        {
                            if (c->underline)
                            {
                                int32_t ul_y = dy + (c->scale >= 3 ? 25 : c->scale == 2 ? 17 : 9);
                                if (ul_y < vp_bot) graphics_draw_line(dx, ul_y, ul_x2, ul_y, c->color);
                            }
                            if (c->strike)
                            {
                                int32_t st_y = dy + c->h / 2;
                                if (st_y >= vp_top && st_y < vp_bot) graphics_draw_line(dx, st_y, ul_x2, st_y, c->color);
                            }
                        }
                    }
                }
                else if (c->type == RCMD_BULLET)
                {
                    if (dy < vp_top || dy + 6 > vp_bot) continue;
                    if (c->link_idx > 0)
                    {
                        char nb[12];
                        snprintf(nb, sizeof(nb), "%d.", c->link_idx);
                        graphics_draw_string(dx - 6, dy - 4, nb, c->color, 0, 1);
                    }
                    else
                    {
                        graphics_fill_rect(dx, dy, 4, 4, c->color);
                    }
                }
            }
        }
    }

    /* Proportional Scrollbar */
    int32_t sb_x = view_x + (int32_t)view_w + 2;
    graphics_fill_rect(sb_x, view_y, 10, view_h, 0xFFE2E8F0U);
    if (st->content_height > (int)view_h)
    {
        uint32_t thumb_h = (uint32_t)((uint64_t)view_h * view_h / (uint32_t)st->content_height);
        if (thumb_h < 22) thumb_h = 22;
        uint32_t track = view_h - thumb_h;
        uint32_t thumb_y = (uint32_t)view_y + (uint32_t)((uint64_t)st->scroll_y * track / (uint32_t)max_scroll);
        graphics_fill_rect(sb_x + 1, (int32_t)thumb_y, 8, thumb_h, 0xFF64748BU);
    }

    /* NetSurf-benzeri sayfa ici arama cubugu (Ctrl+F) */
    if (st->search_active)
    {
        int32_t sbar_y = oy + (int32_t)ch - 48;
        graphics_fill_rect(ox, sbar_y, cw, 24, 0xFFFEF9C3U);
        graphics_draw_line(ox, sbar_y, ox + (int32_t)cw, sbar_y, 0xFFEAB308U);
        char sbar[96];
        snprintf(sbar, sizeof(sbar), "Find: %s_  (%d matches, Enter=next, Esc=close)", st->search_query, st->search_match_total);
        graphics_draw_string(ox + 10, sbar_y + 8, sbar, 0xFF713F12U, 0, 1);
    }

    /* Alt durum cubugu */
    int32_t foot_y = oy + (int32_t)ch - 24;
    graphics_fill_rect(ox, foot_y, cw, 24, 0xFFE3EDF6);
    graphics_draw_line(ox, foot_y, ox + (int32_t)cw, foot_y, 0xFFB5C7D8);
    graphics_draw_string(ox + 10, foot_y + 8, st->status, 0xFF284A66, 0, 1);

    if (cw > 120)
    {
        widgets_draw_button(ox + (int32_t)cw - 58, foot_y + 3, 24, 18, "^", WIDGET_STATE_NORMAL);
        widgets_draw_button(ox + (int32_t)cw - 30, foot_y + 3, 24, 18, "v", WIDGET_STATE_NORMAL);
    }
}

static void browser_url_insert_str(browser_state_t* st, const char* s)
{
    if (s == NULL || s[0] == '\0') return;
    if (st->select_all) { st->url[0] = '\0'; st->cursor_pos = 0; st->select_all = 0; }
    size_t slen = strlen(s);
    size_t ulen = strlen(st->url);
    if (ulen + slen >= sizeof(st->url)) slen = (sizeof(st->url) - 1) - ulen;
    if (slen == 0) return;
    if ((size_t)st->cursor_pos > ulen) st->cursor_pos = (int)ulen;
    memmove(st->url + st->cursor_pos + slen, st->url + st->cursor_pos, ulen - (size_t)st->cursor_pos + 1);
    memcpy(st->url + st->cursor_pos, s, slen);
    st->cursor_pos += (int)slen;
}

static void browser_mouse(gui_window_t* window, int32_t x, int32_t y, uint8_t buttons)
{
    if ((buttons & MOUSE_BUTTON_LEFT) == 0) return;
    browser_state_t* st = (browser_state_t*)window->user_data;
    if (st == NULL) return;

    int32_t ox = 2, oy = 2;
    uint32_t cw = window->width - 4;
    uint32_t ch = window->height - GUI_TITLEBAR_HEIGHT - 4;
    uint32_t ux, uw, go_x, rel_x, dl_x, bm_x;
    browser_toolbar_layout(cw, &ux, &uw, &go_x, &rel_x, &dl_x, &bm_x);

    /* Geri */
    if (widgets_point_in_rect(x, y, ox + 6, oy + 7, 26, 24))
    {
        if (st->history_pos > 0)
        {
            st->history_pos--;
            strncpy(st->url, st->history[st->history_pos], sizeof(st->url) - 1);
            st->cursor_pos = (int)strlen(st->url);
            st->url_focused = 0;
            browser_navigate_ex(st, 0, 0);
            compositor_invalidate();
        }
        return;
    }
    /* Ileri */
    if (widgets_point_in_rect(x, y, ox + 36, oy + 7, 26, 24))
    {
        if (st->history_pos + 1 < st->history_count)
        {
            st->history_pos++;
            strncpy(st->url, st->history[st->history_pos], sizeof(st->url) - 1);
            st->cursor_pos = (int)strlen(st->url);
            st->url_focused = 0;
            browser_navigate_ex(st, 0, 0);
            compositor_invalidate();
        }
        return;
    }
    /* Ev */
    if (widgets_point_in_rect(x, y, ox + 66, oy + 7, 32, 24))
    {
        strncpy(st->url, BROWSER_HOME_URL, sizeof(st->url) - 1);
        st->cursor_pos = (int)strlen(st->url);
        st->url_focused = 0;
        browser_navigate(st);
        compositor_invalidate();
        return;
    }
    /* Adres cubugu */
    if (widgets_point_in_rect(x, y, ox + (int32_t)ux, oy + 7, uw, 24))
    {
        st->url_focused = 1;
        st->select_all = 0;
        int rel_px = x - (ox + (int32_t)ux + (st->is_https ? 20 : 6));
        int clicked_idx = (rel_px > 0) ? (rel_px / 6) : 0;
        int ulen = (int)strlen(st->url);
        if (clicked_idx > ulen) clicked_idx = ulen;
        st->cursor_pos = clicked_idx;
        compositor_invalidate();
        return;
    }
    /* Git / Yenile */
    if (widgets_point_in_rect(x, y, ox + (int32_t)go_x, oy + 7, 50, 24) ||
        widgets_point_in_rect(x, y, ox + (int32_t)rel_x, oy + 7, 64, 24))
    {
        st->url_focused = 0;
        st->select_all = 0;
        browser_navigate(st);
        compositor_invalidate();
        return;
    }
    /* Yer imi (urldb) */
    if (widgets_point_in_rect(x, y, ox + (int32_t)bm_x, oy + 7, 24, 24))
    {
        int added = ns_urldb_toggle_bookmark(st->url, st->title);
        snprintf(st->status, sizeof(st->status), added ? "Yer imlerine eklendi." : "Yer imlerinden kaldirildi.");
        compositor_invalidate();
        return;
    }
    /* Indir (Downloads klasorune kaydet) */
    if (widgets_point_in_rect(x, y, ox + (int32_t)dl_x, oy + 7, 64, 24))
    {
        st->url_focused = 0;
        st->select_all = 0;
        browser_download_current(st);
        compositor_invalidate();
        return;
    }

    /* Viewport bounds */
    int32_t view_x = ox + 8;
    int32_t view_y = oy + 44;
    uint32_t view_w = (cw > 28) ? (cw - 28) : 100;
    uint32_t view_h = (ch > 76) ? (ch - 76) : 60;

    /* Scrollbar click */
    if (widgets_point_in_rect(x, y, view_x + (int32_t)view_w + 2, view_y, 12, view_h))
    {
        int max_scroll = st->content_height - (int)view_h;
        if (max_scroll > 0)
        {
            st->scroll_y = (int)((uint64_t)(y - view_y) * (uint32_t)max_scroll / view_h);
            compositor_invalidate();
        }
        return;
    }

    /* Bottom scroll buttons */
    int32_t foot_y = oy + (int32_t)ch - 24;
    if (cw > 120)
    {
        if (widgets_point_in_rect(x, y, ox + (int32_t)cw - 58, foot_y + 3, 24, 18))
        {
            st->scroll_y -= 48;
            if (st->scroll_y < 0) st->scroll_y = 0;
            compositor_invalidate();
            return;
        }
        if (widgets_point_in_rect(x, y, ox + (int32_t)cw - 30, foot_y + 3, 24, 18))
        {
            st->scroll_y += 48;
            compositor_invalidate();
            return;
        }
    }

    /* Clickable document hyperlinks (Render Tree + fallback display list). */
    if (widgets_point_in_rect(x, y, view_x, view_y, view_w, view_h))
    {
        int32_t doc_x = x - view_x;
        int32_t doc_y = (y - view_y) + st->scroll_y;
        if (st->use_engine && st->engine != NULL)
        {
            /* Modal pop-up / dialog aciksa once ona tiklama yonlendir */
            if (st->engine->popup.active)
            {
                (void)be_popup_click(st->engine, view_x, view_y, view_w, view_h, x, y);
                compositor_invalidate();
                return;
            }
            int32_t hit_idx = -1;
            be_hit_type_t ht = be_hit_test(st->engine, doc_x, doc_y, &hit_idx);
            if (ht == BE_HIT_DETAILS && hit_idx >= 0)
            {
                if (be_toggle_details(st->engine, hit_idx))
                {
                    be_build_render_tree(st->engine);
                    be_layout(st->engine, (int32_t)view_w);
                    st->content_height = st->engine->content_height;
                    compositor_invalidate();
                }
                return;
            }
            if (ht == BE_HIT_LINK && hit_idx >= 0 && hit_idx < st->engine->link_count)
            {
                be_input_focus(st->engine, -1);
                strncpy(st->url, st->engine->links[hit_idx], sizeof(st->url) - 1);
                st->url[sizeof(st->url) - 1] = '\0';
                st->url_focused = 0;
                browser_navigate(st);
                compositor_invalidate();
                return;
            }
            if (ht == BE_HIT_INPUT && hit_idx >= 0)
            {
                be_input_focus(st->engine, hit_idx);
                st->url_focused = 0;
                st->select_all = 0;
                compositor_invalidate();
                return;
            }
            if (ht == BE_HIT_BUTTON && hit_idx >= 0)
            {
                char submit_url[BE_URL_MAX];
                if (be_build_form_submit_url(st->engine, hit_idx, st->url,
                                             submit_url, sizeof(submit_url)) == 0)
                {
                    be_input_focus(st->engine, -1);
                    strncpy(st->url, submit_url, sizeof(st->url) - 1);
                    st->url[sizeof(st->url) - 1] = '\0';
                    st->url_focused = 0;
                    browser_navigate(st);
                    compositor_invalidate();
                    return;
                }
            }
            be_input_focus(st->engine, -1);
        }
        for (int i = 0; i < st->cmd_count; i++)
        {
            const render_cmd_t* c = &st->cmds[i];
            if ((c->type == RCMD_TEXT || c->type == RCMD_BOX) &&
                c->link_idx >= 0 && c->link_idx < st->link_count)
            {
                if (doc_x >= c->x && doc_x <= c->x + c->w &&
                    doc_y >= c->y - 2 && doc_y <= c->y + c->h + 2)
                {
                    strncpy(st->url, st->links[c->link_idx], sizeof(st->url) - 1);
                    st->url[sizeof(st->url) - 1] = '\0';
                    st->url_focused = 0;
                    browser_navigate(st);
                    compositor_invalidate();
                    return;
                }
            }
        }
    }

    if (st->use_engine && st->engine != NULL)
        be_input_focus(st->engine, -1);
    st->url_focused = 0;
    st->select_all = 0;
    compositor_invalidate();
}

static void browser_scroll(gui_window_t* window, int32_t x, int32_t y, int8_t wheel)
{
    browser_state_t* st = (browser_state_t*)window->user_data;
    if (st == NULL || wheel == 0) return;

    uint32_t cw = window->width - 4U;
    uint32_t ch = window->height - GUI_TITLEBAR_HEIGHT - 4U;
    uint32_t view_w = (cw > 28U) ? (cw - 28U) : 100U;
    uint32_t view_h = (ch > 76U) ? (ch - 76U) : 60U;
    int32_t view_x = 10;
    int32_t view_y = 46;
    if (x < view_x || x >= view_x + (int32_t)view_w ||
        y < view_y || y >= view_y + (int32_t)view_h)
        return;

    int max_scroll = st->content_height - (int)view_h;
    if (max_scroll < 0) max_scroll = 0;
    int step = (int)wheel * 48;
    int next = st->scroll_y - step;
    if (next < 0) next = 0;
    if (next > max_scroll) next = max_scroll;
    if (next != st->scroll_y)
    {
        st->scroll_y = next;
        compositor_invalidate();
    }
}

static void browser_key(gui_window_t* window, char key)
{
    browser_state_t* st = (browser_state_t*)window->user_data;
    if (st == NULL) return;

    if (st->use_engine && st->engine != NULL && st->engine->popup.active)
    {
        (void)be_popup_key(st->engine, key);
        compositor_invalidate();
        return;
    }

    if (key == 0x0C) /* Ctrl+L */
    {
        st->url_focused = 1;
        st->select_all = 1;
        st->cursor_pos = (int)strlen(st->url);
        compositor_invalidate();
        return;
    }
    if (key == 0x06) /* Ctrl+F: sayfa ici arama */
    {
        st->search_active = 1;
        st->url_focused = 0;
        ns_textsearch_recount(st);
        compositor_invalidate();
        return;
    }
    if (key == 0x04) /* Ctrl+D: yer imi ekle/kaldir */
    {
        int added = ns_urldb_toggle_bookmark(st->url, st->title);
        snprintf(st->status, sizeof(st->status), added ? "Yer imlerine eklendi." : "Yer imlerinden kaldirildi.");
        compositor_invalidate();
        return;
    }
    if (st->search_active)
    {
        size_t qlen = strlen(st->search_query);
        if (key == 0x1B) /* Esc */
        {
            st->search_active = 0;
        }
        else if (key == '\b' || key == 127)
        {
            if (qlen > 0) st->search_query[qlen - 1] = '\0';
            st->search_match_idx = 0;
            ns_textsearch_recount(st);
        }
        else if (key == '\n' || key == '\r')
        {
            ns_textsearch_next(st);
        }
        else if (key >= 32 && key <= 126 && qlen + 1 < sizeof(st->search_query))
        {
            st->search_query[qlen] = key;
            st->search_query[qlen + 1] = '\0';
            st->search_match_idx = 0;
            ns_textsearch_recount(st);
        }
        compositor_invalidate();
        return;
    }

    if (!st->url_focused && st->use_engine && st->engine != NULL && st->engine->focused_input_dom >= 0)
    {
        int irc = be_input_key(st->engine, key);
        if (irc == 2)
        {
            char submit_url[BE_URL_MAX];
            if (be_build_form_submit_url(st->engine, st->engine->focused_input_dom,
                                         st->url, submit_url, sizeof(submit_url)) == 0)
            {
                strncpy(st->url, submit_url, sizeof(st->url) - 1);
                st->url[sizeof(st->url) - 1] = '\0';
                be_input_focus(st->engine, -1);
                browser_navigate(st);
            }
            compositor_invalidate();
            return;
        }
        if (irc == 1)
        {
            compositor_invalidate();
            return;
        }
    }

    if (st->url_focused)
    {
        int len = (int)strlen(st->url);
        if (key == 0x01) { st->select_all = 1; st->cursor_pos = len; }
        else if (key == 0x03) { clipboard_set(st->url); snprintf(st->status, sizeof(st->status), "Copied to clipboard."); }
        else if (key == 0x18) { clipboard_set(st->url); st->url[0] = '\0'; st->cursor_pos = 0; st->select_all = 0; }
        else if (key == 0x16) { browser_url_insert_str(st, clipboard_get()); }
        else if (key == KEY_LEFT)  { st->select_all = 0; if (st->cursor_pos > 0) st->cursor_pos--; }
        else if (key == KEY_RIGHT) { st->select_all = 0; if (st->cursor_pos < len) st->cursor_pos++; }
        else if (key == KEY_HOME)  { st->select_all = 0; st->cursor_pos = 0; }
        else if (key == KEY_END)   { st->select_all = 0; st->cursor_pos = len; }
        else if (key == KEY_DELETE)
        {
            if (st->select_all) { st->url[0] = '\0'; st->cursor_pos = 0; st->select_all = 0; }
            else if (st->cursor_pos < len)
                memmove(st->url + st->cursor_pos, st->url + st->cursor_pos + 1, (size_t)(len - st->cursor_pos));
        }
        else if (key == '\b' || key == 127)
        {
            if (st->select_all) { st->url[0] = '\0'; st->cursor_pos = 0; st->select_all = 0; }
            else if (st->cursor_pos > 0)
            {
                memmove(st->url + st->cursor_pos - 1, st->url + st->cursor_pos, (size_t)(len - st->cursor_pos + 1));
                st->cursor_pos--;
            }
        }
        else if (key == '\n' || key == '\r')
        {
            st->url_focused = 0;
            st->select_all = 0;
            browser_navigate(st);
        }
        else if (key >= 32 && key <= 126)
        {
            char tmp[2] = { key, '\0' };
            browser_url_insert_str(st, tmp);
        }
        compositor_invalidate();
        return;
    }

    if (key == KEY_DOWN || key == 'j' || key == 's') { st->scroll_y += 36; compositor_invalidate(); }
    else if (key == KEY_UP || key == 'k' || key == 'w') { st->scroll_y -= 36; if (st->scroll_y < 0) st->scroll_y = 0; compositor_invalidate(); }
    else if (key == KEY_PGDN) { st->scroll_y += 240; compositor_invalidate(); }
    else if (key == KEY_PGUP) { st->scroll_y -= 240; if (st->scroll_y < 0) st->scroll_y = 0; compositor_invalidate(); }
    else if (key == KEY_HOME) { st->scroll_y = 0; compositor_invalidate(); }
    else if (key == KEY_END)  { st->scroll_y = st->content_height; compositor_invalidate(); }
    else if (key == 'r' || key == 'R') { browser_navigate(st); compositor_invalidate(); }
}

static void browser_close(gui_window_t* window)
{
    browser_state_t* st = (browser_state_t*)window->user_data;
    if (st == NULL) return;
    browser_load_job_t* job = st->load_job;
    st->load_job = NULL;
    if (job != NULL)
    {
        uint64_t flags = read_rflags();
        cli();
        int finished = job->done != 0;
        if (!finished) job->orphaned = 1;
        if (flags & (1ULL << 9)) sti();
        if (finished) kfree(job);
    }
    if (st->engine != NULL) { be_engine_destroy(st->engine); st->engine = NULL; }
    kfree(st);
    window->user_data = NULL;
}

static int br_js_fetch_adapter(void* user, const char* url,
                               char* out_buf, size_t out_size, int* out_status)
{
    (void)user;
    if (!url || !out_buf || out_size < 2U) return -1;
    int use_https = 0;
    int status = 0;
    char err[128];
    err[0] = '\0';
    int rc = browser_worker_fetch_once(url, out_buf, out_size, &use_https, &status, err, sizeof(err));
    if (out_status) *out_status = status;
    if (rc <= 0) return -1;

    /* HTTP basliklarini ayirip sadece govdeyi JS tarafina aktar */
    char* body = strstr(out_buf, "\r\n\r\n");
    if (body != NULL)
    {
        body += 4;
        size_t blen = strlen(body);
        memmove(out_buf, body, blen + 1U);
    }
    return 0;
}

gui_window_t* browser_open(void)
{
    browser_state_t* st = (browser_state_t*)kcalloc(1, sizeof(*st));
    if (st == NULL) return NULL;
    st->engine = be_engine_create();
    if (st->engine != NULL)
    {
        st->engine->fetch_cb = br_js_fetch_adapter;
        st->engine->fetch_user = st;
    }

    st->history_pos = -1;
    st->last_view_w = 820;
    st->page_bg = 0xFFFFFFFFU;
    strncpy(st->url, BROWSER_HOME_URL, sizeof(st->url) - 1);
    st->cursor_pos = (int)strlen(st->url);
    st->url_focused = 1;

    gui_window_t* window = window_create("GOROS Browser", 80, 56, 860, 540, browser_draw);
    if (window == NULL) { kfree(st); return NULL; }

    window->user_data = st;
    window->on_mouse = browser_mouse;
    window->on_scroll = browser_scroll;
    window->on_key = browser_key;
    window->on_close = browser_close;

    static const char welcome_html[] =
        "<html><head><title>GOROS Browser 2.4</title>"
        "<style>"
        ".card { background: #f8fafc; border: 1px solid #cbd5e1; padding: 8px; }"
        ".badge { background: #dbeafe; color: #1d4ed8; font-weight: bold; }"
        "</style></head><body>"
        "<h1>GOROS Web Browser</h1>"
        "<p>HTML and CSS pages, links, external stylesheets, and HTTPS/TLS are supported. Network loading runs in the background.</p>"
        "<hr>"
        "<div class=\"card\">"
        "<h3>Quick Links</h3>"
        "<ul>"
        "<li><a href=\"https://example.com/\">Example.com (HTTPS)</a></li>"
        "<li><a href=\"http://example.com/\">Example.com (HTTP)</a></li>"
        "<li><a href=\"https://www.google.com/\">Google (HTTPS)</a></li>"
        "</ul>"
        "</div>"
        "<blockquote>Shortcuts: <b>Ctrl+L</b> address bar, <b>Arrows / PgUp / PgDn</b> scroll, <b>R</b> refresh.</blockquote>"
        "</body></html>";

    const net_device_t* dev = net_get_device();
    if (dev != NULL && dev->present && dev->link_up)
        browser_navigate(st);
    else
    {
        br_build_layout(st, welcome_html, 820, NULL);
        strncpy(st->status, "HTML/CSS engine ready. Click Go or a link.", sizeof(st->status) - 1);
    }

    return window;
}
