#include "kernel.h"
#include "browser_engine.h"
#include "browser_js.h"

/*
 * GOROS 2.4 - 4 Asamali Freestanding HTML/CSS Tarayici Motoru
 *   Asama 2: HTML Tokenizer/Parser -> DOM Agaci, CSS Parser -> CSSOM
 *   Asama 3: Stil Eslestirme -> Render Tree (display:none & <head> haric)
 *   Asama 4: Layout / Reflow -> Box Model (margin/border/padding) + Block/Inline Flow
 *   Asama 5: Painting / Rasterization -> Framebuffer 2D cizim
 */

/* ==================== Kucuk String / Karakter Yardimcilari ==================== */

static int be_tolower(int c)
{
    return (c >= 'A' && c <= 'Z') ? (c + 32) : c;
}

static int be_is_ws(char c)
{
    return (c == ' ' || c == '\t' || c == '\r' || c == '\n');
}

static const char* be_skip_ws(const char* p)
{
    while (*p != '\0' && be_is_ws(*p)) p++;
    return p;
}

static int be_eq_ci(const char* a, const char* b)
{
    if (!a || !b) return 0;
    while (*a != '\0' && *b != '\0')
    {
        if (be_tolower((uint8_t)*a++) != be_tolower((uint8_t)*b++))
            return 0;
    }
    return *a == *b;
}

static int be_starts_ci(const char* s, const char* prefix)
{
    if (!s || !prefix) return 0;
    while (*prefix != '\0')
    {
        if (be_tolower((uint8_t)*s++) != be_tolower((uint8_t)*prefix++))
            return 0;
    }
    return 1;
}

static int be_contains_ci(const char* hay, const char* needle)
{
    if (!hay || !needle || needle[0] == '\0') return 0;
    for (const char* p = hay; *p != '\0'; p++)
    {
        const char* a = p;
        const char* b = needle;
        while (*a != '\0' && *b != '\0' &&
               be_tolower((uint8_t)*a) == be_tolower((uint8_t)*b))
        { a++; b++; }
        if (*b == '\0') return 1;
    }
    return 0;
}

static int be_hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static char be_utf8_tr_to_ascii(uint8_t b0, uint8_t b1)
{
    if (b0 == 0xC3)
    {
        if (b1 == 0x87) return 'C'; if (b1 == 0xA7) return 'c';
        if (b1 == 0x96) return 'O'; if (b1 == 0xB6) return 'o';
        if (b1 == 0x9C) return 'U'; if (b1 == 0xBC) return 'u';
    }
    else if (b0 == 0xC4)
    {
        if (b1 == 0x9E) return 'G'; if (b1 == 0x9F) return 'g';
        if (b1 == 0xB0) return 'I'; if (b1 == 0xB1) return 'i';
    }
    else if (b0 == 0xC5)
    {
        if (b1 == 0x9E) return 'S'; if (b1 == 0x9F) return 's';
    }
    return 0;
}

static char be_decode_entity(const char** pp)
{
    const char* p = *pp;
    char ent[16];
    size_t ei = 0;
    while (*p != '\0' && *p != ';' && ei + 1 < sizeof(ent))
        ent[ei++] = *p++;
    ent[ei] = '\0';
    if (*p != ';') return '&';
    *pp = p + 1;

    if (be_eq_ci(ent, "amp"))  return '&';
    if (be_eq_ci(ent, "lt"))   return '<';
    if (be_eq_ci(ent, "gt"))   return '>';
    if (be_eq_ci(ent, "quot")) return '"';
    if (be_eq_ci(ent, "apos")) return '\'';
    if (be_eq_ci(ent, "nbsp")) return ' ';
    if (be_eq_ci(ent, "copy")) return 'c';
    if (be_eq_ci(ent, "mdash") || be_eq_ci(ent, "ndash")) return '-';
    if (ent[0] == '#')
    {
        uint32_t code = 0;
        if (ent[1] == 'x' || ent[1] == 'X')
        {
            for (size_t i = 2; ent[i] != '\0'; i++)
            {
                int hv = be_hex_val(ent[i]);
                if (hv < 0) break;
                code = (code << 4) | (uint32_t)hv;
            }
        }
        else
        {
            for (size_t i = 1; ent[i] >= '0' && ent[i] <= '9'; i++)
                code = code * 10U + (uint32_t)(ent[i] - '0');
        }
        if (code >= 32 && code <= 126) return (char)code;
        if (code == 160) return ' ';
        if (code == 199) return 'C'; if (code == 231) return 'c';
        if (code == 214) return 'O'; if (code == 246) return 'o';
        if (code == 220) return 'U'; if (code == 252) return 'u';
        if (code == 286) return 'G'; if (code == 287) return 'g';
        if (code == 304) return 'I'; if (code == 305) return 'i';
        if (code == 350) return 'S'; if (code == 351) return 's';
    }
    return ' ';
}

static int be_parse_color(const char* val, uint32_t* out)
{
    if (!val || !out) return 0;
    const char* p = be_skip_ws(val);
    if (*p == '#')
    {
        p++;
        int h[6]; int n = 0;
        while (n < 6 && be_hex_val(p[n]) >= 0) { h[n] = be_hex_val(p[n]); n++; }
        if (n == 3)
        {
            uint32_t r = (uint32_t)(h[0] * 17);
            uint32_t g = (uint32_t)(h[1] * 17);
            uint32_t b = (uint32_t)(h[2] * 17);
            *out = 0xFF000000U | (r << 16) | (g << 8) | b;
            return 1;
        }
        if (n == 6)
        {
            uint32_t r = (uint32_t)((h[0] << 4) | h[1]);
            uint32_t g = (uint32_t)((h[2] << 4) | h[3]);
            uint32_t b = (uint32_t)((h[4] << 4) | h[5]);
            *out = 0xFF000000U | (r << 16) | (g << 8) | b;
            return 1;
        }
        return 0;
    }
    if (be_starts_ci(p, "rgba("))
    {
        p += 5;
        uint32_t rgb[3] = {0, 0, 0};
        for (int i = 0; i < 3; i++)
        {
            while (*p && (*p < '0' || *p > '9')) p++;
            while (*p >= '0' && *p <= '9') { rgb[i] = rgb[i] * 10U + (uint32_t)(*p - '0'); p++; }
            if (rgb[i] > 255U) rgb[i] = 255U;
        }
        while (*p && (*p < '0' || *p > '9') && *p != '.') p++;
        uint32_t alpha = 255U;
        if (*p == '0')
        {
            p++;
            if (*p == '.')
            {
                p++;
                uint32_t frac = 0, div = 1;
                while (*p >= '0' && *p <= '9' && div < 1000U)
                {
                    frac = frac * 10U + (uint32_t)(*p - '0');
                    div *= 10U;
                    p++;
                }
                alpha = (frac * 255U) / div;
            }
            else alpha = 0U;
        }
        else if (*p == '.')
        {
            p++;
            uint32_t frac = 0, div = 1;
            while (*p >= '0' && *p <= '9' && div < 1000U)
            {
                frac = frac * 10U + (uint32_t)(*p - '0');
                div *= 10U;
                p++;
            }
            alpha = (frac * 255U) / div;
        }
        if (alpha > 255U) alpha = 255U;
        *out = (alpha << 24) | (rgb[0] << 16) | (rgb[1] << 8) | rgb[2];
        return 1;
    }
    if (be_starts_ci(p, "rgb("))
    {
        p += 4;
        uint32_t rgb[3] = {0, 0, 0};
        for (int i = 0; i < 3; i++)
        {
            while (*p && (*p < '0' || *p > '9')) p++;
            while (*p >= '0' && *p <= '9') { rgb[i] = rgb[i] * 10U + (uint32_t)(*p - '0'); p++; }
            if (rgb[i] > 255U) rgb[i] = 255U;
        }
        *out = 0xFF000000U | (rgb[0] << 16) | (rgb[1] << 8) | rgb[2];
        return 1;
    }
    if (be_starts_ci(p, "black"))   { *out = 0xFF0F172AU; return 1; }
    if (be_starts_ci(p, "white"))   { *out = 0xFFFFFFFFU; return 1; }
    if (be_starts_ci(p, "whitesmoke")) { *out = 0xFFF5F5F5U; return 1; }
    if (be_starts_ci(p, "gainsboro"))  { *out = 0xFFDCDCDCU; return 1; }
    if (be_starts_ci(p, "lightgray") || be_starts_ci(p, "lightgrey")) { *out = 0xFFD3D3D3U; return 1; }
    if (be_starts_ci(p, "darkgray") || be_starts_ci(p, "darkgrey"))   { *out = 0xFFA9A9A9U; return 1; }
    if (be_starts_ci(p, "red"))     { *out = 0xFFDC2626U; return 1; }
    if (be_starts_ci(p, "green"))   { *out = 0xFF16A34AU; return 1; }
    if (be_starts_ci(p, "blue"))    { *out = 0xFF2563EBU; return 1; }
    if (be_starts_ci(p, "yellow"))  { *out = 0xFFEAB308U; return 1; }
    if (be_starts_ci(p, "orange"))  { *out = 0xFFEA580CU; return 1; }
    if (be_starts_ci(p, "purple"))  { *out = 0xFF7E22CEU; return 1; }
    if (be_starts_ci(p, "pink"))    { *out = 0xFFEC4899U; return 1; }
    if (be_starts_ci(p, "cyan") || be_starts_ci(p, "aqua")) { *out = 0xFF06B6D4U; return 1; }
    if (be_starts_ci(p, "teal"))    { *out = 0xFF0D9488U; return 1; }
    if (be_starts_ci(p, "indigo"))  { *out = 0xFF4F46E5U; return 1; }
    if (be_starts_ci(p, "gold"))    { *out = 0xFFF59E0BU; return 1; }
    if (be_starts_ci(p, "gray") || be_starts_ci(p, "grey")) { *out = 0xFF64748BU; return 1; }
    if (be_starts_ci(p, "navy"))    { *out = 0xFF0F2C59U; return 1; }
    if (be_starts_ci(p, "silver"))  { *out = 0xFFCBD5E1U; return 1; }
    if (be_starts_ci(p, "transparent")) { *out = 0U; return 1; }
    return 0;
}

static int be_parse_px(const char* val)
{
    if (!val) return 0;
    const char* p = be_skip_ws(val);
    int sign = 1;
    if (*p == '-') { sign = -1; p++; }
    int num = 0;
    while (*p >= '0' && *p <= '9') { num = num * 10 + (*p - '0'); p++; }
    if (be_starts_ci(p, "em") || be_starts_ci(p, "rem")) num *= 12;
    return sign * num;
}

static int be_get_attr(const char* attrs, const char* name, char* out, size_t out_size)
{
    out[0] = '\0';
    if (!attrs || !name || out_size == 0) return 0;
    size_t nlen = strlen(name);
    const char* p = attrs;
    while (*p != '\0')
    {
        p = be_skip_ws(p);
        if (be_starts_ci(p, name) &&
            (p[nlen] == '=' || be_is_ws(p[nlen]) || p[nlen] == '\0'))
        {
            p += nlen;
            p = be_skip_ws(p);
            if (*p != '=') continue;
            p++;
            p = be_skip_ws(p);
            char q = 0;
            if (*p == '"' || *p == '\'') q = *p++;
            size_t i = 0;
            while (*p != '\0' && i + 1 < out_size)
            {
                if (q && *p == q) { p++; break; }
                if (!q && be_is_ws(*p)) break;
                out[i++] = *p++;
            }
            out[i] = '\0';
            return (i > 0) ? 1 : 0;
        }
        while (*p != '\0' && !be_is_ws(*p))
        {
            if (*p == '"' || *p == '\'')
            {
                char q = *p++;
                while (*p != '\0' && *p != q) p++;
                if (*p == q) p++;
            }
            else p++;
        }
    }
    return 0;
}

static int be_class_contains(const char* cls_attr, const char* target)
{
    if (!cls_attr || !target || target[0] == '\0') return 0;
    size_t tlen = strlen(target);
    const char* p = cls_attr;
    while (*p != '\0')
    {
        p = be_skip_ws(p);
        const char* s = p;
        while (*p != '\0' && !be_is_ws(*p)) p++;
        if ((size_t)(p - s) == tlen)
        {
            int ok = 1;
            for (size_t i = 0; i < tlen; i++)
                if (be_tolower((uint8_t)s[i]) != be_tolower((uint8_t)target[i])) { ok = 0; break; }
            if (ok) return 1;
        }
    }
    return 0;
}

static uint32_t be_pool_store(be_engine_t* eng, const char* s, size_t len)
{
    if (!eng || !s || len == 0) return 0;
    if (eng->text_pool_used + (uint32_t)len + 1U >= BE_TEXT_POOL_SIZE) return 0;
    uint32_t off = eng->text_pool_used;
    memcpy(eng->text_pool + off, s, len);
    eng->text_pool[off + len] = '\0';
    eng->text_pool_used += (uint32_t)len + 1U;
    return off;
}

static int be_add_link(be_engine_t* eng, const char* href)
{
    if (!eng || !href || href[0] == '\0') return -1;
    if (eng->link_count >= BE_MAX_LINKS) return -1;
    int idx = eng->link_count++;
    strncpy(eng->links[idx], href, BE_URL_MAX - 1);
    eng->links[idx][BE_URL_MAX - 1] = '\0';
    return idx;
}

/* ==================== Engine Lifecycle ==================== */

be_engine_t* be_engine_create(void)
{
    be_engine_t* eng = (be_engine_t*)kcalloc(1, sizeof(be_engine_t));
    if (eng != NULL) eng->js_enabled = 1;
    return eng;
}

void be_engine_destroy(be_engine_t* eng)
{
    if (eng != NULL) kfree(eng);
}

void be_engine_reset(be_engine_t* eng)
{
    if (eng == NULL) return;
    eng->dom_count = 0;
    eng->text_pool_used = 0;
    eng->title[0] = '\0';
    eng->css_rule_count = 0;
    eng->css_var_count = 0;
    eng->script_pool_used = 0;
    eng->script_count = 0;
    eng->render_count = 0;
    eng->render_root = -1;
    eng->link_count = 0;
    eng->js_scripts_run = 0;
    eng->js_errors = 0;
    eng->shadow_roots = 0;
    eng->custom_elements_count = 0;
    eng->page_bg = 0xFFFFFFFFU;
    eng->content_height = 100;
    eng->focused_input_dom = -1;
    memset(&eng->popup, 0, sizeof(eng->popup));
    for (int i = 0; i < 16; i++)
    {
        if (eng->images[i].pixels != NULL)
            kfree(eng->images[i].pixels);
        eng->images[i].pixels = NULL;
        eng->images[i].used = 0U;
        eng->images[i].src[0] = '\0';
        eng->images[i].width = 0U;
        eng->images[i].height = 0U;
    }
    eng->image_count = 0;
}

/* ==================== ASAMA 2B: CSS Parser -> CSSOM ==================== */

static void be_parse_box_shorthand(const char* val, int16_t* t, int16_t* r, int16_t* b, int16_t* l)
{
    int vals[4] = {0, 0, 0, 0};
    int n = 0;
    const char* p = val;
    while (*p != '\0' && n < 4)
    {
        p = be_skip_ws(p);
        if (*p == '\0') break;
        if ((*p >= '0' && *p <= '9') || *p == '-')
        {
            vals[n++] = be_parse_px(p);
            while (*p != '\0' && !be_is_ws(*p)) p++;
        }
        else break;
    }
    if (n == 1)      { *t = *r = *b = *l = (int16_t)vals[0]; }
    else if (n == 2) { *t = *b = (int16_t)vals[0]; *r = *l = (int16_t)vals[1]; }
    else if (n == 3) { *t = (int16_t)vals[0]; *r = *l = (int16_t)vals[1]; *b = (int16_t)vals[2]; }
    else if (n == 4) { *t = (int16_t)vals[0]; *r = (int16_t)vals[1]; *b = (int16_t)vals[2]; *l = (int16_t)vals[3]; }
}

static void be_apply_decl(be_css_rule_t* rule, const char* prop, const char* val)
{
    if (be_eq_ci(prop, "color"))
    {
        uint32_t c = 0;
        if (be_parse_color(val, &c)) { rule->color = c; rule->has_color = 1; }
    }
    else if (be_eq_ci(prop, "background") || be_eq_ci(prop, "background-color"))
    {
        if (be_contains_ci(val, "linear-gradient("))
        {
            const char* p = val;
            uint32_t stops[2] = {0, 0};
            int sc = 0;
            while (*p != '\0' && sc < 2)
            {
                if (*p == '#' || be_starts_ci(p, "rgb(") || be_starts_ci(p, "rgba("))
                {
                    uint32_t c = 0;
                    if (be_parse_color(p, &c))
                        stops[sc++] = c;
                }
                p++;
            }
            if (sc >= 1)
            {
                rule->bg_color = stops[0];
                rule->has_bg = (stops[0] != 0U);
                if (sc >= 2)
                {
                    rule->bg_color2 = stops[1];
                    rule->has_bg_grad = 1;
                }
            }
        }
        else
        {
            uint32_t c = 0;
            if (be_parse_color(val, &c)) { rule->bg_color = c; rule->has_bg = (c != 0U); }
        }
    }
    else if (be_eq_ci(prop, "border"))
    {
        if (be_starts_ci(be_skip_ws(val), "none") || be_eq_ci(be_skip_ws(val), "0"))
        {
            rule->border_none = 1;
            rule->has_border = 0;
            rule->border_w = 0;
        }
        else
        {
            const char* p = val;
            while (*p != '\0')
            {
                p = be_skip_ws(p);
                if (*p >= '0' && *p <= '9') { rule->border_w = (int16_t)be_parse_px(p); if (rule->border_w < 1) rule->border_w = 1; }
                else if (*p == '#' || be_starts_ci(p, "rgb(") || be_starts_ci(p, "rgba(") ||
                         be_starts_ci(p, "black") || be_starts_ci(p, "white") ||
                         be_starts_ci(p, "red") || be_starts_ci(p, "blue") ||
                         be_starts_ci(p, "green") || be_starts_ci(p, "gray") ||
                         be_starts_ci(p, "grey") || be_starts_ci(p, "silver") ||
                         be_starts_ci(p, "lightgray") || be_starts_ci(p, "darkgray"))
                {
                    uint32_t c = 0;
                    if (be_parse_color(p, &c)) { rule->border_color = c; rule->has_border = 1; rule->border_none = 0; }
                }
                while (*p != '\0' && !be_is_ws(*p)) p++;
            }
            if (rule->has_border && rule->border_w == 0) rule->border_w = 1;
        }
    }
    else if (be_eq_ci(prop, "border-color"))
    {
        uint32_t c = 0;
        if (be_parse_color(val, &c)) { rule->border_color = c; rule->has_border = 1; rule->border_none = 0; if (rule->border_w == 0) rule->border_w = 1; }
    }
    else if (be_eq_ci(prop, "border-width"))
    {
        int bw = be_parse_px(val);
        if (bw == 0) { rule->border_none = 1; rule->has_border = 0; rule->border_w = 0; }
        else if (bw > 0) { rule->border_w = (int16_t)bw; rule->has_border = 1; rule->border_none = 0; }
    }
    else if (be_eq_ci(prop, "border-radius"))
    {
        int br = be_parse_px(val);
        if (br < 0) br = 0;
        if (br > 32) br = 32;
        rule->border_radius = (int16_t)br;
        rule->has_radius = 1;
    }
    else if (be_eq_ci(prop, "margin"))
    {
        if (be_contains_ci(val, "auto"))
            rule->margin_auto_x = 1;
        be_parse_box_shorthand(val, &rule->margin_t, &rule->margin_r, &rule->margin_b, &rule->margin_l);
        rule->has_margin = 1;
    }
    else if (be_eq_ci(prop, "margin-top"))    { rule->margin_t = (int16_t)be_parse_px(val); rule->has_margin = 1; }
    else if (be_eq_ci(prop, "margin-bottom")) { rule->margin_b = (int16_t)be_parse_px(val); rule->has_margin = 1; }
    else if (be_eq_ci(prop, "margin-left"))
    {
        if (be_contains_ci(val, "auto")) rule->margin_auto_x = 1;
        else rule->margin_l = (int16_t)be_parse_px(val);
        rule->has_margin = 1;
    }
    else if (be_eq_ci(prop, "margin-right"))
    {
        if (be_contains_ci(val, "auto")) rule->margin_auto_x = 1;
        else rule->margin_r = (int16_t)be_parse_px(val);
        rule->has_margin = 1;
    }
    else if (be_eq_ci(prop, "padding"))
    {
        be_parse_box_shorthand(val, &rule->pad_t, &rule->pad_r, &rule->pad_b, &rule->pad_l);
        rule->has_pad = 1;
    }
    else if (be_eq_ci(prop, "padding-top"))    { rule->pad_t = (int16_t)be_parse_px(val); rule->has_pad = 1; }
    else if (be_eq_ci(prop, "padding-bottom")) { rule->pad_b = (int16_t)be_parse_px(val); rule->has_pad = 1; }
    else if (be_eq_ci(prop, "padding-left"))   { rule->pad_l = (int16_t)be_parse_px(val); rule->has_pad = 1; }
    else if (be_eq_ci(prop, "padding-right"))  { rule->pad_r = (int16_t)be_parse_px(val); rule->has_pad = 1; }
    else if (be_eq_ci(prop, "width"))
    {
        if (be_contains_ci(val, "%"))
        {
            int pct = be_parse_px(val);
            if (pct > 0 && pct <= 100) rule->width_pct = (uint8_t)pct;
        }
        else
        {
            int w = be_parse_px(val);
            if (w > 0 && w <= 1200) rule->width_px = (int16_t)w;
        }
    }
    else if (be_eq_ci(prop, "max-width"))
    {
        int w = be_parse_px(val);
        if (w > 0 && w <= 1200) rule->max_width_px = (int16_t)w;
    }
    else if (be_eq_ci(prop, "min-height"))
    {
        int h = be_parse_px(val);
        if (h > 0 && h <= 800) rule->min_height_px = (int16_t)h;
    }
    else if (be_eq_ci(prop, "height"))
    {
        int h = be_parse_px(val);
        if (h > 0 && h <= 800) rule->height_px = (int16_t)h;
    }
    else if (be_eq_ci(prop, "font-size"))
    {
        int px = be_parse_px(val);
        if (px >= 24) { rule->font_scale = 3; rule->has_scale = 1; }
        else if (px >= 17) { rule->font_scale = 2; rule->has_scale = 1; }
        else if (px > 0) { rule->font_scale = 1; rule->has_scale = 1; }
    }
    else if (be_eq_ci(prop, "font-weight"))
    {
        if (be_starts_ci(val, "bold") || be_parse_px(val) >= 600) rule->bold = 1;
    }
    else if (be_eq_ci(prop, "font-style"))
    {
        if (be_starts_ci(val, "italic") || be_starts_ci(val, "oblique")) rule->italic = 1;
    }
    else if (be_eq_ci(prop, "text-decoration"))
    {
        if (be_contains_ci(val, "underline")) rule->underline = 1;
        if (be_contains_ci(val, "line-through")) rule->strike = 1;
    }
    else if (be_eq_ci(prop, "text-align"))
    {
        if (be_starts_ci(val, "center"))      { rule->text_align = 1; rule->has_align = 1; }
        else if (be_starts_ci(val, "right"))  { rule->text_align = 2; rule->has_align = 1; }
        else if (be_starts_ci(val, "left"))   { rule->text_align = 0; rule->has_align = 1; }
    }
    else if (be_eq_ci(prop, "display"))
    {
        if (be_starts_ci(val, "none"))             { rule->display = BE_DISPLAY_NONE; rule->has_display = 1; }
        else if (be_starts_ci(val, "inline-flex")) { rule->display = BE_DISPLAY_INLINE_FLEX; rule->has_display = 1; }
        else if (be_starts_ci(val, "flex"))        { rule->display = BE_DISPLAY_FLEX; rule->has_display = 1; }
        else if (be_starts_ci(val, "grid"))        { rule->display = BE_DISPLAY_GRID; rule->has_display = 1; }
        else if (be_starts_ci(val, "inline"))      { rule->display = BE_DISPLAY_INLINE; rule->has_display = 1; }
        else if (be_starts_ci(val, "block"))       { rule->display = BE_DISPLAY_BLOCK; rule->has_display = 1; }
    }
    else if (be_eq_ci(prop, "flex-direction") || be_eq_ci(prop, "flexDirection"))
    {
        if (be_starts_ci(val, "column-reverse"))      { rule->flex_dir = BE_FLEX_COL_REVERSE; rule->has_flex_dir = 1; }
        else if (be_starts_ci(val, "row-reverse"))    { rule->flex_dir = BE_FLEX_ROW_REVERSE; rule->has_flex_dir = 1; }
        else if (be_starts_ci(val, "column"))         { rule->flex_dir = BE_FLEX_COL; rule->has_flex_dir = 1; }
        else if (be_starts_ci(val, "row"))            { rule->flex_dir = BE_FLEX_ROW; rule->has_flex_dir = 1; }
    }
    else if (be_eq_ci(prop, "justify-content") || be_eq_ci(prop, "justifyContent"))
    {
        if (be_starts_ci(val, "center"))              { rule->justify = BE_JUSTIFY_CENTER; rule->has_justify = 1; }
        else if (be_starts_ci(val, "flex-end") || be_starts_ci(val, "end")) { rule->justify = BE_JUSTIFY_END; rule->has_justify = 1; }
        else if (be_starts_ci(val, "space-between"))  { rule->justify = BE_JUSTIFY_BETWEEN; rule->has_justify = 1; }
        else if (be_starts_ci(val, "space-around"))   { rule->justify = BE_JUSTIFY_AROUND; rule->has_justify = 1; }
        else                                          { rule->justify = BE_JUSTIFY_START; rule->has_justify = 1; }
    }
    else if (be_eq_ci(prop, "align-items") || be_eq_ci(prop, "alignItems"))
    {
        if (be_starts_ci(val, "center"))              { rule->align_items = BE_ALIGN_CENTER; rule->has_align_items = 1; }
        else if (be_starts_ci(val, "flex-end") || be_starts_ci(val, "end")) { rule->align_items = BE_ALIGN_END; rule->has_align_items = 1; }
        else if (be_starts_ci(val, "flex-start") || be_starts_ci(val, "start")) { rule->align_items = BE_ALIGN_START; rule->has_align_items = 1; }
        else                                          { rule->align_items = BE_ALIGN_STRETCH; rule->has_align_items = 1; }
    }
    else if (be_eq_ci(prop, "flex-wrap") || be_eq_ci(prop, "flexWrap"))
    {
        rule->flex_wrap = be_starts_ci(val, "wrap") ? 1 : 0;
        rule->has_flex_wrap = 1;
    }
    else if (be_eq_ci(prop, "flex-grow") || be_eq_ci(prop, "flexGrow"))
    {
        int fg = be_parse_px(val);
        if (fg < 0) fg = 0;
        if (fg > 16) fg = 16;
        rule->flex_grow = (uint8_t)fg;
        rule->has_flex_grow = 1;
    }
    else if (be_eq_ci(prop, "gap"))
    {
        int g = be_parse_px(val);
        if (g >= 0 && g <= 128) { rule->gap = (int16_t)g; rule->has_gap = 1; }
    }
    else if (be_eq_ci(prop, "grid-template-columns"))
    {
        int cols = 0;
        if (be_starts_ci(val, "repeat("))
        {
            const char* p = val + 7;
            while (*p && be_is_ws(*p)) p++;
            while (*p >= '0' && *p <= '9') { cols = cols * 10 + (*p - '0'); p++; }
        }
        else
        {
            const char* p = val;
            int in_tok = 0;
            while (*p != '\0')
            {
                if (be_is_ws(*p)) in_tok = 0;
                else if (!in_tok) { in_tok = 1; cols++; }
                p++;
            }
        }
        if (cols < 1) cols = 1;
        if (cols > 12) cols = 12;
        rule->grid_cols = (uint8_t)cols;
        rule->has_grid_cols = 1;
    }
    else if (be_eq_ci(prop, "position"))
    {
        if (be_starts_ci(val, "fixed"))         { rule->position = BE_POS_FIXED; rule->has_pos = 1; }
        else if (be_starts_ci(val, "absolute")) { rule->position = BE_POS_ABSOLUTE; rule->has_pos = 1; }
        else if (be_starts_ci(val, "relative")) { rule->position = BE_POS_RELATIVE; rule->has_pos = 1; }
        else                                    { rule->position = BE_POS_STATIC; rule->has_pos = 1; }
    }
    else if (be_eq_ci(prop, "top"))
    {
        rule->pos_top = (int16_t)be_parse_px(val);
        rule->has_top = 1;
    }
    else if (be_eq_ci(prop, "left"))
    {
        rule->pos_left = (int16_t)be_parse_px(val);
        rule->has_left = 1;
    }
    else if (be_eq_ci(prop, "right"))
    {
        rule->pos_right = (int16_t)be_parse_px(val);
        rule->has_right = 1;
    }
    else if (be_eq_ci(prop, "bottom"))
    {
        rule->pos_bottom = (int16_t)be_parse_px(val);
        rule->has_bottom = 1;
    }
    else if (be_eq_ci(prop, "z-index") || be_eq_ci(prop, "zIndex"))
    {
        int z = be_parse_px(val);
        if (z < -100) z = -100;
        if (z > 1000) z = 1000;
        rule->z_index = (int16_t)z;
        rule->has_z = 1;
    }
}

static void be_store_css_var(be_engine_t* eng, const char* name, const char* val)
{
    if (!eng || !name || !val || name[0] != '-' || name[1] != '-') return;
    for (int32_t i = 0; i < eng->css_var_count; i++)
    {
        if (strcmp(eng->css_vars[i].name, name) == 0)
        {
            size_t vl = strlen(val);
            if (vl >= sizeof(eng->css_vars[i].value)) vl = sizeof(eng->css_vars[i].value) - 1;
            memcpy(eng->css_vars[i].value, val, vl);
            eng->css_vars[i].value[vl] = '\0';
            return;
        }
    }
    if (eng->css_var_count >= 64) return;
    int32_t idx = eng->css_var_count++;
    size_t nl = strlen(name);
    if (nl >= sizeof(eng->css_vars[idx].name)) nl = sizeof(eng->css_vars[idx].name) - 1;
    memcpy(eng->css_vars[idx].name, name, nl);
    eng->css_vars[idx].name[nl] = '\0';
    size_t vl = strlen(val);
    if (vl >= sizeof(eng->css_vars[idx].value)) vl = sizeof(eng->css_vars[idx].value) - 1;
    memcpy(eng->css_vars[idx].value, val, vl);
    eng->css_vars[idx].value[vl] = '\0';
}

static void be_resolve_css_var(const be_engine_t* eng, const char* in, char* out, size_t out_size)
{
    if (!out || out_size == 0) return;
    out[0] = '\0';
    if (!in) return;
    if (!eng || !be_starts_ci(in, "var("))
    {
        size_t l = strlen(in);
        if (l >= out_size) l = out_size - 1;
        memcpy(out, in, l);
        out[l] = '\0';
        return;
    }

    const char* p = in + 4;
    while (*p && be_is_ws(*p)) p++;
    char vname[32];
    size_t ni = 0;
    while (*p && *p != ',' && *p != ')' && !be_is_ws(*p) && ni + 1 < sizeof(vname))
        vname[ni++] = *p++;
    vname[ni] = '\0';

    while (*p && be_is_ws(*p)) p++;
    const char* fb = NULL;
    size_t fblen = 0;
    if (*p == ',')
    {
        p++;
        while (*p && be_is_ws(*p)) p++;
        fb = p;
        const char* endp = p;
        int depth = 0;
        while (*endp)
        {
            if (*endp == '(') depth++;
            else if (*endp == ')')
            {
                if (depth == 0) break;
                depth--;
            }
            endp++;
        }
        while (endp > fb && be_is_ws(endp[-1])) endp--;
        fblen = (size_t)(endp - fb);
    }

    for (int32_t i = 0; i < eng->css_var_count; i++)
    {
        if (strcmp(eng->css_vars[i].name, vname) == 0)
        {
            size_t vl = strlen(eng->css_vars[i].value);
            if (vl >= out_size) vl = out_size - 1;
            memcpy(out, eng->css_vars[i].value, vl);
            out[vl] = '\0';
            return;
        }
    }

    if (fb && fblen > 0)
    {
        if (fblen >= out_size) fblen = out_size - 1;
        memcpy(out, fb, fblen);
        out[fblen] = '\0';
    }
    else
    {
        size_t l = strlen(in);
        if (l >= out_size) l = out_size - 1;
        memcpy(out, in, l);
        out[l] = '\0';
    }
}

static void be_parse_decl_list(be_engine_t* eng, be_css_rule_t* rule, const char* decls, size_t len)
{
    const char* p = decls;
    const char* end = decls + len;
    while (p < end)
    {
        while (p < end && be_is_ws(*p)) p++;
        const char* ps = p;
        while (p < end && *p != ':' && *p != ';') p++;
        if (p >= end || *p != ':') { p++; continue; }
        char prop[32];
        size_t plen = (size_t)(p - ps);
        while (plen > 0 && be_is_ws(ps[plen - 1])) plen--;
        if (plen >= sizeof(prop)) plen = sizeof(prop) - 1;
        memcpy(prop, ps, plen);
        prop[plen] = '\0';
        p++; /* skip ':' */
        while (p < end && be_is_ws(*p)) p++;
        const char* vs = p;
        while (p < end && *p != ';') p++;
        char val[96];
        size_t vlen = (size_t)(p - vs);
        while (vlen > 0 && be_is_ws(vs[vlen - 1])) vlen--;
        if (vlen >= sizeof(val)) vlen = sizeof(val) - 1;
        memcpy(val, vs, vlen);
        val[vlen] = '\0';
        /* !important son ekini temizle */
        if (vlen >= 10 && be_eq_ci(val + vlen - 10, "!important"))
        {
            vlen -= 10;
            while (vlen > 0 && be_is_ws(val[vlen - 1])) vlen--;
            val[vlen] = '\0';
        }
        if (plen > 0 && vlen > 0)
        {
            if (prop[0] == '-' && prop[1] == '-')
            {
                be_store_css_var(eng, prop, val);
            }
            else
            {
                char resolved[96];
                be_resolve_css_var(eng, val, resolved, sizeof(resolved));
                be_apply_decl(rule, prop, resolved);
            }
        }
        if (p < end && *p == ';') p++;
    }
}

static uint16_t be_calc_specificity(const char* sel)
{
    uint16_t spec = 0;
    const char* p = sel;
    if (*p == '#') return 100;
    if (*p == '.') return 10;
    spec = 1;
    while (*p != '\0')
    {
        if (*p == '#') spec += 100;
        else if (*p == '.') spec += 10;
        p++;
    }
    return spec;
}

void be_parse_css(be_engine_t* eng, const char* css, size_t len)
{
    if (!eng || !css || len == 0) return;
    const char* p = css;
    const char* end = css + len;
    while (p < end && eng->css_rule_count < BE_MAX_CSS_RULES)
    {
        /* CSS yorum /* ... */
        if (p + 1 < end && p[0] == '/' && p[1] == '*')
        {
            p += 2;
            while (p + 1 < end && !(p[0] == '*' && p[1] == '/')) p++;
            p += (p + 1 < end) ? 2 : 1;
            continue;
        }
        while (p < end && be_is_ws(*p)) p++;
        if (p >= end) break;

        /* @ kurallari: @charset / @import atla; @media / @layer / @supports icini ozyinelemeli ayristir */
        if (*p == '@')
        {
            const char* at_start = p;
            while (p < end && *p != '{' && *p != ';') p++;
            if (p >= end) break;
            if (*p == ';') { p++; continue; }
            size_t hdr_len = (size_t)(p - at_start);
            int is_group = (hdr_len >= 6 &&
                            (be_starts_ci(at_start, "@media") ||
                             be_starts_ci(at_start, "@supports") ||
                             be_starts_ci(at_start, "@layer") ||
                             be_starts_ci(at_start, "@container")));
            p++; /* skip '{' */
            const char* inner_start = p;
            int depth = 1;
            while (p < end && depth > 0)
            {
                if (p + 1 < end && p[0] == '/' && p[1] == '*')
                {
                    p += 2;
                    while (p + 1 < end && !(p[0] == '*' && p[1] == '/')) p++;
                    p += (p + 1 < end) ? 2 : 1;
                    continue;
                }
                if (*p == '{') depth++;
                else if (*p == '}') depth--;
                p++;
            }
            size_t inner_len = (depth == 0 && p > inner_start) ? (size_t)(p - 1 - inner_start) : 0;
            if (is_group && inner_len > 0)
                be_parse_css(eng, inner_start, inner_len);
            continue;
        }

        const char* sel_start = p;
        while (p < end && *p != '{' && *p != '}') p++;
        if (p >= end || *p == '}') { p++; continue; }
        const char* sel_end = p;
        p++; /* skip '{' */
        const char* body_start = p;
        int depth = 1;
        while (p < end && depth > 0)
        {
            if (*p == '{') depth++;
            else if (*p == '}') depth--;
            if (depth > 0) p++;
        }
        size_t body_len = (size_t)(p - body_start);
        if (p < end && *p == '}') p++;

        /* Virgulle ayrilmis her selector icin ayri CSSOM kurali ekle */
        const char* s = sel_start;
        while (s < sel_end && eng->css_rule_count < BE_MAX_CSS_RULES)
        {
            while (s < sel_end && (be_is_ws(*s) || *s == ',')) s++;
            const char* one_s = s;
            while (s < sel_end && *s != ',') s++;
            size_t slen = (size_t)(s - one_s);
            while (slen > 0 && be_is_ws(one_s[slen - 1])) slen--;
            if (slen == 0 || one_s[0] == '@') continue;
            if (slen >= sizeof(eng->css_rules[0].selector))
                slen = sizeof(eng->css_rules[0].selector) - 1;
            be_css_rule_t* rule = &eng->css_rules[eng->css_rule_count++];
            memset(rule, 0, sizeof(*rule));
            memcpy(rule->selector, one_s, slen);
            rule->selector[slen] = '\0';
            rule->specificity = be_calc_specificity(rule->selector);
            be_parse_decl_list(eng, rule, body_start, body_len);
        }
    }
}

/* ==================== ASAMA 2A: HTML Tokenizer & Parser -> DOM ==================== */

static int32_t be_dom_alloc(be_engine_t* eng, uint8_t type)
{
    if (eng->dom_count >= BE_MAX_DOM_NODES) return -1;
    int32_t idx = eng->dom_count++;
    be_node_t* n = &eng->dom[idx];
    memset(n, 0, sizeof(*n));
    n->type = type;
    n->parent = -1;
    n->first_child = -1;
    n->last_child = -1;
    n->next_sibling = -1;
    n->shadow_root = -1;
    return idx;
}

static void be_dom_append(be_engine_t* eng, int32_t parent_idx, int32_t child_idx)
{
    if (parent_idx < 0 || child_idx < 0) return;
    be_node_t* p = &eng->dom[parent_idx];
    be_node_t* c = &eng->dom[child_idx];
    c->parent = parent_idx;
    if (p->first_child < 0) p->first_child = child_idx;
    else eng->dom[p->last_child].next_sibling = child_idx;
    p->last_child = child_idx;
}

static int be_is_void_tag(const char* tag)
{
    return (be_eq_ci(tag, "br") || be_eq_ci(tag, "hr") || be_eq_ci(tag, "img") ||
            be_eq_ci(tag, "input") || be_eq_ci(tag, "meta") || be_eq_ci(tag, "link") ||
            be_eq_ci(tag, "source") || be_eq_ci(tag, "area") || be_eq_ci(tag, "base") ||
            be_eq_ci(tag, "embed") || be_eq_ci(tag, "param") || be_eq_ci(tag, "col"));
}

static int be_parse_dim_attr(const char* s)
{
    int v = 0;
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; }
    return (v > 0 && v < 4096) ? v : 0;
}

void be_parse_html(be_engine_t* eng, const char* html)
{
    if (!eng || !html) return;

    int32_t doc_idx = be_dom_alloc(eng, BE_NODE_DOCUMENT);
    strcpy(eng->dom[doc_idx].tag, "#document");
    int32_t cur = doc_idx;

    const char* p = html;
    char text_buf[512];
    int tlen = 0;

    while (*p != '\0' && eng->dom_count < BE_MAX_DOM_NODES - 2)
    {
        /* HTML comment <!-- ... --> */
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
            /* Once birikmis metin dugumunu ekle */
            if (tlen > 0)
            {
                int32_t tn = be_dom_alloc(eng, BE_NODE_TEXT);
                if (tn >= 0)
                {
                    eng->dom[tn].text_off = (int32_t)be_pool_store(eng, text_buf, (size_t)tlen);
                    eng->dom[tn].text_len = (uint16_t)tlen;
                    be_dom_append(eng, cur, tn);
                }
                tlen = 0;
            }

            p++;
            int is_close = 0;
            if (*p == '/') { is_close = 1; p++; }
            p = be_skip_ws(p);

            char tag[16];
            size_t ti = 0;
            while (*p != '\0' && !be_is_ws(*p) && *p != '>' && *p != '/' && ti + 1 < sizeof(tag))
                tag[ti++] = (char)be_tolower((uint8_t)*p++);
            tag[ti] = '\0';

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
            int self_close = (ai > 0 && attrs[ai - 1] == '/');
            if (*p == '>') p++;

            if (tag[0] == '\0') continue;

            /* RAWTEXT: <script> -> script_pool icine kaydet (JS runtime calistiracak) */
            if (be_eq_ci(tag, "script"))
            {
                if (!is_close)
                {
                    const char* s_start = p;
                    while (*p != '\0' && !(*p == '<' && be_starts_ci(p, "</script"))) p++;
                    size_t s_len = (size_t)(p - s_start);
                    if (s_len > 0 && eng->script_count < BE_MAX_SCRIPTS &&
                        eng->script_pool_used + (uint32_t)s_len + 1 < BE_SCRIPT_POOL_SIZE)
                    {
                        uint32_t off = eng->script_pool_used;
                        memcpy(eng->script_pool + off, s_start, s_len);
                        eng->script_pool[off + s_len] = '\0';
                        eng->script_offsets[eng->script_count] = (int32_t)off;
                        eng->script_lens[eng->script_count] = (uint32_t)s_len;
                        eng->script_count++;
                        eng->script_pool_used += (uint32_t)s_len + 1;
                    }
                    if (*p != '\0') { const char* gt = strchr(p, '>'); p = gt ? (gt + 1) : (p + 8); }
                }
                continue;
            }
            /* RAWTEXT: <style> -> dogrudan CSSOM'a isle */
            if (be_eq_ci(tag, "style"))
            {
                if (!is_close)
                {
                    const char* start = p;
                    while (*p != '\0' && !(*p == '<' && be_starts_ci(p, "</style"))) p++;
                    be_parse_css(eng, start, (size_t)(p - start));
                    if (*p != '\0') { const char* gt = strchr(p, '>'); p = gt ? (gt + 1) : (p + 7); }
                }
                continue;
            }
            /* <title> -> dogrudan eng->title'a isle */
            if (be_eq_ci(tag, "title"))
            {
                if (!is_close)
                {
                    size_t oi = 0;
                    while (*p != '\0' && !(*p == '<' && be_starts_ci(p, "</title")) && oi + 1 < sizeof(eng->title))
                    {
                        uint8_t c = (uint8_t)*p++;
                        if ((c == 0xC3 || c == 0xC4 || c == 0xC5) && *p != '\0')
                        {
                            char tr = be_utf8_tr_to_ascii(c, (uint8_t)*p);
                            if (tr) { p++; eng->title[oi++] = tr; continue; }
                        }
                        if (c == '&') c = (uint8_t)be_decode_entity(&p);
                        if (c == '\r' || c == '\n' || c == '\t') c = ' ';
                        if (c >= 32 && c <= 126) eng->title[oi++] = (char)c;
                    }
                    eng->title[oi] = '\0';
                    const char* gt = strchr(p, '>');
                    if (gt) p = gt + 1;
                }
                continue;
            }

            if (is_close)
            {
                /* Eslesen ata dugumune cik (forgiving HTML5) */
                int32_t scan = cur;
                while (scan > 0)
                {
                    if (be_eq_ci(eng->dom[scan].tag, tag))
                    {
                        cur = eng->dom[scan].parent;
                        if (cur < 0) cur = doc_idx;
                        break;
                    }
                    scan = eng->dom[scan].parent;
                }
                continue;
            }

            /* <body> acildiginda <head> icinden cik */
            if (be_eq_ci(tag, "body"))
            {
                int32_t scan = cur;
                while (scan > 0)
                {
                    if (be_eq_ci(eng->dom[scan].tag, "head"))
                    {
                        cur = eng->dom[scan].parent;
                        if (cur < 0) cur = doc_idx;
                        break;
                    }
                    scan = eng->dom[scan].parent;
                }
            }

            int32_t el = be_dom_alloc(eng, BE_NODE_ELEMENT);
            if (el < 0) break;
            be_node_t* n = &eng->dom[el];
            strncpy(n->tag, tag, sizeof(n->tag) - 1);
            be_get_attr(attrs, "id", n->id, sizeof(n->id));
            be_get_attr(attrs, "class", n->cls, sizeof(n->cls));
            be_get_attr(attrs, "href", n->href, sizeof(n->href));
            be_get_attr(attrs, "src", n->src, sizeof(n->src));
            be_get_attr(attrs, "action", n->action, sizeof(n->action));
            be_get_attr(attrs, "name", n->name, sizeof(n->name));
            be_get_attr(attrs, "method", n->method, sizeof(n->method));
            be_get_attr(attrs, "target", n->target, sizeof(n->target));
            be_get_attr(attrs, "title", n->title_attr, sizeof(n->title_attr));
            be_get_attr(attrs, "alt", n->alt, sizeof(n->alt));
            be_get_attr(attrs, "value", n->val, sizeof(n->val));
            be_get_attr(attrs, "placeholder", n->placeholder, sizeof(n->placeholder));
            be_get_attr(attrs, "style", n->style_attr, sizeof(n->style_attr));
            be_get_attr(attrs, "type", n->input_type, sizeof(n->input_type));
            if (be_contains_ci(attrs, "open"))
                n->is_open = 1U;
            char wb[12], hb[12];
            if (be_get_attr(attrs, "width", wb, sizeof(wb))) n->attr_w = (uint16_t)be_parse_dim_attr(wb);
            if (be_get_attr(attrs, "height", hb, sizeof(hb))) n->attr_h = (uint16_t)be_parse_dim_attr(hb);

            be_dom_append(eng, cur, el);

            if (!be_is_void_tag(tag) && !self_close)
                cur = el;
            continue;
        }

        uint8_t c = (uint8_t)*p++;
        if ((c == 0xC3 || c == 0xC4 || c == 0xC5) && *p != '\0')
        {
            char tr = be_utf8_tr_to_ascii(c, (uint8_t)*p);
            if (tr) { p++; c = (uint8_t)tr; }
        }
        else if (c == '&')
        {
            c = (uint8_t)be_decode_entity(&p);
        }
        if (c == '\r' || c == '\n' || c == '\t') c = ' ';
        if (c < 32 || c > 126) continue;
        if (c == ' ' && tlen > 0 && text_buf[tlen - 1] == ' ') continue;

        text_buf[tlen++] = (char)c;
        if (tlen >= (int)sizeof(text_buf) - 1)
        {
            int32_t tn = be_dom_alloc(eng, BE_NODE_TEXT);
            if (tn >= 0)
            {
                eng->dom[tn].text_off = (int32_t)be_pool_store(eng, text_buf, (size_t)tlen);
                eng->dom[tn].text_len = (uint16_t)tlen;
                be_dom_append(eng, cur, tn);
            }
            tlen = 0;
        }
    }

    if (tlen > 0)
    {
        int32_t tn = be_dom_alloc(eng, BE_NODE_TEXT);
        if (tn >= 0)
        {
            eng->dom[tn].text_off = (int32_t)be_pool_store(eng, text_buf, (size_t)tlen);
            eng->dom[tn].text_len = (uint16_t)tlen;
            be_dom_append(eng, cur, tn);
        }
    }
}

/* ==================== ASAMA 3: Stil Eslestirme -> Render Tree ==================== */

static int be_selector_matches(const be_node_t* node, const char* sel)
{
    if (!node || node->type != BE_NODE_ELEMENT || !sel || sel[0] == '\0') return 0;

    /* Descendant/child combinator varsa en sagdaki basit seciciyi al (orn. "div a", ".nav > span") */
    const char* p = sel;
    const char* last = sel;
    while (*p != '\0')
    {
        if (*p == ' ' || *p == '\t' || *p == '>' || *p == '+' || *p == '~')
        {
            while (*p == ' ' || *p == '\t' || *p == '>' || *p == '+' || *p == '~') p++;
            if (*p != '\0') last = p;
            continue;
        }
        p++;
    }

    char simple[48];
    size_t slen = 0;
    while (last[slen] != '\0' && slen + 1 < sizeof(simple))
    {
        simple[slen] = last[slen];
        slen++;
    }
    simple[slen] = '\0';

    /* Pseudo-siniflari (:hover, :focus, :before vb.) ayikla */
    char* colon = strchr(simple, ':');
    if (colon != NULL)
    {
        if (be_starts_ci(colon, ":hover") || be_starts_ci(colon, ":active") ||
            be_starts_ci(colon, ":focus") || be_starts_ci(colon, "::"))
            return 0;
        *colon = '\0';
    }
    if (simple[0] == '\0') return 0;
    if (strcmp(simple, "*") == 0) return 1;

    /* Attribute secici kontrolu (orn. input[type="text"]) */
    char* brk = strchr(simple, '[');
    char attr_type[24];
    attr_type[0] = '\0';
    if (brk != NULL)
    {
        const char* tp = brk + 1;
        if (be_starts_ci(tp, "type="))
        {
            tp += 5;
            if (*tp == '"' || *tp == '\'') tp++;
            size_t ti = 0;
            while (*tp && *tp != '"' && *tp != '\'' && *tp != ']' && ti + 1 < sizeof(attr_type))
                attr_type[ti++] = *tp++;
            attr_type[ti] = '\0';
        }
        *brk = '\0';
    }
    if (attr_type[0] != '\0' && !be_eq_ci(node->input_type, attr_type))
        return 0;

    if (simple[0] == '\0') return (attr_type[0] != '\0');
    if (simple[0] == '#') return (node->id[0] != '\0' && be_eq_ci(node->id, simple + 1));
    if (simple[0] == '.')
    {
        /* Coklu sinif secici (.a.b) */
        const char* cp = simple;
        while (*cp == '.')
        {
            cp++;
            char cls_one[32];
            size_t ci = 0;
            while (*cp && *cp != '.' && *cp != '#' && ci + 1 < sizeof(cls_one))
                cls_one[ci++] = *cp++;
            cls_one[ci] = '\0';
            if (cls_one[0] == '\0' || !be_class_contains(node->cls, cls_one))
                return 0;
        }
        return 1;
    }

    char* dot = strchr(simple, '.');
    if (dot != NULL)
    {
        size_t tlen = (size_t)(dot - simple);
        if (strlen(node->tag) != tlen) return 0;
        for (size_t i = 0; i < tlen; i++)
            if (be_tolower((uint8_t)node->tag[i]) != be_tolower((uint8_t)simple[i])) return 0;
        return be_class_contains(node->cls, dot + 1);
    }
    return be_eq_ci(node->tag, simple);
}

static int be_selector_matches_dom(const be_engine_t* eng, int32_t dom_idx, const char* sel)
{
    if (!eng || dom_idx < 0 || dom_idx >= eng->dom_count || !sel || sel[0] == '\0') return 0;
    const be_node_t* node = &eng->dom[dom_idx];
    if (!be_selector_matches(node, sel)) return 0;

    /* Combinator (" " veya ">") varsa ust dugum (ancestor/parent) kontrolu yap */
    size_t len = strlen(sel);
    char buf[48];
    if (len >= sizeof(buf)) len = sizeof(buf) - 1;
    memcpy(buf, sel, len);
    buf[len] = '\0';

    /* Sondan geriye bosluk/combinator ara */
    int32_t cur_idx = dom_idx;
    while (len > 0)
    {
        /* Sondaki bosluklari atla */
        while (len > 0 && (buf[len - 1] == ' ' || buf[len - 1] == '\t')) buf[--len] = '\0';
        size_t pos = len;
        while (pos > 0 && buf[pos - 1] != ' ' && buf[pos - 1] != '\t' && buf[pos - 1] != '>') pos--;
        if (pos == 0) break; /* Tek parcali secici, zaten eslesti */

        int is_child = 0;
        size_t sep = pos;
        while (sep > 0 && (buf[sep - 1] == ' ' || buf[sep - 1] == '\t' || buf[sep - 1] == '>'))
        {
            if (buf[sep - 1] == '>') is_child = 1;
            sep--;
        }
        if (sep == 0) break;
        buf[sep] = '\0';
        len = sep;

        /* Bir onceki basit secici parcasini bul */
        size_t prev_start = sep;
        while (prev_start > 0 && buf[prev_start - 1] != ' ' && buf[prev_start - 1] != '\t' && buf[prev_start - 1] != '>')
            prev_start--;
        const char* anc_sel = buf + prev_start;

        int32_t p_idx = eng->dom[cur_idx].parent;
        if (is_child)
        {
            if (p_idx < 0 || p_idx >= eng->dom_count) return 0;
            if (!be_selector_matches(&eng->dom[p_idx], anc_sel)) return 0;
            cur_idx = p_idx;
        }
        else
        {
            int found = 0;
            while (p_idx >= 0 && p_idx < eng->dom_count)
            {
                if (be_selector_matches(&eng->dom[p_idx], anc_sel))
                {
                    cur_idx = p_idx;
                    found = 1;
                    break;
                }
                p_idx = eng->dom[p_idx].parent;
            }
            if (!found) return 0;
        }
    }
    return 1;
}

static void be_merge_rule(be_computed_style_t* st, const be_css_rule_t* r)
{
    if (r->has_display)     st->display = r->display;
    if (r->has_color)       st->color = r->color;
    if (r->has_bg)          { st->bg_color = r->bg_color; st->has_bg = 1; }
    if (r->has_bg_grad)     { st->bg_color2 = r->bg_color2; st->has_bg_grad = 1; }
    if (r->border_none)     { st->has_border = 0; st->border_w = 0; }
    else if (r->has_border) { st->border_color = r->border_color; st->border_w = r->border_w; st->has_border = 1; }
    if (r->has_radius)      st->border_radius = r->border_radius;
    if (r->has_margin)      { st->margin_t = r->margin_t; st->margin_r = r->margin_r; st->margin_b = r->margin_b; st->margin_l = r->margin_l; }
    if (r->margin_auto_x)   st->margin_auto_x = 1;
    if (r->has_pad)         { st->pad_t = r->pad_t; st->pad_r = r->pad_r; st->pad_b = r->pad_b; st->pad_l = r->pad_l; }
    if (r->width_px > 0)    st->width_px = r->width_px;
    if (r->width_pct > 0)   st->width_pct = r->width_pct;
    if (r->max_width_px > 0) st->max_width_px = r->max_width_px;
    if (r->height_px > 0)   st->height_px = r->height_px;
    if (r->min_height_px > 0) st->min_height_px = r->min_height_px;
    if (r->has_scale)       st->font_scale = r->font_scale;
    if (r->bold)            st->bold = 1;
    if (r->italic)          st->italic = 1;
    if (r->underline)       st->underline = 1;
    if (r->strike)          st->strike = 1;
    if (r->has_align)       st->text_align = r->text_align;
    if (r->has_flex_dir)    st->flex_dir = r->flex_dir;
    if (r->has_justify)     st->justify = r->justify;
    if (r->has_align_items) st->align_items = r->align_items;
    if (r->has_flex_wrap)   st->flex_wrap = r->flex_wrap;
    if (r->has_flex_grow)   st->flex_grow = r->flex_grow;
    if (r->has_gap)         st->gap = r->gap;
    if (r->has_pos)         st->position = r->position;
    if (r->has_top)         { st->pos_top = r->pos_top; st->has_top = 1; }
    if (r->has_left)        { st->pos_left = r->pos_left; st->has_left = 1; }
    if (r->has_right)       { st->pos_right = r->pos_right; st->has_right = 1; }
    if (r->has_bottom)      { st->pos_bottom = r->pos_bottom; st->has_bottom = 1; }
    if (r->has_z)           st->z_index = r->z_index;
    if (r->has_grid_cols)   st->grid_cols = r->grid_cols;
}

static int be_is_skipped_element(const char* tag)
{
    return (be_eq_ci(tag, "head") || be_eq_ci(tag, "script") || be_eq_ci(tag, "style") ||
            be_eq_ci(tag, "meta") || be_eq_ci(tag, "link") || be_eq_ci(tag, "title") ||
            be_eq_ci(tag, "svg"));
}

static int be_is_default_inline(const char* tag)
{
    return (be_eq_ci(tag, "span") || be_eq_ci(tag, "a") || be_eq_ci(tag, "b") ||
            be_eq_ci(tag, "strong") || be_eq_ci(tag, "i") || be_eq_ci(tag, "em") ||
            be_eq_ci(tag, "u") || be_eq_ci(tag, "s") || be_eq_ci(tag, "del") ||
            be_eq_ci(tag, "code") || be_eq_ci(tag, "mark") || be_eq_ci(tag, "small") ||
            be_eq_ci(tag, "label") || be_eq_ci(tag, "font") || be_eq_ci(tag, "button") ||
            be_eq_ci(tag, "input"));
}

static void be_compute_style(be_engine_t* eng, const be_node_t* dom,
                             const be_computed_style_t* parent,
                             be_computed_style_t* out)
{
    memset(out, 0, sizeof(*out));
    /* Kalitim (Inheritance) */
    out->color = parent ? parent->color : 0xFF1F2937U;
    out->font_scale = parent ? parent->font_scale : 1;
    out->bold = parent ? parent->bold : 0;
    out->italic = parent ? parent->italic : 0;
    out->underline = parent ? parent->underline : 0;
    out->strike = parent ? parent->strike : 0;
    out->text_align = parent ? parent->text_align : 0;
    out->link_idx = parent ? parent->link_idx : -1;

    if (dom->type == BE_NODE_TEXT)
    {
        out->display = BE_DISPLAY_INLINE;
        return;
    }

    const char* t = dom->tag;
    out->display = be_is_default_inline(t) ? BE_DISPLAY_INLINE : BE_DISPLAY_BLOCK;

    /* HTML5 varsayilan stilleri */
    int parent_is_default = (parent == NULL || parent->color == 0xFF1F2937U);
    if (be_eq_ci(t, "h1")) { out->font_scale = 3; out->bold = 1; if (parent_is_default) out->color = 0xFF0F2C59U; out->margin_t = 8; out->margin_b = 6; }
    else if (be_eq_ci(t, "h2")) { out->font_scale = 2; out->bold = 1; if (parent_is_default) out->color = 0xFF1E3A8AU; out->margin_t = 6; out->margin_b = 5; }
    else if (be_eq_ci(t, "h3") || be_eq_ci(t, "h4") || be_eq_ci(t, "h5") || be_eq_ci(t, "h6"))
    { out->font_scale = 1; out->bold = 1; if (parent_is_default) out->color = 0xFF1D4ED8U; out->margin_t = 5; out->margin_b = 3; }
    else if (be_eq_ci(t, "p")) { out->margin_t = 4; out->margin_b = 6; }
    else if (be_eq_ci(t, "b") || be_eq_ci(t, "strong")) { out->bold = 1; }
    else if (be_eq_ci(t, "i") || be_eq_ci(t, "em")) { out->italic = 1; }
    else if (be_eq_ci(t, "u")) { out->underline = 1; }
    else if (be_eq_ci(t, "s") || be_eq_ci(t, "del")) { out->strike = 1; }
    else if (be_eq_ci(t, "mark")) { out->bg_color = 0xFFFEF08AU; out->has_bg = 1; }
    else if (be_eq_ci(t, "code") || be_eq_ci(t, "kbd"))
    { out->bg_color = 0xFFF1F5F9U; out->has_bg = 1; out->color = 0xFFBE123CU; }
    else if (be_eq_ci(t, "pre"))
    { out->bg_color = 0xFFF1F5F9U; out->has_bg = 1; out->border_color = 0xFFCBD5E1U; out->border_w = 1; out->has_border = 1; out->pad_t = out->pad_b = 6; out->pad_l = out->pad_r = 8; out->margin_t = out->margin_b = 4; }
    else if (be_eq_ci(t, "blockquote"))
    { out->color = 0xFF475569U; out->margin_l = 16; out->margin_t = out->margin_b = 4; out->pad_l = 8; out->border_color = 0xFF3B82F6U; out->border_w = 3; out->has_border = 1; }
    else if (be_eq_ci(t, "ul") || be_eq_ci(t, "ol"))
    { out->margin_l = 20; out->margin_t = out->margin_b = 4; out->is_list_ol = (uint8_t)be_eq_ci(t, "ol"); }
    else if (be_eq_ci(t, "li"))
    { out->is_list_item = 1; out->margin_b = 2; }
    else if (be_eq_ci(t, "center"))
    { out->text_align = 1; }
    else if (be_eq_ci(t, "button"))
    { out->bg_color = 0xFF2563EBU; out->has_bg = 1; out->color = 0xFFFFFFFFU; out->bold = 1; out->pad_t = out->pad_b = 4; out->pad_l = out->pad_r = 10; out->border_color = 0xFF1D4ED8U; out->border_w = 1; out->has_border = 1; }
    else if (be_eq_ci(t, "details"))
    { out->border_color = 0xFFCBD5E1U; out->border_w = 1; out->has_border = 1; out->pad_t = out->pad_b = 4; out->pad_l = out->pad_r = 14; out->margin_t = out->margin_b = 4; out->bg_color = 0xFFF8FAFCEU; out->has_bg = 1; }
    else if (be_eq_ci(t, "summary"))
    { out->bold = 1; out->color = 0xFF1E293BU; out->pad_t = out->pad_b = 2; }
    else if (be_eq_ci(t, "dialog"))
    {
        if (!dom->is_open) { out->display = BE_DISPLAY_NONE; return; }
        out->bg_color = 0xFFFFFFFFU; out->has_bg = 1; out->border_color = 0xFF2563EBU; out->border_w = 2; out->has_border = 1; out->pad_t = out->pad_b = 10; out->pad_l = out->pad_r = 12; out->margin_t = out->margin_b = 6;
    }
    else if (be_eq_ci(t, "th"))
    { out->bold = 1; out->bg_color = 0xFFF1F5F9U; out->has_bg = 1; out->border_color = 0xFFCBD5E1U; out->border_w = 1; out->has_border = 1; out->pad_t = out->pad_b = 4; out->pad_l = out->pad_r = 6; }
    else if (be_eq_ci(t, "td"))
    { out->border_color = 0xFFE2E8F0U; out->border_w = 1; out->has_border = 1; out->pad_t = out->pad_b = 4; out->pad_l = out->pad_r = 6; }
    else if (be_eq_ci(t, "textarea") || be_eq_ci(t, "select"))
    { out->bg_color = 0xFFFFFFFFU; out->has_bg = 1; out->border_color = 0xFFCBD5E1U; out->border_w = 1; out->has_border = 1; out->pad_t = out->pad_b = 4; out->pad_l = out->pad_r = 6; }
    else if (be_eq_ci(t, "a") && dom->href[0] != '\0')
    {
        int li = be_add_link(eng, dom->href);
        if (li >= 0) { out->link_idx = (int16_t)li; out->color = 0xFF1D4ED8U; out->underline = 1; }
    }
    else if (be_eq_ci(t, "input") && be_eq_ci(dom->input_type, "hidden"))
    {
        out->display = BE_DISPLAY_NONE;
        return;
    }

    /* CSSOM kurallarini ozgulluk (specificity) sirasiyla uygula: tag(1) -> .class(10) -> #id(100) */
    for (int pass = 0; pass < 3; pass++)
    {
        for (int32_t i = 0; i < eng->css_rule_count; i++)
        {
            const be_css_rule_t* r = &eng->css_rules[i];
            int grp = (r->specificity >= 100) ? 2 : (r->specificity >= 10) ? 1 : 0;
            if (grp != pass) continue;
            if (be_selector_matches_dom(eng, (int32_t)(dom - eng->dom), r->selector))
                be_merge_rule(out, r);
        }
    }

    /* Satir ici style="..." her zaman en yuksek oncelige sahiptir */
    if (dom->style_attr[0] != '\0')
    {
        be_css_rule_t inline_r;
        memset(&inline_r, 0, sizeof(inline_r));
        be_parse_decl_list(eng, &inline_r, dom->style_attr, strlen(dom->style_attr));
        be_merge_rule(out, &inline_r);
    }

    if ((be_eq_ci(t, "body") || be_eq_ci(t, "html")) && out->has_bg)
        eng->page_bg = out->bg_color;
}

static int32_t be_render_alloc(be_engine_t* eng, int32_t dom_idx, const be_computed_style_t* st)
{
    if (eng->render_count >= BE_MAX_RENDER_NODES) return -1;
    int32_t ridx = eng->render_count++;
    be_render_node_t* rn = &eng->render[ridx];
    memset(rn, 0, sizeof(*rn));
    rn->dom_idx = dom_idx;
    rn->style = *st;
    rn->parent = -1;
    rn->first_child = -1;
    rn->last_child = -1;
    rn->next_sibling = -1;
    return ridx;
}

static void be_render_append(be_engine_t* eng, int32_t parent_r, int32_t child_r)
{
    if (parent_r < 0 || child_r < 0) return;
    be_render_node_t* p = &eng->render[parent_r];
    be_render_node_t* c = &eng->render[child_r];
    c->parent = parent_r;
    if (p->first_child < 0) p->first_child = child_r;
    else eng->render[p->last_child].next_sibling = child_r;
    p->last_child = child_r;
}

static int32_t be_build_rt_rec(be_engine_t* eng, int32_t dom_idx,
                               const be_computed_style_t* parent_style,
                               int32_t* ol_counter)
{
    if (dom_idx < 0 || dom_idx >= eng->dom_count) return -1;
    const be_node_t* dn = &eng->dom[dom_idx];

    if (dn->type == BE_NODE_ELEMENT && be_is_skipped_element(dn->tag))
        return -1;

    be_computed_style_t st;
    be_compute_style(eng, dn, parent_style, &st);
    if (st.display == BE_DISPLAY_NONE)
        return -1;

    if (st.is_list_item && ol_counter != NULL && *ol_counter >= 0)
    {
        (*ol_counter)++;
        st.list_num = (int16_t)(*ol_counter);
    }

    int32_t ridx = be_render_alloc(eng, dom_idx, &st);
    if (ridx < 0) return -1;

    int32_t local_ol = (dn->type == BE_NODE_ELEMENT && be_eq_ci(dn->tag, "ol")) ? 0 : -1;
    int32_t* pass_ol = (local_ol >= 0) ? &local_ol : (be_eq_ci(dn->tag, "ul") ? NULL : ol_counter);

    /* Shadow DOM varsa once shadow root alt agacini isle */
    if (dn->shadow_root >= 0)
    {
        int32_t sr = be_build_rt_rec(eng, dn->shadow_root, &st, pass_ol);
        if (sr >= 0) be_render_append(eng, ridx, sr);
    }

    for (int32_t c = dn->first_child; c >= 0; c = eng->dom[c].next_sibling)
    {
        int32_t cr = be_build_rt_rec(eng, c, &st, pass_ol);
        if (cr >= 0) be_render_append(eng, ridx, cr);
    }
    return ridx;
}

void be_build_render_tree(be_engine_t* eng)
{
    if (!eng || eng->dom_count == 0) return;
    eng->render_count = 0;
    eng->render_root = be_build_rt_rec(eng, 0, NULL, NULL);
}

/* ==================== ASAMA 4: Layout / Reflow (Box Model + Flow) ==================== */

static int32_t be_char_w(uint8_t scale) { return (scale >= 3) ? 18 : (scale == 2) ? 12 : 6; }
static int32_t be_line_h(uint8_t scale) { return (scale >= 3) ? 28 : (scale == 2) ? 20 : 14; }

static void be_shift_subtree(be_engine_t* eng, int32_t ridx, int32_t dx, int32_t dy)
{
    if (ridx < 0 || (dx == 0 && dy == 0)) return;
    be_render_node_t* rn = &eng->render[ridx];
    rn->x += dx;
    rn->y += dy;
    rn->content_x += dx;
    rn->content_y += dy;
    for (int32_t ch = rn->first_child; ch >= 0; ch = eng->render[ch].next_sibling)
        be_shift_subtree(eng, ch, dx, dy);
}

static void be_align_block_children(be_engine_t* eng, int32_t ridx,
                                    int32_t cx, int32_t cw, uint8_t align)
{
    if (align == 0) return;
    be_render_node_t* rn = &eng->render[ridx];
    int32_t line_start = rn->first_child;
    while (line_start >= 0)
    {
        int32_t ly = eng->render[line_start].y;
        int32_t min_x = 0x7FFFFFFF;
        int32_t max_x = -0x7FFFFFFF;
        int32_t cur = line_start;
        while (cur >= 0)
        {
            be_render_node_t* cn = &eng->render[cur];
            if (cur != line_start && cn->y > ly + 6)
                break;
            if (cn->w > 0)
            {
                if (cn->x < min_x) min_x = cn->x;
                if (cn->x + cn->w > max_x) max_x = cn->x + cn->w;
            }
            cur = cn->next_sibling;
        }
        if (max_x > min_x)
        {
            int32_t run_w = max_x - min_x;
            int32_t free_w = cw - run_w;
            if (free_w > 0)
            {
                int32_t dx = (align == 1) ? (cx + free_w / 2 - min_x)
                                          : (cx + free_w - min_x);
                int32_t it = line_start;
                while (it >= 0 && it != cur)
                {
                    be_shift_subtree(eng, it, dx, 0);
                    it = eng->render[it].next_sibling;
                }
            }
        }
        line_start = cur;
    }
}

static void be_layout_node(be_engine_t* eng, int32_t ridx,
                           int32_t x, int32_t y, int32_t avail_w,
                           int32_t* inline_x, int32_t* inline_y, int32_t* inline_lh)
{
    be_render_node_t* rn = &eng->render[ridx];
    const be_node_t* dn = &eng->dom[rn->dom_idx];
    be_computed_style_t* s = &rn->style;

    /* Void / replaced element ozel yerlesimleri */
    if (dn->type == BE_NODE_ELEMENT && be_eq_ci(dn->tag, "br"))
    {
        *inline_y += (*inline_lh > 0) ? *inline_lh : be_line_h(s->font_scale);
        *inline_x = x;
        *inline_lh = 0;
        rn->x = x; rn->y = *inline_y; rn->w = 0; rn->h = 0;
        return;
    }
    if (dn->type == BE_NODE_ELEMENT && be_eq_ci(dn->tag, "hr"))
    {
        if (*inline_x > x) { *inline_y += (*inline_lh > 0 ? *inline_lh : 14) + 4; *inline_x = x; *inline_lh = 0; }
        rn->x = x; rn->y = *inline_y + 4; rn->w = avail_w; rn->h = 1;
        *inline_y += 12;
        return;
    }
    if (dn->type == BE_NODE_ELEMENT && be_eq_ci(dn->tag, "img"))
    {
        if (*inline_x > x) { *inline_y += (*inline_lh > 0 ? *inline_lh : 14) + 4; *inline_x = x; *inline_lh = 0; }
        int32_t bw = 0, bh = 0;
        if (s->width_px > 0) bw = s->width_px;
        else if (dn->attr_w > 0) bw = (int32_t)dn->attr_w;
        else bw = (dn->alt[0] ? (int32_t)strlen(dn->alt) : 6) * 6 + 48;
        if (s->height_px > 0) bh = s->height_px;
        else if (dn->attr_h > 0) bh = (int32_t)dn->attr_h;
        else bh = 24;
        if (bw > avail_w) bw = avail_w;
        if (bw < 16) bw = 16;
        if (bh > 400) bh = 400;
        if (bh < 16) bh = 16;
        int32_t bx = x;
        if (s->margin_auto_x && bw < avail_w) bx = x + (avail_w - bw) / 2;
        rn->x = bx; rn->y = *inline_y + 2; rn->w = bw; rn->h = bh;
        *inline_y += bh + 6;
        return;
    }
    if (dn->type == BE_NODE_ELEMENT && be_eq_ci(dn->tag, "input"))
    {
        int32_t bw = (dn->val[0] ? (int32_t)strlen(dn->val) : 18) * 6 + 18;
        if (s->width_pct > 0) bw = avail_w * s->width_pct / 100;
        else if (s->width_px > 0) bw = s->width_px;
        if (s->max_width_px > 0 && bw > s->max_width_px) bw = s->max_width_px;
        if (bw > avail_w) bw = avail_w;
        if (bw < 80) bw = 80;
        int32_t bh = (s->height_px > 0) ? s->height_px : (20 + s->pad_t + s->pad_b);
        if (bh < 20) bh = 20;
        if (bh > 64) bh = 64;
        if (*inline_x + bw > x + avail_w && *inline_x > x)
        { *inline_y += (*inline_lh > 0 ? *inline_lh : bh) + 4; *inline_x = x; *inline_lh = 0; }
        rn->x = *inline_x; rn->y = *inline_y; rn->w = bw; rn->h = bh;
        *inline_x += bw + 6;
        if (*inline_lh < bh + 2) *inline_lh = bh + 2;
        return;
    }

    /* Metin dugumu: Inline akis + kelime kaydirma */
    if (dn->type == BE_NODE_TEXT)
    {
        int32_t cw = be_char_w(s->font_scale);
        int32_t lh = be_line_h(s->font_scale);
        int32_t tw = (int32_t)dn->text_len * cw;
        if (*inline_x + tw > x + avail_w && *inline_x > x && tw < avail_w)
        {
            *inline_y += (*inline_lh > 0 ? *inline_lh : lh);
            *inline_x = x;
            *inline_lh = 0;
        }
        rn->x = *inline_x;
        rn->y = *inline_y;
        rn->w = tw;
        rn->h = lh;
        rn->content_x = rn->x;
        rn->content_y = rn->y;
        rn->content_w = tw;
        rn->content_h = lh;

        if (tw > avail_w && avail_w > cw)
        {
            int32_t cpl = avail_w / cw;
            int32_t lines = (dn->text_len + cpl - 1) / cpl;
            rn->w = avail_w;
            rn->h = lines * lh;
            *inline_y += (lines - 1) * lh;
            *inline_x = x;
            *inline_lh = lh;
        }
        else
        {
            *inline_x += tw;
            if (lh > *inline_lh) *inline_lh = lh;
        }
        return;
    }

    /* FLEXBOX CONTAINER (row / column, wrap, gap, flex-grow, justify-content, align-items) */
    if (s->display == BE_DISPLAY_FLEX || s->display == BE_DISPLAY_INLINE_FLEX)
    {
        if (s->display == BE_DISPLAY_FLEX && *inline_x > x)
        {
            *inline_y += (*inline_lh > 0 ? *inline_lh : 14);
            *inline_x = x;
            *inline_lh = 0;
        }
        int32_t bx = (s->display == BE_DISPLAY_INLINE_FLEX ? *inline_x : x) + s->margin_l;
        int32_t by = *inline_y + s->margin_t;
        int32_t bw = avail_w - s->margin_l - s->margin_r;
        if (s->width_pct > 0) bw = bw * s->width_pct / 100;
        if (s->width_px > 0 && s->width_px < bw) bw = s->width_px;
        if (s->max_width_px > 0 && bw > s->max_width_px) bw = s->max_width_px;
        if (bw < 20) bw = 20;
        if (s->display == BE_DISPLAY_FLEX && s->margin_auto_x && bw < avail_w)
            bx = x + (avail_w - bw) / 2;

        int32_t cx = bx + s->border_w + s->pad_l;
        int32_t cy = by + s->border_w + s->pad_t;
        int32_t cw = bw - (s->border_w * 2) - s->pad_l - s->pad_r;
        if (cw < 16) cw = 16;

        int32_t is_col = (s->flex_dir == BE_FLEX_COL || s->flex_dir == BE_FLEX_COL_REVERSE);
        int32_t gap = (s->gap >= 0) ? s->gap : 0;
        int32_t ch_count = 0;
        int32_t total_grow = 0;
        for (int32_t ch = rn->first_child; ch >= 0; ch = eng->render[ch].next_sibling)
        {
            ch_count++;
            total_grow += eng->render[ch].style.flex_grow;
        }

        int32_t ch_total = 0;
        if (is_col)
        {
            int32_t cur_y = cy;
            for (int32_t ch = rn->first_child; ch >= 0; ch = eng->render[ch].next_sibling)
            {
                int32_t cix = cx, ciy = cur_y, cilh = 0;
                be_layout_node(eng, ch, cx, cur_y, cw, &cix, &ciy, &cilh);
                int32_t item_h = eng->render[ch].h;
                if (item_h < cilh) item_h = cilh;
                cur_y += item_h + gap;
            }
            ch_total = (cur_y > cy) ? (cur_y - cy - gap) : 0;
            if (s->align_items == BE_ALIGN_CENTER || s->align_items == BE_ALIGN_END)
            {
                for (int32_t ch = rn->first_child; ch >= 0; ch = eng->render[ch].next_sibling)
                {
                    be_render_node_t* crn = &eng->render[ch];
                    int32_t free_w = cw - crn->w;
                    if (free_w > 0)
                    {
                        int32_t dx = (s->align_items == BE_ALIGN_CENTER) ? (free_w / 2) : free_w;
                        be_shift_subtree(eng, ch, dx, 0);
                    }
                }
            }
            int32_t target_h = ch_total;
            if (s->height_px > target_h) target_h = s->height_px;
            if (s->min_height_px > target_h) target_h = s->min_height_px;
            if (target_h > ch_total && ch_count > 0)
            {
                int32_t free_h = target_h - ch_total;
                if (s->justify == BE_JUSTIFY_CENTER)
                {
                    for (int32_t ch = rn->first_child; ch >= 0; ch = eng->render[ch].next_sibling)
                        be_shift_subtree(eng, ch, 0, free_h / 2);
                }
                else if (s->justify == BE_JUSTIFY_END)
                {
                    for (int32_t ch = rn->first_child; ch >= 0; ch = eng->render[ch].next_sibling)
                        be_shift_subtree(eng, ch, 0, free_h);
                }
                else if (s->justify == BE_JUSTIFY_BETWEEN && ch_count > 1)
                {
                    int32_t step = free_h / (ch_count - 1);
                    int32_t idx = 0;
                    for (int32_t ch = rn->first_child; ch >= 0; ch = eng->render[ch].next_sibling, idx++)
                        be_shift_subtree(eng, ch, 0, idx * step);
                }
                ch_total = target_h;
            }
        }
        else
        {
            int32_t cur_x = cx;
            int32_t cur_y = cy;
            int32_t row_h = 0;
            int32_t total_used_w = 0;
            int32_t base_w = (ch_count > 0) ? ((cw - gap * (ch_count - 1)) / ch_count) : cw;
            if (base_w < 24) base_w = 24;

            for (int32_t ch = rn->first_child; ch >= 0; ch = eng->render[ch].next_sibling)
            {
                be_render_node_t* crn = &eng->render[ch];
                int32_t item_avail = base_w;
                if (crn->style.width_px > 0) item_avail = crn->style.width_px;
                else if (total_grow > 0 && crn->style.flex_grow > 0)
                {
                    item_avail = (cw - gap * (ch_count - 1)) * crn->style.flex_grow / total_grow;
                    if (item_avail < 24) item_avail = 24;
                }
                if (s->flex_wrap && cur_x + item_avail > cx + cw && cur_x > cx)
                {
                    cur_x = cx;
                    cur_y += row_h + gap;
                    row_h = 0;
                }
                int32_t cix = cur_x, ciy = cur_y, cilh = 0;
                be_layout_node(eng, ch, cur_x, cur_y, item_avail, &cix, &ciy, &cilh);
                int32_t used_w = crn->w > 0 ? crn->w : item_avail;
                int32_t used_h = crn->h > 0 ? crn->h : cilh;
                cur_x += used_w + gap;
                total_used_w += used_w;
                if (used_h > row_h) row_h = used_h;
            }
            if (ch_count > 1) total_used_w += gap * (ch_count - 1);
            ch_total = (cur_y - cy) + row_h;

            /* Tek satirli flex row icin justify-content & align-items */
            if (cur_y == cy && ch_count > 0)
            {
                int32_t free_w = cw - total_used_w;
                if (free_w > 0)
                {
                    if (s->justify == BE_JUSTIFY_CENTER)
                    {
                        for (int32_t ch = rn->first_child; ch >= 0; ch = eng->render[ch].next_sibling)
                            be_shift_subtree(eng, ch, free_w / 2, 0);
                    }
                    else if (s->justify == BE_JUSTIFY_END)
                    {
                        for (int32_t ch = rn->first_child; ch >= 0; ch = eng->render[ch].next_sibling)
                            be_shift_subtree(eng, ch, free_w, 0);
                    }
                    else if (s->justify == BE_JUSTIFY_BETWEEN && ch_count > 1)
                    {
                        int32_t step = free_w / (ch_count - 1);
                        int32_t idx = 0;
                        for (int32_t ch = rn->first_child; ch >= 0; ch = eng->render[ch].next_sibling, idx++)
                            be_shift_subtree(eng, ch, idx * step, 0);
                    }
                    else if (s->justify == BE_JUSTIFY_AROUND)
                    {
                        int32_t step = free_w / ch_count;
                        int32_t idx = 0;
                        for (int32_t ch = rn->first_child; ch >= 0; ch = eng->render[ch].next_sibling, idx++)
                            be_shift_subtree(eng, ch, step / 2 + idx * step, 0);
                    }
                }
                if (s->align_items == BE_ALIGN_CENTER || s->align_items == BE_ALIGN_END)
                {
                    for (int32_t ch = rn->first_child; ch >= 0; ch = eng->render[ch].next_sibling)
                    {
                        be_render_node_t* crn = &eng->render[ch];
                        int32_t free_h = row_h - crn->h;
                        if (free_h > 0)
                        {
                            int32_t dy = (s->align_items == BE_ALIGN_CENTER) ? (free_h / 2) : free_h;
                            be_shift_subtree(eng, ch, 0, dy);
                        }
                    }
                }
            }
        }

        if (s->height_px > ch_total) ch_total = s->height_px;
        if (s->min_height_px > ch_total) ch_total = s->min_height_px;
        rn->content_x = cx; rn->content_y = cy; rn->content_w = cw; rn->content_h = ch_total;
        rn->x = bx; rn->y = by; rn->w = bw;
        rn->h = ch_total + s->pad_t + s->pad_b + s->border_w * 2;

        if (s->display == BE_DISPLAY_INLINE_FLEX)
        {
            *inline_x = rn->x + rn->w + s->margin_r;
            if (rn->h > *inline_lh) *inline_lh = rn->h;
        }
        else
        {
            *inline_y = rn->y + rn->h + s->margin_b;
            *inline_x = x;
            *inline_lh = 0;
        }
        return;
    }

    /* CSS GRID CONTAINER (equal columns, gap, row wrapping) */
    if (s->display == BE_DISPLAY_GRID)
    {
        if (*inline_x > x)
        {
            *inline_y += (*inline_lh > 0 ? *inline_lh : 14);
            *inline_x = x;
            *inline_lh = 0;
        }
        int32_t bx = x + s->margin_l;
        int32_t by = *inline_y + s->margin_t;
        int32_t bw = avail_w - s->margin_l - s->margin_r;
        if (s->width_pct > 0) bw = bw * s->width_pct / 100;
        if (s->width_px > 0 && s->width_px < bw) bw = s->width_px;
        if (s->max_width_px > 0 && bw > s->max_width_px) bw = s->max_width_px;
        if (bw < 20) bw = 20;
        if (s->margin_auto_x && bw < avail_w)
            bx = x + (avail_w - bw) / 2;

        int32_t cx = bx + s->border_w + s->pad_l;
        int32_t cy = by + s->border_w + s->pad_t;
        int32_t cw = bw - (s->border_w * 2) - s->pad_l - s->pad_r;
        if (cw < 16) cw = 16;

        int32_t cols = (s->grid_cols > 0) ? (int32_t)s->grid_cols : 1;
        int32_t gap = (s->gap >= 0) ? s->gap : 0;
        int32_t col_w = (cw - gap * (cols - 1)) / cols;
        if (col_w < 24) col_w = 24;

        int32_t col_idx = 0;
        int32_t cur_y = cy;
        int32_t row_h = 0;
        for (int32_t ch = rn->first_child; ch >= 0; ch = eng->render[ch].next_sibling)
        {
            int32_t cell_x = cx + col_idx * (col_w + gap);
            int32_t cix = cell_x, ciy = cur_y, cilh = 0;
            be_layout_node(eng, ch, cell_x, cur_y, col_w, &cix, &ciy, &cilh);
            int32_t item_h = eng->render[ch].h;
            if (item_h < cilh) item_h = cilh;
            if (item_h > row_h) row_h = item_h;
            col_idx++;
            if (col_idx >= cols)
            {
                col_idx = 0;
                cur_y += row_h + gap;
                row_h = 0;
            }
        }
        int32_t ch_total = (cur_y - cy) + row_h;
        if (col_idx == 0 && ch_total >= gap && cur_y > cy) ch_total -= gap;
        if (s->height_px > ch_total) ch_total = s->height_px;
        if (s->min_height_px > ch_total) ch_total = s->min_height_px;

        rn->content_x = cx; rn->content_y = cy; rn->content_w = cw; rn->content_h = ch_total;
        rn->x = bx; rn->y = by; rn->w = bw;
        rn->h = ch_total + s->pad_t + s->pad_b + s->border_w * 2;

        if (s->position == BE_POS_RELATIVE)
        {
            int32_t ox = s->has_left ? s->pos_left : (s->has_right ? -s->pos_right : 0);
            int32_t oy = s->has_top ? s->pos_top : (s->has_bottom ? -s->pos_bottom : 0);
            if (ox != 0 || oy != 0) be_shift_subtree(eng, ridx, ox, oy);
        }
        if (s->position != BE_POS_ABSOLUTE && s->position != BE_POS_FIXED)
        {
            *inline_y = rn->y + rn->h + s->margin_b;
            *inline_x = x;
            *inline_lh = 0;
        }
        return;
    }

    /* BLOCK ELEMENT (Box Model: margin + border + padding + content) */
    if (s->display == BE_DISPLAY_BLOCK)
    {
        int32_t saved_ix = *inline_x;
        int32_t saved_iy = *inline_y;
        int32_t saved_ilh = *inline_lh;
        int is_out_of_flow = (s->position == BE_POS_ABSOLUTE || s->position == BE_POS_FIXED);

        if (!is_out_of_flow && *inline_x > x)
        {
            *inline_y += (*inline_lh > 0 ? *inline_lh : 14);
            *inline_x = x;
            *inline_lh = 0;
        }
        int32_t bx = x + s->margin_l;
        int32_t by = (s->position == BE_POS_FIXED) ? 0 : (*inline_y + s->margin_t);
        int32_t bw = avail_w - s->margin_l - s->margin_r;
        if (s->width_pct > 0) bw = bw * s->width_pct / 100;
        if (s->width_px > 0 && s->width_px < bw) bw = s->width_px;
        if (s->max_width_px > 0 && bw > s->max_width_px) bw = s->max_width_px;
        if (bw < 20) bw = 20;
        if (s->margin_auto_x && bw < avail_w)
            bx = x + (avail_w - bw) / 2;

        if (is_out_of_flow)
        {
            if (s->has_left) bx = (s->position == BE_POS_FIXED ? 0 : x) + s->pos_left;
            else if (s->has_right) bx = (s->position == BE_POS_FIXED ? eng->viewport_w : (x + avail_w)) - bw - s->pos_right;
            if (s->has_top) by = (s->position == BE_POS_FIXED ? 0 : y) + s->pos_top;
        }

        int32_t cx = bx + s->border_w + s->pad_l;
        int32_t cy = by + s->border_w + s->pad_t;
        int32_t cw = bw - (s->border_w * 2) - s->pad_l - s->pad_r;
        if (cw < 16) cw = 16;

        int32_t ix = cx, iy = cy, ilh = 0;
        for (int32_t ch = rn->first_child; ch >= 0; ch = eng->render[ch].next_sibling)
            be_layout_node(eng, ch, cx, iy, cw, &ix, &iy, &ilh);

        if (s->text_align == 1 || s->text_align == 2)
            be_align_block_children(eng, ridx, cx, cw, s->text_align);

        int32_t ch_total = (iy - cy) + ilh;
        if (s->height_px > ch_total) ch_total = s->height_px;
        if (s->min_height_px > ch_total) ch_total = s->min_height_px;

        rn->content_x = cx; rn->content_y = cy; rn->content_w = cw; rn->content_h = ch_total;
        rn->x = bx; rn->y = by; rn->w = bw;
        rn->h = ch_total + s->pad_t + s->pad_b + s->border_w * 2;

        if (s->position == BE_POS_RELATIVE)
        {
            int32_t ox = s->has_left ? s->pos_left : (s->has_right ? -s->pos_right : 0);
            int32_t oy = s->has_top ? s->pos_top : (s->has_bottom ? -s->pos_bottom : 0);
            if (ox != 0 || oy != 0) be_shift_subtree(eng, ridx, ox, oy);
        }

        if (is_out_of_flow)
        {
            *inline_x = saved_ix;
            *inline_y = saved_iy;
            *inline_lh = saved_ilh;
        }
        else
        {
            *inline_y = rn->y + rn->h + s->margin_b;
            *inline_x = x;
            *inline_lh = 0;
        }
        return;
    }

    /* INLINE ELEMENT (<span>, <a>, <b>, <button> vb.) */
    int32_t start_x = *inline_x;
    int32_t start_y = *inline_y;
    for (int32_t ch = rn->first_child; ch >= 0; ch = eng->render[ch].next_sibling)
        be_layout_node(eng, ch, x, *inline_y, avail_w, inline_x, inline_y, inline_lh);

    rn->x = start_x;
    rn->y = start_y;
    rn->w = (*inline_x > start_x) ? (*inline_x - start_x) : 0;
    rn->h = (*inline_y - start_y) + (*inline_lh > 0 ? *inline_lh : be_line_h(s->font_scale));
    (void)y;
}

void be_layout(be_engine_t* eng, int32_t viewport_w)
{
    if (!eng || eng->render_root < 0) return;
    if (viewport_w < 120) viewport_w = 640;
    eng->viewport_w = viewport_w;

    int32_t margin_x = 16;
    int32_t avail_w = viewport_w - margin_x * 2;
    int32_t ix = margin_x, iy = 12, ilh = 0;
    be_layout_node(eng, eng->render_root, margin_x, 12, avail_w, &ix, &iy, &ilh);
    eng->content_height = iy + ilh + 24;
    if (eng->content_height < 100) eng->content_height = 100;
}

/* ==================== ASAMA 5: Boyama / Rasterization ==================== */

static uint32_t be_lerp_argb(uint32_t c1, uint32_t c2, int32_t t, int32_t max_t)
{
    if (max_t <= 0) return c1;
    uint32_t a1 = (c1 >> 24) & 0xFFU, r1 = (c1 >> 16) & 0xFFU, g1 = (c1 >> 8) & 0xFFU, b1 = c1 & 0xFFU;
    uint32_t a2 = (c2 >> 24) & 0xFFU, r2 = (c2 >> 16) & 0xFFU, g2 = (c2 >> 8) & 0xFFU, b2 = c2 & 0xFFU;
    uint32_t a = (uint32_t)((int32_t)a1 + ((int32_t)a2 - (int32_t)a1) * t / max_t);
    uint32_t r = (uint32_t)((int32_t)r1 + ((int32_t)r2 - (int32_t)r1) * t / max_t);
    uint32_t g = (uint32_t)((int32_t)g1 + ((int32_t)g2 - (int32_t)g1) * t / max_t);
    uint32_t b = (uint32_t)((int32_t)b1 + ((int32_t)b2 - (int32_t)b1) * t / max_t);
    return (a << 24) | (r << 16) | (g << 8) | b;
}

static void be_fill_rounded_rect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint32_t color)
{
    if (w <= 0 || h <= 0) return;
    if (r <= 1) { graphics_fill_rect(x, y, (uint32_t)w, (uint32_t)h, color); return; }
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    graphics_fill_rect(x, y + r, (uint32_t)w, (uint32_t)(h - r * 2), color);
    for (int32_t dy = 0; dy < r; dy++)
    {
        int32_t inset = r - dy;
        int32_t span = w - inset * 2;
        if (span > 0)
        {
            graphics_fill_rect(x + inset, y + dy, (uint32_t)span, 1, color);
            graphics_fill_rect(x + inset, y + h - 1 - dy, (uint32_t)span, 1, color);
        }
    }
}

static void be_draw_rounded_rect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint32_t color)
{
    if (w <= 0 || h <= 0) return;
    if (r <= 1) { graphics_draw_rect(x, y, (uint32_t)w, (uint32_t)h, color); return; }
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    graphics_draw_line(x + r, y, x + w - 1 - r, y, color);
    graphics_draw_line(x + r, y + h - 1, x + w - 1 - r, y + h - 1, color);
    graphics_draw_line(x, y + r, x, y + h - 1 - r, color);
    graphics_draw_line(x + w - 1, y + r, x + w - 1, y + h - 1 - r, color);
    for (int32_t dy = 0; dy < r; dy++)
    {
        int32_t inset = r - dy;
        graphics_draw_pixel(x + inset, y + dy, color);
        graphics_draw_pixel(x + w - 1 - inset, y + dy, color);
        graphics_draw_pixel(x + inset, y + h - 1 - dy, color);
        graphics_draw_pixel(x + w - 1 - inset, y + h - 1 - dy, color);
    }
}

static void be_paint_node(const be_engine_t* eng, int32_t ridx,
                          int32_t vp_x, int32_t vp_y, uint32_t vp_w, uint32_t vp_h,
                          int32_t scroll_y, const char* search_query)
{
    const be_render_node_t* rn = &eng->render[ridx];
    const be_node_t* dn = &eng->dom[rn->dom_idx];
    const be_computed_style_t* s = &rn->style;

    int32_t eff_scroll = (s->position == BE_POS_FIXED) ? 0 : scroll_y;
    int32_t dx = vp_x + rn->x;
    int32_t dy = vp_y + rn->y - eff_scroll;
    int32_t vp_top = vp_y + 2;
    int32_t vp_bot = vp_y + (int32_t)vp_h - 2;
    int32_t vp_right = vp_x + (int32_t)vp_w - 2;

    int visible = (dy + rn->h >= vp_top && dy <= vp_bot && rn->w > 0 && rn->h > 0);

    if (visible)
    {
        /* Arka plan / gradient / yuvarlatilmis kenarlik kutusu */
        if (s->has_bg || s->has_border)
        {
            int32_t cy1 = (dy < vp_top) ? vp_top : dy;
            int32_t cy2 = (dy + rn->h > vp_bot) ? vp_bot : (dy + rn->h);
            int32_t cw = rn->w;
            if (dx + cw > vp_right) cw = vp_right - dx;
            int32_t ch = cy2 - cy1;
            if (ch > 0 && cw > 0)
            {
                if (s->has_bg && s->has_bg_grad)
                {
                    int32_t total_h = (rn->h > 1) ? (rn->h - 1) : 1;
                    for (int32_t row = 0; row < ch; row++)
                    {
                        int32_t orig_y = (cy1 + row) - dy;
                        uint32_t gc = be_lerp_argb(s->bg_color, s->bg_color2, orig_y, total_h);
                        graphics_fill_rect(dx, cy1 + row, (uint32_t)cw, 1, gc);
                    }
                }
                else if (s->has_bg && s->bg_color != 0U)
                {
                    if (s->border_radius > 1 && cy1 == dy && cy2 == dy + rn->h)
                        be_fill_rounded_rect(dx, cy1, cw, ch, s->border_radius, s->bg_color);
                    else
                        graphics_fill_rect(dx, cy1, (uint32_t)cw, (uint32_t)ch, s->bg_color);
                }
                if (s->has_border && s->border_color != 0U)
                {
                    if (s->border_radius > 1 && cy1 == dy && cy2 == dy + rn->h)
                        be_draw_rounded_rect(dx, cy1, cw, ch, s->border_radius, s->border_color);
                    else
                        graphics_draw_rect(dx, cy1, (uint32_t)cw, (uint32_t)ch, s->border_color);
                }
            }
        }

        /* Liste madde imi */
        if (s->is_list_item && dy >= vp_top && dy + 6 <= vp_bot)
        {
            if (s->list_num > 0)
            {
                char nb[12];
                snprintf(nb, sizeof(nb), "%d.", (int)s->list_num);
                graphics_draw_string(dx - 16, dy, nb, 0xFF2563EBU, 0, 1);
            }
            else
            {
                graphics_fill_rect(dx - 10, dy + 4, 4, 4, 0xFF2563EBU);
            }
        }

        /* <hr> */
        if (dn->type == BE_NODE_ELEMENT && be_eq_ci(dn->tag, "hr"))
        {
            int32_t x2 = dx + rn->w;
            if (x2 > vp_right) x2 = vp_right;
            if (x2 > dx && dy >= vp_top && dy <= vp_bot)
                graphics_draw_line(dx, dy, x2, dy, 0xFFCBD5E1U);
        }
        /* <img> - Gercek BMP/PPM piksel cizimi veya gelismis HTML5 karti */
        else if (dn->type == BE_NODE_ELEMENT && be_eq_ci(dn->tag, "img"))
        {
            const uint32_t* img_px = NULL;
            uint16_t iw = 0, ih = 0;
            if (dn->src[0] != '\0')
            {
                for (int ii = 0; ii < eng->image_count && ii < 16; ii++)
                {
                    if (eng->images[ii].used && eng->images[ii].pixels &&
                        strcmp(eng->images[ii].src, dn->src) == 0)
                    {
                        img_px = eng->images[ii].pixels;
                        iw = eng->images[ii].width;
                        ih = eng->images[ii].height;
                        break;
                    }
                }
            }
            if (img_px != NULL && iw > 0 && ih > 0 && rn->w > 0 && rn->h > 0)
            {
                for (int32_t py = 0; py < rn->h; py++)
                {
                    int32_t sy_dst = dy + py;
                    if (sy_dst < vp_top || sy_dst > vp_bot) continue;
                    uint32_t src_y = ((uint32_t)py * (uint32_t)ih) / (uint32_t)rn->h;
                    for (int32_t px = 0; px < rn->w; px++)
                    {
                        int32_t sx_dst = dx + px;
                        if (sx_dst < vp_x + 2 || sx_dst > vp_right) continue;
                        uint32_t src_x = ((uint32_t)px * (uint32_t)iw) / (uint32_t)rn->w;
                        graphics_fill_rect(sx_dst, sy_dst, 1, 1, img_px[src_y * iw + src_x]);
                    }
                }
                if (s->link_idx >= 0)
                    graphics_draw_rect(dx, dy, (uint32_t)rn->w, (uint32_t)rn->h, 0xFF2563EBU);
            }
            else
            {
                char lbl[88];
                snprintf(lbl, sizeof(lbl), "[IMG %dx%d] %s",
                         (int)rn->w, (int)rn->h, dn->alt[0] ? dn->alt : "Image");
                graphics_fill_rect(dx, dy, (uint32_t)rn->w, (uint32_t)rn->h, 0xFFF1F5F9U);
                graphics_draw_rect(dx, dy, (uint32_t)rn->w, (uint32_t)rn->h,
                                   s->link_idx >= 0 ? 0xFF2563EBU : 0xFF94A3B8U);
                if (rn->w >= 26 && rn->h >= 20)
                {
                    graphics_fill_rect(dx + 6, dy + 5, 14, 12, 0xFFCBD5E1U);
                    graphics_fill_rect(dx + 9, dy + 7, 4, 4, 0xFF60A5FAU);
                }
                if (dy + 6 >= vp_top && dy + 16 <= vp_bot)
                    graphics_draw_string(dx + 24, dy + 7, lbl, 0xFF334155U, 0, 1);
            }
        }
        /* <summary> acilir/kapanir baslik */
        else if (dn->type == BE_NODE_ELEMENT && be_eq_ci(dn->tag, "summary"))
        {
            int is_open = 0;
            if (dn->parent >= 0 && be_eq_ci(eng->dom[dn->parent].tag, "details"))
                is_open = eng->dom[dn->parent].is_open;
            if (dy + 4 >= vp_top && dy + 14 <= vp_bot)
                graphics_draw_string(dx - 10, dy + 2, is_open ? "v" : ">", 0xFF2563EBU, 0, 1);
        }
        /* <input> */
        else if (dn->type == BE_NODE_ELEMENT && be_eq_ci(dn->tag, "input"))
        {
            int is_btn = (be_eq_ci(dn->input_type, "submit") || be_eq_ci(dn->input_type, "button"));
            int is_pwd = be_eq_ci(dn->input_type, "password");
            int is_focused = (eng->focused_input_dom == rn->dom_idx);
            uint32_t bg = s->has_bg ? s->bg_color : (is_btn ? 0xFFF1F5F9U : 0xFFFFFFFFU);
            uint32_t bd = is_focused ? 0xFF2563EBU : (s->has_border ? s->border_color : (is_btn ? 0xFF94A3B8U : 0xFFCBD5E1U));
            uint32_t fg = (s->color != 0U && (is_btn || dn->val[0] != '\0')) ? s->color
                        : (is_btn ? 0xFF0F172AU : (dn->val[0] ? 0xFF0F172AU : 0xFF94A3B8U));
            int32_t rad = (s->border_radius > 0) ? s->border_radius : (is_btn ? 4 : 2);
            if (rad > 1)
            {
                be_fill_rounded_rect(dx, dy, rn->w, rn->h, rad, bg);
                be_draw_rounded_rect(dx, dy, rn->w, rn->h, rad, bd);
            }
            else
            {
                graphics_fill_rect(dx, dy, (uint32_t)rn->w, (uint32_t)rn->h, bg);
                graphics_draw_rect(dx, dy, (uint32_t)rn->w, (uint32_t)rn->h, bd);
            }
            if (is_focused && rn->w > 4 && rn->h > 4)
                be_draw_rounded_rect(dx + 1, dy + 1, rn->w - 2, rn->h - 2, rad > 1 ? rad - 1 : 0, 0xFF93C5FDU);

            int32_t text_y = dy + (rn->h - 10) / 2;
            if (text_y >= vp_top && text_y + 8 <= vp_bot)
            {
                char disp[68];
                if (dn->val[0] != '\0')
                {
                    if (is_pwd)
                    {
                        size_t l = strlen(dn->val);
                        if (l > 63) l = 63;
                        memset(disp, '*', l);
                        disp[l] = '\0';
                    }
                    else
                    {
                        strncpy(disp, dn->val, sizeof(disp) - 1);
                        disp[sizeof(disp) - 1] = '\0';
                    }
                }
                else
                {
                    strncpy(disp, dn->placeholder[0] ? dn->placeholder : (is_btn ? "Gonder" : ""), sizeof(disp) - 1);
                    disp[sizeof(disp) - 1] = '\0';
                }
                int32_t text_x = dx + 10;
                if (is_btn)
                {
                    int32_t tw = (int32_t)strlen(disp) * 6;
                    if (rn->w > tw + 8)
                        text_x = dx + (rn->w - tw) / 2;
                }
                graphics_draw_string(text_x, text_y, disp[0] ? disp : " ", fg, 0, 1);
                if (is_focused && !is_btn)
                {
                    int32_t cx = text_x + (int32_t)strlen(dn->val) * 6;
                    if (cx < dx + rn->w - 4)
                        graphics_draw_line(cx, dy + 4, cx, dy + rn->h - 4, 0xFF2563EBU);
                }
            }
        }
        /* Metin dugumu (word-wrap satir parcalari + arama vurgulama) */
        else if (dn->type == BE_NODE_TEXT)
        {
            const char* txt = eng->text_pool + dn->text_off;
            int32_t cw = be_char_w(s->font_scale);
            int32_t lh = be_line_h(s->font_scale);
            int32_t cpl = (rn->w >= cw) ? (rn->w / cw) : 1;
            int32_t pos = 0;
            int32_t ly = dy;
            int is_hit = (search_query && search_query[0] != '\0' && be_contains_ci(txt, search_query));
            while (pos < (int32_t)dn->text_len)
            {
                while (pos < (int32_t)dn->text_len && txt[pos] == ' ' && pos > 0)
                    pos++;
                int32_t rem = (int32_t)dn->text_len - pos;
                if (rem <= 0) break;
                int32_t take = (rem > cpl) ? cpl : rem;
                if (rem > cpl)
                {
                    int32_t back = take;
                    while (back > 0 && txt[pos + back] != ' ')
                        back--;
                    if (back > 0)
                        take = back;
                }
                if (ly >= vp_top && ly + 8 <= vp_bot && dx < vp_right - 4)
                {
                    char chunk[160];
                    int32_t copy_len = take;
                    if (copy_len >= (int32_t)sizeof(chunk)) copy_len = (int32_t)sizeof(chunk) - 1;
                    memcpy(chunk, txt + pos, (size_t)copy_len);
                    chunk[copy_len] = '\0';
                    if (is_hit)
                        graphics_fill_rect(dx - 1, ly - 1, (uint32_t)(copy_len * cw + 2), (uint32_t)(lh - 1), 0xFFFEF08AU);
                    uint32_t tc = is_hit ? 0xFF0F172AU : s->color;
                    graphics_draw_string(dx, ly, chunk, tc, 0, s->font_scale);
                    if (s->bold) graphics_draw_string(dx + 1, ly, chunk, tc, 0, s->font_scale);
                    if (s->underline)
                        graphics_draw_line(dx, ly + lh - 3, dx + copy_len * cw, ly + lh - 3, tc);
                    if (s->strike)
                        graphics_draw_line(dx, ly + lh / 2, dx + copy_len * cw, ly + lh / 2, tc);
                }
                pos += take;
                ly += lh;
            }
        }
    }

    for (int32_t ch = rn->first_child; ch >= 0; ch = eng->render[ch].next_sibling)
        be_paint_node(eng, ch, vp_x, vp_y, vp_w, vp_h, eff_scroll, search_query);
}

void be_paint(const be_engine_t* eng,
              int32_t vp_x, int32_t vp_y, uint32_t vp_w, uint32_t vp_h,
              int32_t scroll_y, const char* search_query)
{
    if (!eng || eng->render_root < 0) return;
    be_paint_node(eng, eng->render_root, vp_x, vp_y, vp_w, vp_h, scroll_y, search_query);

    /* En ust katman: Modal Pop-up / Alert / Confirm / Prompt / Dialog */
    if (eng->popup.active)
    {
        int32_t pw = (vp_w > 380U) ? 340 : ((int32_t)vp_w - 32);
        if (pw < 200) pw = 200;
        int32_t ph = (eng->popup.type == BE_POPUP_PROMPT) ? 168 : 138;
        int32_t px = vp_x + ((int32_t)vp_w - pw) / 2;
        int32_t py = vp_y + ((int32_t)vp_h - ph) / 2;

        /* Golge ve kart arka plani */
        graphics_fill_rect(px + 4, py + 4, (uint32_t)pw, (uint32_t)ph, 0xFF0F172AU);
        graphics_fill_rect(px, py, (uint32_t)pw, (uint32_t)ph, 0xFFFFFFFFU);
        graphics_draw_rect(px, py, (uint32_t)pw, (uint32_t)ph, 0xFF2563EBU);

        /* Baslik cubugu */
        graphics_fill_rect(px, py, (uint32_t)pw, 26, 0xFF1D4ED8U);
        graphics_draw_string(px + 10, py + 8, eng->popup.title[0] ? eng->popup.title : "Pop-up", 0xFFFFFFFFU, 0, 1);
        graphics_draw_string(px + pw - 18, py + 8, "X", 0xFFDBEAFEU, 0, 1);

        /* Mesaj metni (satir kirma) */
        int32_t cpl = (pw - 24) / 8;
        if (cpl < 12) cpl = 12;
        size_t mlen = strlen(eng->popup.message);
        size_t pos = 0;
        int32_t my = py + 38;
        while (pos < mlen && my < py + ph - 52)
        {
            size_t take = mlen - pos;
            if ((int32_t)take > cpl) take = (size_t)cpl;
            char line[80];
            if (take >= sizeof(line)) take = sizeof(line) - 1U;
            memcpy(line, eng->popup.message + pos, take);
            line[take] = '\0';
            graphics_draw_string(px + 12, my, line, 0xFF1E293BU, 0, 1);
            pos += take;
            my += 16;
        }

        /* Prompt giris kutusu */
        if (eng->popup.type == BE_POPUP_PROMPT)
        {
            int32_t ix = px + 12, iy = py + ph - 68, iw = pw - 24, ih = 24;
            graphics_fill_rect(ix, iy, (uint32_t)iw, (uint32_t)ih, 0xFFF8FAFCEU);
            graphics_draw_rect(ix, iy, (uint32_t)iw, (uint32_t)ih, 0xFF2563EBU);
            graphics_draw_string(ix + 6, iy + 7, eng->popup.input, 0xFF0F172AU, 0, 1);
        }

        /* Tamam / Iptal butonlari */
        int has_cancel = (eng->popup.type == BE_POPUP_CONFIRM ||
                          eng->popup.type == BE_POPUP_PROMPT);
        int32_t ok_w = 78, ok_h = 24;
        int32_t ok_x = has_cancel ? (px + pw - ok_w * 2 - 22) : (px + pw - ok_w - 14);
        int32_t ok_y = py + ph - 34;

        graphics_fill_rect(ok_x, ok_y, (uint32_t)ok_w, (uint32_t)ok_h, 0xFF2563EBU);
        graphics_draw_string(ok_x + 18, ok_y + 7, "Tamam", 0xFFFFFFFFU, 0, 1);
        if (has_cancel)
        {
            int32_t cx = px + pw - ok_w - 14;
            graphics_fill_rect(cx, ok_y, (uint32_t)ok_w, (uint32_t)ok_h, 0xFFE2E8F0U);
            graphics_draw_rect(cx, ok_y, (uint32_t)ok_w, (uint32_t)ok_h, 0xFF94A3B8U);
            graphics_draw_string(cx + 22, ok_y + 7, "Iptal", 0xFF0F172AU, 0, 1);
        }
    }
}

/* ==================== Stage 2.5: Public DOM Manipulation API (JS Runtime) ==================== */

int32_t be_dom_create_element(be_engine_t* eng, const char* tag)
{
    if (!eng || !tag) return -1;
    int32_t idx = be_dom_alloc(eng, BE_NODE_ELEMENT);
    if (idx < 0) return -1;
    size_t i = 0;
    while (tag[i] != '\0' && i + 1 < sizeof(eng->dom[idx].tag))
    {
        eng->dom[idx].tag[i] = (char)be_tolower((uint8_t)tag[i]);
        i++;
    }
    eng->dom[idx].tag[i] = '\0';
    return idx;
}

int32_t be_dom_create_text(be_engine_t* eng, const char* text)
{
    if (!eng || !text) return -1;
    int32_t idx = be_dom_alloc(eng, BE_NODE_TEXT);
    if (idx < 0) return -1;
    size_t len = strlen(text);
    if (len > 4096) len = 4096;
    eng->dom[idx].text_off = (int32_t)be_pool_store(eng, text, len);
    eng->dom[idx].text_len = (uint16_t)len;
    return idx;
}

void be_dom_append_child(be_engine_t* eng, int32_t parent_idx, int32_t child_idx)
{
    if (!eng || parent_idx < 0 || parent_idx >= eng->dom_count) return;
    if (child_idx < 0 || child_idx >= eng->dom_count) return;
    be_dom_append(eng, parent_idx, child_idx);
}

void be_dom_set_text(be_engine_t* eng, int32_t node_idx, const char* text)
{
    if (!eng || !text || node_idx < 0 || node_idx >= eng->dom_count) return;
    be_node_t* n = &eng->dom[node_idx];
    if (n->type == BE_NODE_TEXT)
    {
        size_t len = strlen(text);
        if (len > 4096) len = 4096;
        n->text_off = (int32_t)be_pool_store(eng, text, len);
        n->text_len = (uint16_t)len;
        return;
    }
    int32_t tn = be_dom_create_text(eng, text);
    if (tn >= 0) be_dom_append(eng, node_idx, tn);
}

int32_t be_dom_attach_shadow(be_engine_t* eng, int32_t host_idx)
{
    if (!eng || host_idx < 0 || host_idx >= eng->dom_count) return -1;
    if (eng->dom[host_idx].shadow_root >= 0) return eng->dom[host_idx].shadow_root;
    int32_t sr = be_dom_alloc(eng, BE_NODE_ELEMENT);
    if (sr < 0) return -1;
    strcpy(eng->dom[sr].tag, "#shadow");
    eng->dom[host_idx].shadow_root = sr;
    eng->shadow_roots++;
    return sr;
}

int32_t be_dom_find_by_id(const be_engine_t* eng, const char* id)
{
    if (!eng || !id || id[0] == '\0') return -1;
    for (int32_t i = 0; i < eng->dom_count; i++)
    {
        if (eng->dom[i].type == BE_NODE_ELEMENT && strcmp(eng->dom[i].id, id) == 0)
            return i;
    }
    return -1;
}

int32_t be_dom_find_by_selector(const be_engine_t* eng, const char* sel)
{
    if (!eng || !sel || sel[0] == '\0') return -1;
    if (sel[0] == '#') return be_dom_find_by_id(eng, sel + 1);
    for (int32_t i = 0; i < eng->dom_count; i++)
    {
        if (eng->dom[i].type == BE_NODE_ELEMENT && be_selector_matches_dom(eng, i, sel))
            return i;
    }
    return -1;
}

/* ==================== Pipeline & Link Hit-Test ==================== */

static int be_count_visible_text(const be_engine_t* eng)
{
    int cnt = 0;
    for (int32_t i = 0; i < eng->render_count; i++)
    {
        const be_node_t* dn = &eng->dom[eng->render[i].dom_idx];
        if (dn->type == BE_NODE_TEXT && dn->text_len > 0)
        {
            const char* txt = eng->text_pool + dn->text_off;
            for (uint16_t k = 0; k < dn->text_len; k++)
            {
                if (!be_is_ws(txt[k])) { cnt++; break; }
            }
        }
        else if (dn->type == BE_NODE_ELEMENT &&
                 (be_eq_ci(dn->tag, "input") || be_eq_ci(dn->tag, "img")))
        {
            cnt++;
        }
    }
    return cnt;
}

int be_add_external_script(be_engine_t* eng, const char* js, size_t len)
{
    if (!eng || !js || len == 0) return -1;
    if (eng->script_count >= BE_MAX_SCRIPTS) return -1;
    if (eng->script_pool_used + (uint32_t)len + 1U >= BE_SCRIPT_POOL_SIZE)
    {
        if (eng->script_pool_used + 2U >= BE_SCRIPT_POOL_SIZE) return -1;
        len = (size_t)(BE_SCRIPT_POOL_SIZE - eng->script_pool_used - 2U);
    }
    uint32_t off = eng->script_pool_used;
    memcpy(eng->script_pool + off, js, len);
    eng->script_pool[off + len] = '\0';
    eng->script_offsets[eng->script_count] = (int32_t)off;
    eng->script_lens[eng->script_count] = (uint32_t)len;
    eng->script_count++;
    eng->script_pool_used += (uint32_t)len + 1U;
    return 0;
}

int be_run_pipeline(be_engine_t* eng, const char* html,
                    const char* external_css, int32_t viewport_w)
{
    if (!eng || !html) return -1;
    be_engine_reset(eng);
    /* Asama 2: Harici CSSOM + HTML Tokenizer/Parser -> DOM (+ inline <style> + <script> havuzu) */
    if (external_css && external_css[0] != '\0')
        be_parse_css(eng, external_css, strlen(external_css));
    be_parse_html(eng, html);
    /* Asama 2.5: Freestanding JavaScript Calisma Zamani (DOM/Shadow/CustomElements/Promise/fetch) */
    if (eng->js_enabled && eng->script_count > 0)
        be_js_run_all(eng);
    /* Asama 3: Stil Eslestirme -> Render Tree */
    be_build_render_tree(eng);

    /* Bos beyaz ekran korumasi: SPA (ornegin ChatGPT) veya JS-only anti-bot sayfalar */
    if (be_count_visible_text(eng) == 0 && eng->dom_count > 0)
    {
        int32_t host = 0;
        for (int32_t i = 0; i < eng->dom_count; i++)
        {
            if (eng->dom[i].type == BE_NODE_ELEMENT && be_eq_ci(eng->dom[i].tag, "body"))
            { host = i; break; }
        }
        int32_t card = be_dom_create_element(eng, "div");
        if (card >= 0)
        {
            strncpy(eng->dom[card].style_attr,
                    "margin:24px auto;max-width:560px;padding:18px;background:#1e293b;color:#f8fafc;border:1px solid #475569;border-radius:10px;",
                    sizeof(eng->dom[card].style_attr) - 1);
            int32_t h = be_dom_create_element(eng, "h2");
            if (h >= 0)
            {
                be_dom_set_text(eng, h, eng->title[0] ? eng->title : "Bos / JS-Only Sayfa");
                be_dom_append_child(eng, card, h);
            }
            int32_t p1 = be_dom_create_element(eng, "p");
            if (p1 >= 0)
            {
                be_dom_set_text(eng, p1,
                    "Bu sayfa statik HTML icerik dondurmedi (tamami harici JavaScript/SPA veya guvenlik dogrulamasi arkasinda olabilir).");
                be_dom_append_child(eng, card, p1);
            }
            int32_t p2 = be_dom_create_element(eng, "p");
            if (p2 >= 0)
            {
                char info[128];
                snprintf(info, sizeof(info), "DOM dugumu: %d | CSS kurali: %d | Inline script: %d",
                         (int)eng->dom_count, (int)eng->css_rule_count, (int)eng->script_count);
                be_dom_set_text(eng, p2, info);
                be_dom_append_child(eng, card, p2);
            }
            be_dom_append_child(eng, host, card);
            be_build_render_tree(eng);
        }
    }

    /* Asama 4: Layout / Reflow -> Box Model + Flexbox */
    be_layout(eng, viewport_w);
    return eng->render_count;
}

static int be_hit_test_rec(const be_engine_t* eng, int32_t ridx, int32_t doc_x, int32_t doc_y)
{
    const be_render_node_t* rn = &eng->render[ridx];
    for (int32_t ch = rn->first_child; ch >= 0; ch = eng->render[ch].next_sibling)
    {
        int found = be_hit_test_rec(eng, ch, doc_x, doc_y);
        if (found >= 0) return found;
    }
    if (rn->style.link_idx >= 0 && rn->style.link_idx < eng->link_count && rn->w > 0 && rn->h > 0)
    {
        if (doc_x >= rn->x && doc_x <= rn->x + rn->w &&
            doc_y >= rn->y - 2 && doc_y <= rn->y + rn->h + 2)
            return rn->style.link_idx;
    }
    return -1;
}

int be_hit_test_link(const be_engine_t* eng, int32_t doc_x, int32_t doc_y)
{
    if (!eng || eng->render_root < 0) return -1;
    return be_hit_test_rec(eng, eng->render_root, doc_x, doc_y);
}

static be_hit_type_t be_hit_test_full_rec(const be_engine_t* eng, int32_t ridx,
                                          int32_t doc_x, int32_t doc_y, int32_t* out_idx)
{
    const be_render_node_t* rn = &eng->render[ridx];
    for (int32_t ch = rn->first_child; ch >= 0; ch = eng->render[ch].next_sibling)
    {
        be_hit_type_t t = be_hit_test_full_rec(eng, ch, doc_x, doc_y, out_idx);
        if (t != BE_HIT_NONE) return t;
    }
    if (rn->w <= 0 || rn->h <= 0) return BE_HIT_NONE;
    if (doc_x < rn->x || doc_x > rn->x + rn->w ||
        doc_y < rn->y - 2 || doc_y > rn->y + rn->h + 2)
        return BE_HIT_NONE;

    const be_node_t* dn = &eng->dom[rn->dom_idx];
    if (dn->type == BE_NODE_ELEMENT && be_eq_ci(dn->tag, "input"))
    {
        if (out_idx) *out_idx = rn->dom_idx;
        if (be_eq_ci(dn->input_type, "submit") || be_eq_ci(dn->input_type, "button"))
            return BE_HIT_BUTTON;
        return BE_HIT_INPUT;
    }
    if (dn->type == BE_NODE_ELEMENT && be_eq_ci(dn->tag, "button"))
    {
        if (out_idx) *out_idx = rn->dom_idx;
        return BE_HIT_BUTTON;
    }
    if (dn->type == BE_NODE_ELEMENT && be_eq_ci(dn->tag, "summary"))
    {
        if (out_idx) *out_idx = rn->dom_idx;
        return BE_HIT_DETAILS;
    }
    if (rn->style.link_idx >= 0 && rn->style.link_idx < eng->link_count)
    {
        if (out_idx) *out_idx = rn->style.link_idx;
        return BE_HIT_LINK;
    }
    return BE_HIT_NONE;
}

int be_toggle_details(be_engine_t* eng, int32_t dom_idx)
{
    if (!eng || dom_idx < 0 || dom_idx >= eng->dom_count) return 0;
    int32_t target = dom_idx;
    while (target >= 0)
    {
        if (eng->dom[target].type == BE_NODE_ELEMENT &&
            be_eq_ci(eng->dom[target].tag, "details"))
        {
            eng->dom[target].is_open = eng->dom[target].is_open ? 0U : 1U;
            return 1;
        }
        target = eng->dom[target].parent;
    }
    return 0;
}

/* ==================== Pop-up / Modal / Alert / Confirm / Prompt ==================== */

void be_popup_show(be_engine_t* eng, be_popup_type_t type,
                   const char* title, const char* message)
{
    if (!eng) return;
    memset(&eng->popup, 0, sizeof(eng->popup));
    eng->popup.active = (type != BE_POPUP_NONE) ? 1U : 0U;
    eng->popup.type = (uint8_t)type;
    if (title && title[0] != '\0')
        strncpy(eng->popup.title, title, sizeof(eng->popup.title) - 1U);
    else
        strncpy(eng->popup.title, "Bildirim", sizeof(eng->popup.title) - 1U);
    if (message && message[0] != '\0')
        strncpy(eng->popup.message, message, sizeof(eng->popup.message) - 1U);
}

int be_popup_click(be_engine_t* eng,
                   int32_t vp_x, int32_t vp_y, uint32_t vp_w, uint32_t vp_h,
                   int32_t click_x, int32_t click_y)
{
    if (!eng || !eng->popup.active) return 0;

    int32_t pw = (vp_w > 380U) ? 340 : ((int32_t)vp_w - 32);
    if (pw < 200) pw = 200;
    int32_t ph = (eng->popup.type == BE_POPUP_PROMPT) ? 168 : 138;
    int32_t px = vp_x + ((int32_t)vp_w - pw) / 2;
    int32_t py = vp_y + ((int32_t)vp_h - ph) / 2;

    int has_cancel = (eng->popup.type == BE_POPUP_CONFIRM ||
                      eng->popup.type == BE_POPUP_PROMPT);
    int32_t ok_w = 78, ok_h = 24;
    int32_t ok_x = has_cancel ? (px + pw - ok_w * 2 - 22) : (px + pw - ok_w - 14);
    int32_t ok_y = py + ph - 34;

    if (click_x >= ok_x && click_x <= ok_x + ok_w &&
        click_y >= ok_y && click_y <= ok_y + ok_h)
    {
        eng->popup.active = 0U;
        return 2; /* OK */
    }
    if (has_cancel)
    {
        int32_t cx = px + pw - ok_w - 14;
        if (click_x >= cx && click_x <= cx + ok_w &&
            click_y >= ok_y && click_y <= ok_y + ok_h)
        {
            eng->popup.active = 0U;
            return 3; /* Cancel */
        }
    }
    if (click_x >= px + pw - 26 && click_x <= px + pw - 6 &&
        click_y >= py + 4 && click_y <= py + 24)
    {
        eng->popup.active = 0U;
        return 3;
    }
    return 1; /* Pop-up acikken alt sayfaya tiklanmasin */
}

int be_popup_key(be_engine_t* eng, char key)
{
    if (!eng || !eng->popup.active) return 0;

    if (key == 0x1B) /* Esc */
    {
        eng->popup.active = 0U;
        return 3;
    }
    if (key == '\n' || key == '\r')
    {
        eng->popup.active = 0U;
        return 2;
    }
    if (eng->popup.type == BE_POPUP_PROMPT)
    {
        size_t len = strlen(eng->popup.input);
        if (key == '\b' || key == 127)
        {
            if (len > 0) eng->popup.input[len - 1] = '\0';
            return 1;
        }
        if (key >= 32 && key <= 126 && len + 1 < sizeof(eng->popup.input))
        {
            eng->popup.input[len] = key;
            eng->popup.input[len + 1] = '\0';
            return 1;
        }
    }
    return 1;
}

/* ==================== Gercek Gorsel Cozucu (BMP 24/32-bit & PPM P6) ==================== */

static int be_decode_bmp(const uint8_t* raw, size_t raw_len,
                         uint16_t* out_w, uint16_t* out_h, uint32_t** out_px)
{
    if (raw_len < 54U || raw[0] != 'B' || raw[1] != 'M') return -1;
    uint32_t data_off = (uint32_t)raw[10] | ((uint32_t)raw[11] << 8) |
                        ((uint32_t)raw[12] << 16) | ((uint32_t)raw[13] << 24);
    int32_t w = (int32_t)((uint32_t)raw[18] | ((uint32_t)raw[19] << 8) |
                          ((uint32_t)raw[20] << 16) | ((uint32_t)raw[21] << 24));
    int32_t h = (int32_t)((uint32_t)raw[22] | ((uint32_t)raw[23] << 8) |
                          ((uint32_t)raw[24] << 16) | ((uint32_t)raw[25] << 24));
    uint16_t bpp = (uint16_t)raw[28] | ((uint16_t)raw[29] << 8);
    uint32_t comp = (uint32_t)raw[30] | ((uint32_t)raw[31] << 8) |
                    ((uint32_t)raw[32] << 16) | ((uint32_t)raw[33] << 24);

    if (comp != 0U || (bpp != 24U && bpp != 32U)) return -1;
    int top_down = 0;
    if (h < 0) { top_down = 1; h = -h; }
    if (w <= 0 || h <= 0 || w > 1024 || h > 1024) return -1;

    uint32_t bytes_pp = (uint32_t)(bpp / 8U);
    uint32_t row_stride = ((uint32_t)w * bytes_pp + 3U) & ~3U;
    if (data_off + (size_t)row_stride * (size_t)h > raw_len) return -1;

    uint32_t* px = (uint32_t*)kmalloc((size_t)w * (size_t)h * sizeof(uint32_t));
    if (!px) return -1;

    for (int32_t y = 0; y < h; y++)
    {
        int32_t sy = top_down ? y : (h - 1 - y);
        const uint8_t* row = raw + data_off + (size_t)sy * row_stride;
        for (int32_t x = 0; x < w; x++)
        {
            uint32_t b = row[x * bytes_pp + 0];
            uint32_t g = row[x * bytes_pp + 1];
            uint32_t r = row[x * bytes_pp + 2];
            px[(size_t)y * (size_t)w + (size_t)x] = 0xFF000000U | (r << 16) | (g << 8) | b;
        }
    }
    *out_w = (uint16_t)w;
    *out_h = (uint16_t)h;
    *out_px = px;
    return 0;
}

static int be_decode_ppm(const uint8_t* raw, size_t raw_len,
                         uint16_t* out_w, uint16_t* out_h, uint32_t** out_px)
{
    if (raw_len < 11U || raw[0] != 'P' || raw[1] != '6') return -1;
    size_t i = 2U;
    int vals[3] = {0, 0, 0};
    for (int vi = 0; vi < 3; vi++)
    {
        while (i < raw_len && (raw[i] == ' ' || raw[i] == '\t' || raw[i] == '\r' || raw[i] == '\n')) i++;
        if (i < raw_len && raw[i] == '#') { while (i < raw_len && raw[i] != '\n') i++; vi--; continue; }
        int v = 0;
        while (i < raw_len && raw[i] >= '0' && raw[i] <= '9') { v = v * 10 + (int)(raw[i++] - '0'); }
        vals[vi] = v;
    }
    if (i >= raw_len) return -1;
    i++;
    int w = vals[0], h = vals[1], maxv = vals[2];
    if (w <= 0 || h <= 0 || w > 1024 || h > 1024 || maxv != 255) return -1;
    if (i + (size_t)w * (size_t)h * 3U > raw_len) return -1;

    uint32_t* px = (uint32_t*)kmalloc((size_t)w * (size_t)h * sizeof(uint32_t));
    if (!px) return -1;
    for (int y = 0; y < h; y++)
    {
        for (int x = 0; x < w; x++)
        {
            size_t o = i + ((size_t)y * (size_t)w + (size_t)x) * 3U;
            px[(size_t)y * (size_t)w + (size_t)x] =
                0xFF000000U | ((uint32_t)raw[o] << 16) | ((uint32_t)raw[o + 1] << 8) | (uint32_t)raw[o + 2];
        }
    }
    *out_w = (uint16_t)w;
    *out_h = (uint16_t)h;
    *out_px = px;
    return 0;
}

/* ==================== Gercek PNG Cozucu (RFC 1950 Zlib + RFC 1951 Inflate) ==================== */

typedef struct
{
    const uint8_t* src;
    size_t         len;
    size_t         pos;
    uint32_t       bitbuf;
    int            bitcnt;
} png_bits_t;

typedef struct
{
    int16_t counts[16];
    int16_t syms[320];
} png_huff_t;

static uint32_t png_read_bits(png_bits_t* b, int n)
{
    while (b->bitcnt < n)
    {
        if (b->pos >= b->len) break;
        b->bitbuf |= ((uint32_t)b->src[b->pos++]) << b->bitcnt;
        b->bitcnt += 8;
    }
    uint32_t v = b->bitbuf & ((n >= 32) ? 0xFFFFFFFFU : ((1U << n) - 1U));
    b->bitbuf >>= n;
    b->bitcnt -= n;
    if (b->bitcnt < 0) b->bitcnt = 0;
    return v;
}

static void png_build_huff(png_huff_t* h, const uint8_t* lengths, int num)
{
    memset(h->counts, 0, sizeof(h->counts));
    for (int i = 0; i < num; i++)
    {
        if (lengths[i] < 16)
            h->counts[lengths[i]]++;
    }
    int16_t offsets[16];
    offsets[1] = 0;
    for (int i = 1; i < 15; i++)
        offsets[i + 1] = (int16_t)(offsets[i] + h->counts[i]);
    for (int i = 0; i < num; i++)
    {
        if (lengths[i] > 0 && lengths[i] < 16)
            h->syms[offsets[lengths[i]]++] = (int16_t)i;
    }
}

static int png_decode_sym(png_bits_t* b, const png_huff_t* h)
{
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= 15; len++)
    {
        code |= (int)png_read_bits(b, 1);
        int count = h->counts[len];
        if (code - count < first)
            return h->syms[index + (code - first)];
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    return -1;
}

static int png_inflate_zlib(const uint8_t* in, size_t in_len, uint8_t* out, size_t out_cap, size_t* out_len)
{
    if (in_len < 6U) return -1;
    uint8_t cmf = in[0], flg = in[1];
    if ((cmf & 0x0FU) != 8U) return -1;
    if ((((uint32_t)cmf << 8) | flg) % 31U != 0U) return -1;
    size_t start = 2U;
    if (flg & 0x20U) start += 4U; /* FDICT */
    if (start >= in_len) return -1;

    static const uint16_t len_base[29] = {
        3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258
    };
    static const uint8_t len_ext[29] = {
        0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0
    };
    static const uint16_t dist_base[30] = {
        1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,
        1025,1537,2049,3073,4097,6145,8193,12289,16385,24577
    };
    static const uint8_t dist_ext[30] = {
        0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13
    };
    static const uint8_t cl_order[19] = {
        16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15
    };

    png_bits_t br = { in + start, in_len - start, 0, 0, 0 };
    size_t op = 0;
    int bfinal = 0;

    while (!bfinal)
    {
        bfinal = (int)png_read_bits(&br, 1);
        int btype = (int)png_read_bits(&br, 2);

        if (btype == 0)
        {
            /* Stored block */
            int drop = br.bitcnt & 7;
            if (drop) (void)png_read_bits(&br, drop);
            if (br.pos + 4U > br.len) return -1;
            uint16_t blen = (uint16_t)br.src[br.pos] | ((uint16_t)br.src[br.pos + 1] << 8);
            br.pos += 4U;
            if (br.pos + blen > br.len || op + blen > out_cap) return -1;
            memcpy(out + op, br.src + br.pos, blen);
            br.pos += blen;
            op += blen;
            continue;
        }
        if (btype != 1 && btype != 2) return -1;

        png_huff_t lit_h, dist_h;
        if (btype == 1)
        {
            uint8_t ll[288], dl[32];
            for (int i = 0; i <= 143; i++) ll[i] = 8;
            for (int i = 144; i <= 255; i++) ll[i] = 9;
            for (int i = 256; i <= 279; i++) ll[i] = 7;
            for (int i = 280; i <= 287; i++) ll[i] = 8;
            for (int i = 0; i < 32; i++) dl[i] = 5;
            png_build_huff(&lit_h, ll, 288);
            png_build_huff(&dist_h, dl, 32);
        }
        else
        {
            int hlit = (int)png_read_bits(&br, 5) + 257;
            int hdist = (int)png_read_bits(&br, 5) + 1;
            int hclen = (int)png_read_bits(&br, 4) + 4;
            if (hlit > 286 || hdist > 30) return -1;
            uint8_t cll[19];
            memset(cll, 0, sizeof(cll));
            for (int i = 0; i < hclen; i++)
                cll[cl_order[i]] = (uint8_t)png_read_bits(&br, 3);
            png_huff_t cl_h;
            png_build_huff(&cl_h, cll, 19);

            uint8_t lengths[320];
            memset(lengths, 0, sizeof(lengths));
            int total = hlit + hdist;
            int idx = 0;
            while (idx < total)
            {
                int sym = png_decode_sym(&br, &cl_h);
                if (sym < 0) return -1;
                if (sym < 16)
                {
                    lengths[idx++] = (uint8_t)sym;
                }
                else
                {
                    int rep = 0;
                    uint8_t val = 0;
                    if (sym == 16)
                    {
                        if (idx == 0) return -1;
                        val = lengths[idx - 1];
                        rep = (int)png_read_bits(&br, 2) + 3;
                    }
                    else if (sym == 17)
                    {
                        rep = (int)png_read_bits(&br, 3) + 3;
                    }
                    else
                    {
                        rep = (int)png_read_bits(&br, 7) + 11;
                    }
                    if (idx + rep > total) return -1;
                    while (rep-- > 0) lengths[idx++] = val;
                }
            }
            png_build_huff(&lit_h, lengths, hlit);
            png_build_huff(&dist_h, lengths + hlit, hdist);
        }

        for (;;)
        {
            int sym = png_decode_sym(&br, &lit_h);
            if (sym < 0) return -1;
            if (sym < 256)
            {
                if (op >= out_cap) return -1;
                out[op++] = (uint8_t)sym;
            }
            else if (sym == 256)
            {
                break;
            }
            else
            {
                int li = sym - 257;
                if (li < 0 || li >= 29) return -1;
                uint32_t mlen = (uint32_t)len_base[li] + png_read_bits(&br, len_ext[li]);
                int dsym = png_decode_sym(&br, &dist_h);
                if (dsym < 0 || dsym >= 30) return -1;
                uint32_t dist = (uint32_t)dist_base[dsym] + png_read_bits(&br, dist_ext[dsym]);
                if (dist == 0U || dist > op || op + mlen > out_cap) return -1;
                for (uint32_t k = 0; k < mlen; k++)
                {
                    out[op] = out[op - dist];
                    op++;
                }
            }
        }
    }

    if (out_len) *out_len = op;
    return 0;
}

static uint8_t png_paeth(uint8_t a, uint8_t b, uint8_t c)
{
    int p = (int)a + (int)b - (int)c;
    int pa = p > (int)a ? p - (int)a : (int)a - p;
    int pb = p > (int)b ? p - (int)b : (int)b - p;
    int pc = p > (int)c ? p - (int)c : (int)c - p;
    if (pa <= pb && pa <= pc) return a;
    if (pb <= pc) return b;
    return c;
}

static uint32_t png_be32(const uint8_t* p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

static int be_decode_png(const uint8_t* raw, size_t raw_len,
                         uint16_t* out_w, uint16_t* out_h, uint32_t** out_px)
{
    static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
    if (raw_len < 33U || memcmp(raw, sig, 8) != 0) return -1;

    uint32_t w = 0, h = 0;
    uint8_t bit_depth = 0, color_type = 0, interlace = 0;
    uint8_t plte[256 * 3];
    uint8_t trns[256];
    int plte_len = 0;
    memset(trns, 255, sizeof(trns));

    uint8_t* idat = (uint8_t*)kmalloc(raw_len);
    if (!idat) return -1;
    size_t idat_len = 0;

    size_t pos = 8U;
    while (pos + 12U <= raw_len)
    {
        uint32_t clen = png_be32(raw + pos);
        const uint8_t* ctype = raw + pos + 4U;
        const uint8_t* cdata = raw + pos + 8U;
        if (pos + 12U + clen > raw_len) break;

        if (memcmp(ctype, "IHDR", 4) == 0 && clen >= 13U)
        {
            w = png_be32(cdata);
            h = png_be32(cdata + 4);
            bit_depth = cdata[8];
            color_type = cdata[9];
            interlace = cdata[12];
        }
        else if (memcmp(ctype, "PLTE", 4) == 0)
        {
            size_t copy = clen;
            if (copy > sizeof(plte)) copy = sizeof(plte);
            memcpy(plte, cdata, copy);
            plte_len = (int)(copy / 3U);
        }
        else if (memcmp(ctype, "tRNS", 4) == 0 && color_type == 3U)
        {
            size_t copy = clen;
            if (copy > sizeof(trns)) copy = sizeof(trns);
            memcpy(trns, cdata, copy);
        }
        else if (memcmp(ctype, "IDAT", 4) == 0)
        {
            if (idat_len + clen <= raw_len)
            {
                memcpy(idat + idat_len, cdata, clen);
                idat_len += clen;
            }
        }
        else if (memcmp(ctype, "IEND", 4) == 0)
        {
            break;
        }
        pos += 12U + clen;
    }

    if (w == 0 || h == 0 || w > 1024 || h > 1024 || bit_depth != 8U || interlace != 0U || idat_len == 0)
    {
        kfree(idat);
        return -1;
    }

    uint32_t bpp = 0;
    if (color_type == 0U || color_type == 3U) bpp = 1U;
    else if (color_type == 2U) bpp = 3U;
    else if (color_type == 4U) bpp = 2U;
    else if (color_type == 6U) bpp = 4U;
    else { kfree(idat); return -1; }

    size_t stride = (size_t)w * bpp;
    size_t scan_size = (stride + 1U) * (size_t)h;
    uint8_t* scan = (uint8_t*)kmalloc(scan_size);
    if (!scan) { kfree(idat); return -1; }

    size_t dec_len = 0;
    int irc = png_inflate_zlib(idat, idat_len, scan, scan_size, &dec_len);
    kfree(idat);
    if (irc != 0 || dec_len < scan_size)
    {
        kfree(scan);
        return -1;
    }

    /* Unfilter scanlines in-place */
    for (uint32_t y = 0; y < h; y++)
    {
        uint8_t* row = scan + (size_t)y * (stride + 1U);
        uint8_t ftype = row[0];
        uint8_t* cur = row + 1U;
        uint8_t* prev = (y > 0) ? (cur - (stride + 1U)) : NULL;

        for (size_t x = 0; x < stride; x++)
        {
            uint8_t a = (x >= bpp) ? cur[x - bpp] : 0U;
            uint8_t b = prev ? prev[x] : 0U;
            uint8_t c = (prev && x >= bpp) ? prev[x - bpp] : 0U;
            if (ftype == 1U) cur[x] = (uint8_t)(cur[x] + a);
            else if (ftype == 2U) cur[x] = (uint8_t)(cur[x] + b);
            else if (ftype == 3U) cur[x] = (uint8_t)(cur[x] + (((uint32_t)a + (uint32_t)b) >> 1));
            else if (ftype == 4U) cur[x] = (uint8_t)(cur[x] + png_paeth(a, b, c));
        }
    }

    uint32_t* px = (uint32_t*)kmalloc((size_t)w * (size_t)h * sizeof(uint32_t));
    if (!px) { kfree(scan); return -1; }

    for (uint32_t y = 0; y < h; y++)
    {
        const uint8_t* cur = scan + (size_t)y * (stride + 1U) + 1U;
        for (uint32_t x = 0; x < w; x++)
        {
            uint32_t r = 255, g = 255, b = 255, a = 255;
            if (color_type == 6U)
            {
                r = cur[x * 4U + 0]; g = cur[x * 4U + 1]; b = cur[x * 4U + 2]; a = cur[x * 4U + 3];
            }
            else if (color_type == 2U)
            {
                r = cur[x * 3U + 0]; g = cur[x * 3U + 1]; b = cur[x * 3U + 2];
            }
            else if (color_type == 3U)
            {
                int pi = cur[x];
                if (pi < plte_len)
                {
                    r = plte[pi * 3 + 0]; g = plte[pi * 3 + 1]; b = plte[pi * 3 + 2];
                    a = trns[pi];
                }
            }
            else if (color_type == 4U)
            {
                r = g = b = cur[x * 2U + 0]; a = cur[x * 2U + 1];
            }
            else if (color_type == 0U)
            {
                r = g = b = cur[x];
            }
            /* Beyaz arka plan uzerine alpha karistirma */
            if (a < 255U)
            {
                r = (r * a + 255U * (255U - a)) / 255U;
                g = (g * a + 255U * (255U - a)) / 255U;
                b = (b * a + 255U * (255U - a)) / 255U;
            }
            px[(size_t)y * (size_t)w + (size_t)x] = 0xFF000000U | (r << 16) | (g << 8) | b;
        }
    }

    kfree(scan);
    *out_w = (uint16_t)w;
    *out_h = (uint16_t)h;
    *out_px = px;
    return 0;
}

int be_register_image(be_engine_t* eng, const char* src, const uint8_t* raw, size_t raw_len)
{
    if (!eng || !src || src[0] == '\0' || !raw || raw_len < 12U) return -1;

    uint16_t w = 0, h = 0;
    uint32_t* px = NULL;
    if (be_decode_png(raw, raw_len, &w, &h, &px) != 0 &&
        be_decode_bmp(raw, raw_len, &w, &h, &px) != 0 &&
        be_decode_ppm(raw, raw_len, &w, &h, &px) != 0)
        return -1;

    int slot = -1;
    for (int i = 0; i < 16; i++)
    {
        if (eng->images[i].used && strcmp(eng->images[i].src, src) == 0)
        {
            if (eng->images[i].pixels) kfree(eng->images[i].pixels);
            slot = i;
            break;
        }
        if (!eng->images[i].used && slot < 0)
            slot = i;
    }
    if (slot < 0) { slot = 0; if (eng->images[0].pixels) kfree(eng->images[0].pixels); }

    strncpy(eng->images[slot].src, src, BE_URL_MAX - 1U);
    eng->images[slot].src[BE_URL_MAX - 1U] = '\0';
    eng->images[slot].width = w;
    eng->images[slot].height = h;
    eng->images[slot].pixels = px;
    eng->images[slot].used = 1U;
    if (slot + 1 > eng->image_count) eng->image_count = slot + 1;
    return slot;
}

be_hit_type_t be_hit_test(const be_engine_t* eng, int32_t doc_x, int32_t doc_y, int32_t* out_idx)
{
    if (out_idx) *out_idx = -1;
    if (!eng || eng->render_root < 0) return BE_HIT_NONE;
    return be_hit_test_full_rec(eng, eng->render_root, doc_x, doc_y, out_idx);
}

void be_input_focus(be_engine_t* eng, int32_t dom_idx)
{
    if (!eng) return;
    if (dom_idx < 0 || dom_idx >= eng->dom_count)
    {
        eng->focused_input_dom = -1;
        return;
    }
    eng->focused_input_dom = dom_idx;
}

int be_input_key(be_engine_t* eng, char key)
{
    if (!eng || eng->focused_input_dom < 0 || eng->focused_input_dom >= eng->dom_count)
        return 0;

    be_node_t* n = &eng->dom[eng->focused_input_dom];
    if (n->type != BE_NODE_ELEMENT || !be_eq_ci(n->tag, "input"))
        return 0;

    size_t len = strlen(n->val);
    if (key == 0x1B) /* Esc */
    {
        eng->focused_input_dom = -1;
        return 1;
    }
    if (key == '\n' || key == '\r')
    {
        return 2; /* Formu gonder */
    }
    if (key == '\b' || key == 127)
    {
        if (len > 0) n->val[len - 1] = '\0';
        return 1;
    }
    if (key >= 32 && key <= 126 && len + 1 < sizeof(n->val))
    {
        n->val[len] = key;
        n->val[len + 1] = '\0';
        return 1;
    }
    return 0;
}

static size_t be_url_encode_append(char* dst, size_t dst_size, size_t pos, const char* src)
{
    static const char hex[] = "0123456789ABCDEF";
    for (size_t i = 0; src[i] != '\0'; i++)
    {
        unsigned char c = (unsigned char)src[i];
        int safe = ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                    (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~');
        if (safe)
        {
            if (pos + 1 >= dst_size) break;
            dst[pos++] = (char)c;
        }
        else if (c == ' ')
        {
            if (pos + 1 >= dst_size) break;
            dst[pos++] = '+';
        }
        else
        {
            if (pos + 3 >= dst_size) break;
            dst[pos++] = '%';
            dst[pos++] = hex[(c >> 4) & 0x0FU];
            dst[pos++] = hex[c & 0x0FU];
        }
    }
    if (pos < dst_size) dst[pos] = '\0';
    return pos;
}

static void be_collect_form_inputs(const be_engine_t* eng, int32_t node_idx,
                                   char* qs, size_t qs_size, size_t* qs_pos, int* first)
{
    if (node_idx < 0 || node_idx >= eng->dom_count) return;
    const be_node_t* n = &eng->dom[node_idx];

    if (n->type == BE_NODE_ELEMENT && be_eq_ci(n->tag, "input") && n->name[0] != '\0')
    {
        if (!be_eq_ci(n->input_type, "submit") &&
            !be_eq_ci(n->input_type, "button") &&
            !be_eq_ci(n->input_type, "reset"))
        {
            if (*qs_pos + 2 < qs_size)
            {
                if (!*first) qs[(*qs_pos)++] = '&';
                *first = 0;
                *qs_pos = be_url_encode_append(qs, qs_size, *qs_pos, n->name);
                if (*qs_pos + 1 < qs_size) qs[(*qs_pos)++] = '=';
                *qs_pos = be_url_encode_append(qs, qs_size, *qs_pos, n->val);
            }
        }
    }

    for (int32_t ch = n->first_child; ch >= 0; ch = eng->dom[ch].next_sibling)
        be_collect_form_inputs(eng, ch, qs, qs_size, qs_pos, first);
}

int be_build_form_submit_url(const be_engine_t* eng, int32_t trigger_dom_idx,
                             const char* base_url, char* out_url, size_t out_size)
{
    if (!eng || !out_url || out_size < 16 || trigger_dom_idx < 0 || trigger_dom_idx >= eng->dom_count)
        return -1;

    /* En yakin <form> atasini bul */
    int32_t form_idx = -1;
    int32_t scan = trigger_dom_idx;
    while (scan >= 0)
    {
        if (eng->dom[scan].type == BE_NODE_ELEMENT && be_eq_ci(eng->dom[scan].tag, "form"))
        {
            form_idx = scan;
            break;
        }
        scan = eng->dom[scan].parent;
    }

    const char* action = (form_idx >= 0 && eng->dom[form_idx].action[0] != '\0')
                       ? eng->dom[form_idx].action
                       : (base_url ? base_url : "");
    if (action[0] == '\0')
        return -1;

    /* Goreceli action URL'sini base_url ile birlestir */
    char resolved[BE_URL_MAX];
    resolved[0] = '\0';
    if (be_starts_ci(action, "http://") || be_starts_ci(action, "https://"))
    {
        strncpy(resolved, action, sizeof(resolved) - 1);
    }
    else if (action[0] == '/' && base_url != NULL && base_url[0] != '\0')
    {
        const char* scheme_end = strstr(base_url, "://");
        const char* path_start = scheme_end ? strchr(scheme_end + 3, '/') : NULL;
        size_t origin_len = path_start ? (size_t)(path_start - base_url) : strlen(base_url);
        if (origin_len >= sizeof(resolved) - 2) origin_len = sizeof(resolved) - 2;
        memcpy(resolved, base_url, origin_len);
        resolved[origin_len] = '\0';
        snprintf(resolved + origin_len, sizeof(resolved) - origin_len, "%s", action);
    }
    else
    {
        strncpy(resolved, action, sizeof(resolved) - 1);
    }
    resolved[sizeof(resolved) - 1] = '\0';

    char qs[192];
    qs[0] = '\0';
    size_t qs_pos = 0;
    int first = 1;
    if (form_idx >= 0)
    {
        be_collect_form_inputs(eng, form_idx, qs, sizeof(qs), &qs_pos, &first);
    }
    else if (be_eq_ci(eng->dom[trigger_dom_idx].tag, "input") &&
             eng->dom[trigger_dom_idx].name[0] != '\0')
    {
        qs_pos = be_url_encode_append(qs, sizeof(qs), qs_pos, eng->dom[trigger_dom_idx].name);
        if (qs_pos + 1 < sizeof(qs)) qs[qs_pos++] = '=';
        qs_pos = be_url_encode_append(qs, sizeof(qs), qs_pos, eng->dom[trigger_dom_idx].val);
    }

    if (qs[0] != '\0')
    {
        const char* sep = (strchr(resolved, '?') != NULL) ? "&" : "?";
        snprintf(out_url, out_size, "%s%s%s", resolved, sep, qs);
    }
    else
    {
        strncpy(out_url, resolved, out_size - 1);
        out_url[out_size - 1] = '\0';
    }
    return 0;
}
