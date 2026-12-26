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
    if (be_starts_ci(p, "red"))     { *out = 0xFFDC2626U; return 1; }
    if (be_starts_ci(p, "green"))   { *out = 0xFF16A34AU; return 1; }
    if (be_starts_ci(p, "blue"))    { *out = 0xFF2563EBU; return 1; }
    if (be_starts_ci(p, "yellow"))  { *out = 0xFFEAB308U; return 1; }
    if (be_starts_ci(p, "orange"))  { *out = 0xFFEA580CU; return 1; }
    if (be_starts_ci(p, "purple"))  { *out = 0xFF7E22CEU; return 1; }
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
        uint32_t c = 0;
        if (be_parse_color(val, &c)) { rule->bg_color = c; rule->has_bg = (c != 0U); }
    }
    else if (be_eq_ci(prop, "border"))
    {
        const char* p = val;
        while (*p != '\0')
        {
            p = be_skip_ws(p);
            if (*p >= '0' && *p <= '9') { rule->border_w = (int16_t)be_parse_px(p); if (rule->border_w < 1) rule->border_w = 1; }
            else if (*p == '#' || be_starts_ci(p, "rgb(") ||
                     be_starts_ci(p, "black") || be_starts_ci(p, "red") ||
                     be_starts_ci(p, "blue") || be_starts_ci(p, "green") ||
                     be_starts_ci(p, "gray") || be_starts_ci(p, "grey") ||
                     be_starts_ci(p, "silver"))
            {
                uint32_t c = 0;
                if (be_parse_color(p, &c)) { rule->border_color = c; rule->has_border = 1; }
            }
            while (*p != '\0' && !be_is_ws(*p)) p++;
        }
        if (rule->has_border && rule->border_w == 0) rule->border_w = 1;
    }
    else if (be_eq_ci(prop, "border-color"))
    {
        uint32_t c = 0;
        if (be_parse_color(val, &c)) { rule->border_color = c; rule->has_border = 1; if (rule->border_w == 0) rule->border_w = 1; }
    }
    else if (be_eq_ci(prop, "border-width"))
    {
        int bw = be_parse_px(val);
        if (bw > 0) { rule->border_w = (int16_t)bw; rule->has_border = 1; }
    }
    else if (be_eq_ci(prop, "margin"))
    {
        be_parse_box_shorthand(val, &rule->margin_t, &rule->margin_r, &rule->margin_b, &rule->margin_l);
        rule->has_margin = 1;
    }
    else if (be_eq_ci(prop, "margin-top"))    { rule->margin_t = (int16_t)be_parse_px(val); rule->has_margin = 1; }
    else if (be_eq_ci(prop, "margin-bottom")) { rule->margin_b = (int16_t)be_parse_px(val); rule->has_margin = 1; }
    else if (be_eq_ci(prop, "margin-left"))   { rule->margin_l = (int16_t)be_parse_px(val); rule->has_margin = 1; }
    else if (be_eq_ci(prop, "margin-right"))  { rule->margin_r = (int16_t)be_parse_px(val); rule->has_margin = 1; }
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
        int w = be_parse_px(val);
        if (w > 0 && w <= 1200) rule->width_px = (int16_t)w;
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
}

static void be_parse_decl_list(be_css_rule_t* rule, const char* decls, size_t len)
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
        if (plen > 0 && vlen > 0)
            be_apply_decl(rule, prop, val);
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
            p += 2;
            continue;
        }
        while (p < end && be_is_ws(*p)) p++;
        if (p >= end) break;
        const char* sel_start = p;
        while (p < end && *p != '{' && *p != '}') p++;
        if (p >= end || *p == '}') { p++; continue; }
        const char* sel_end = p;
        p++; /* skip '{' */
        const char* body_start = p;
        while (p < end && *p != '}') p++;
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
            be_parse_decl_list(rule, body_start, body_len);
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
            be_get_attr(attrs, "alt", n->alt, sizeof(n->alt));
            be_get_attr(attrs, "value", n->val, sizeof(n->val));
            if (n->val[0] == '\0') be_get_attr(attrs, "placeholder", n->val, sizeof(n->val));
            be_get_attr(attrs, "style", n->style_attr, sizeof(n->style_attr));
            be_get_attr(attrs, "type", n->input_type, sizeof(n->input_type));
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
    if (sel[0] == '#') return (node->id[0] != '\0' && be_eq_ci(node->id, sel + 1));
    if (sel[0] == '.') return be_class_contains(node->cls, sel + 1);
    const char* dot = strchr(sel, '.');
    if (dot != NULL)
    {
        size_t tlen = (size_t)(dot - sel);
        if (strlen(node->tag) != tlen) return 0;
        for (size_t i = 0; i < tlen; i++)
            if (be_tolower((uint8_t)node->tag[i]) != be_tolower((uint8_t)sel[i])) return 0;
        return be_class_contains(node->cls, dot + 1);
    }
    return be_eq_ci(node->tag, sel);
}

static void be_merge_rule(be_computed_style_t* st, const be_css_rule_t* r)
{
    if (r->has_display)     st->display = r->display;
    if (r->has_color)       st->color = r->color;
    if (r->has_bg)          { st->bg_color = r->bg_color; st->has_bg = 1; }
    if (r->has_border)      { st->border_color = r->border_color; st->border_w = r->border_w; st->has_border = 1; }
    if (r->has_margin)      { st->margin_t = r->margin_t; st->margin_r = r->margin_r; st->margin_b = r->margin_b; st->margin_l = r->margin_l; }
    if (r->has_pad)         { st->pad_t = r->pad_t; st->pad_r = r->pad_r; st->pad_b = r->pad_b; st->pad_l = r->pad_l; }
    if (r->width_px > 0)    st->width_px = r->width_px;
    if (r->height_px > 0)   st->height_px = r->height_px;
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
}

static int be_is_skipped_element(const char* tag)
{
    return (be_eq_ci(tag, "head") || be_eq_ci(tag, "script") || be_eq_ci(tag, "style") ||
            be_eq_ci(tag, "meta") || be_eq_ci(tag, "link") || be_eq_ci(tag, "title") ||
            be_eq_ci(tag, "noscript") || be_eq_ci(tag, "svg"));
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
    if (be_eq_ci(t, "h1")) { out->font_scale = 3; out->bold = 1; out->color = 0xFF0F2C59U; out->margin_t = 8; out->margin_b = 6; }
    else if (be_eq_ci(t, "h2")) { out->font_scale = 2; out->bold = 1; out->color = 0xFF1E3A8AU; out->margin_t = 6; out->margin_b = 5; }
    else if (be_eq_ci(t, "h3") || be_eq_ci(t, "h4") || be_eq_ci(t, "h5") || be_eq_ci(t, "h6"))
    { out->font_scale = 1; out->bold = 1; out->color = 0xFF1D4ED8U; out->margin_t = 5; out->margin_b = 3; }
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
    { out->bg_color = 0xFF2563EBU; out->has_bg = 1; out->color = 0xFFFFFFFFU; out->bold = 1; out->pad_t = out->pad_b = 3; out->pad_l = out->pad_r = 8; }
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
            if (be_selector_matches(dom, r->selector))
                be_merge_rule(out, r);
        }
    }

    /* Satir ici style="..." her zaman en yuksek oncelige sahiptir */
    if (dom->style_attr[0] != '\0')
    {
        be_css_rule_t inline_r;
        memset(&inline_r, 0, sizeof(inline_r));
        be_parse_decl_list(&inline_r, dom->style_attr, strlen(dom->style_attr));
        be_merge_rule(out, &inline_r);
    }

    if (be_eq_ci(t, "body") && out->has_bg)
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
        int32_t bw = (dn->alt[0] ? (int32_t)strlen(dn->alt) : 6) * 6 + 48;
        if (bw > avail_w) bw = avail_w;
        rn->x = x; rn->y = *inline_y + 2; rn->w = bw; rn->h = 24;
        *inline_y += 30;
        return;
    }
    if (dn->type == BE_NODE_ELEMENT && be_eq_ci(dn->tag, "input"))
    {
        int32_t bw = (dn->val[0] ? (int32_t)strlen(dn->val) : 18) * 6 + 18;
        if (bw < 120) bw = 120;
        if (*inline_x + bw > x + avail_w && *inline_x > x)
        { *inline_y += (*inline_lh > 0 ? *inline_lh : 18) + 4; *inline_x = x; *inline_lh = 0; }
        rn->x = *inline_x; rn->y = *inline_y; rn->w = bw; rn->h = 20;
        *inline_x += bw + 6;
        if (*inline_lh < 22) *inline_lh = 22;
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

        /* Satirdan tasarsa satir sayisina gore yuksekligi genislet */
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
        if (s->width_px > 0 && s->width_px < bw) bw = s->width_px;
        if (bw < 20) bw = 20;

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
        }
        else
        {
            int32_t cur_x = cx;
            int32_t cur_y = cy;
            int32_t row_h = 0;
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
                if (used_h > row_h) row_h = used_h;
            }
            ch_total = (cur_y - cy) + row_h;
        }

        if (s->height_px > ch_total) ch_total = s->height_px;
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

    /* BLOCK ELEMENT (Box Model: margin + border + padding + content) */
    if (s->display == BE_DISPLAY_BLOCK)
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
        if (s->width_px > 0 && s->width_px < bw) bw = s->width_px;
        if (bw < 20) bw = 20;

        int32_t cx = bx + s->border_w + s->pad_l;
        int32_t cy = by + s->border_w + s->pad_t;
        int32_t cw = bw - (s->border_w * 2) - s->pad_l - s->pad_r;
        if (cw < 16) cw = 16;

        int32_t ix = cx, iy = cy, ilh = 0;
        for (int32_t ch = rn->first_child; ch >= 0; ch = eng->render[ch].next_sibling)
            be_layout_node(eng, ch, cx, iy, cw, &ix, &iy, &ilh);

        int32_t ch_total = (iy - cy) + ilh;
        if (s->height_px > ch_total) ch_total = s->height_px;

        rn->content_x = cx; rn->content_y = cy; rn->content_w = cw; rn->content_h = ch_total;
        rn->x = bx; rn->y = by; rn->w = bw;
        rn->h = ch_total + s->pad_t + s->pad_b + s->border_w * 2;

        *inline_y = rn->y + rn->h + s->margin_b;
        *inline_x = x;
        *inline_lh = 0;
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

static void be_paint_node(const be_engine_t* eng, int32_t ridx,
                          int32_t vp_x, int32_t vp_y, uint32_t vp_w, uint32_t vp_h,
                          int32_t scroll_y, const char* search_query)
{
    const be_render_node_t* rn = &eng->render[ridx];
    const be_node_t* dn = &eng->dom[rn->dom_idx];
    const be_computed_style_t* s = &rn->style;

    int32_t dx = vp_x + rn->x;
    int32_t dy = vp_y + rn->y - scroll_y;
    int32_t vp_top = vp_y + 2;
    int32_t vp_bot = vp_y + (int32_t)vp_h - 2;
    int32_t vp_right = vp_x + (int32_t)vp_w - 2;

    int visible = (dy + rn->h >= vp_top && dy <= vp_bot && rn->w > 0 && rn->h > 0);

    if (visible)
    {
        /* Arka plan / kenarlik kutusu */
        if (s->has_bg || s->has_border)
        {
            int32_t cy1 = (dy < vp_top) ? vp_top : dy;
            int32_t cy2 = (dy + rn->h > vp_bot) ? vp_bot : (dy + rn->h);
            int32_t cw = rn->w;
            if (dx + cw > vp_right) cw = vp_right - dx;
            if (cy2 > cy1 && cw > 0)
            {
                if (s->has_bg && s->bg_color != 0U)
                    graphics_fill_rect(dx, cy1, (uint32_t)cw, (uint32_t)(cy2 - cy1), s->bg_color);
                if (s->has_border && s->border_color != 0U)
                    graphics_draw_rect(dx, cy1, (uint32_t)cw, (uint32_t)(cy2 - cy1), s->border_color);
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
        /* <img> */
        else if (dn->type == BE_NODE_ELEMENT && be_eq_ci(dn->tag, "img"))
        {
            char lbl[80];
            snprintf(lbl, sizeof(lbl), "[IMG] %s", dn->alt[0] ? dn->alt : "Image");
            graphics_fill_rect(dx, dy, (uint32_t)rn->w, (uint32_t)rn->h, 0xFFEFF6FFU);
            graphics_draw_rect(dx, dy, (uint32_t)rn->w, (uint32_t)rn->h,
                               s->link_idx >= 0 ? 0xFF2563EBU : 0xFF93C5FDU);
            if (dy + 6 >= vp_top && dy + 16 <= vp_bot)
                graphics_draw_string(dx + 8, dy + 7, lbl, 0xFF1E40AFU, 0, 1);
        }
        /* <input> */
        else if (dn->type == BE_NODE_ELEMENT && be_eq_ci(dn->tag, "input"))
        {
            int is_btn = (be_eq_ci(dn->input_type, "submit") || be_eq_ci(dn->input_type, "button"));
            uint32_t bg = is_btn ? 0xFF303134U : 0xFF303134U;
            uint32_t bd = is_btn ? 0xFF3C4043U : 0xFF5F6368U;
            uint32_t fg = 0xFFE8EAEDU;
            graphics_fill_rect(dx + 2, dy, (uint32_t)(rn->w > 4 ? rn->w - 4 : rn->w), (uint32_t)rn->h, bg);
            graphics_fill_rect(dx, dy + 2, (uint32_t)rn->w, (uint32_t)(rn->h > 4 ? rn->h - 4 : rn->h), bg);
            graphics_draw_rect(dx, dy, (uint32_t)rn->w, (uint32_t)rn->h, bd);
            if (dy + 4 >= vp_top && dy + 16 <= vp_bot)
                graphics_draw_string(dx + 8, dy + 5, dn->val[0] ? dn->val : " ", fg, 0, 1);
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
                int32_t take = (int32_t)dn->text_len - pos;
                if (take > cpl) take = cpl;
                if (ly >= vp_top && ly + 8 <= vp_bot && dx < vp_right - 4)
                {
                    char chunk[160];
                    if (take >= (int32_t)sizeof(chunk)) take = (int32_t)sizeof(chunk) - 1;
                    memcpy(chunk, txt + pos, (size_t)take);
                    chunk[take] = '\0';
                    if (is_hit)
                        graphics_fill_rect(dx - 1, ly - 1, (uint32_t)(take * cw + 2), (uint32_t)(lh - 1), 0xFFFEF08AU);
                    uint32_t tc = is_hit ? 0xFF0F172AU : s->color;
                    graphics_draw_string(dx, ly, chunk, tc, 0, s->font_scale);
                    if (s->bold) graphics_draw_string(dx + 1, ly, chunk, tc, 0, s->font_scale);
                    if (s->underline)
                        graphics_draw_line(dx, ly + lh - 3, dx + take * cw, ly + lh - 3, tc);
                    if (s->strike)
                        graphics_draw_line(dx, ly + lh / 2, dx + take * cw, ly + lh / 2, tc);
                }
                pos += take;
                ly += lh;
            }
        }
    }

    for (int32_t ch = rn->first_child; ch >= 0; ch = eng->render[ch].next_sibling)
        be_paint_node(eng, ch, vp_x, vp_y, vp_w, vp_h, scroll_y, search_query);
}

void be_paint(const be_engine_t* eng,
              int32_t vp_x, int32_t vp_y, uint32_t vp_w, uint32_t vp_h,
              int32_t scroll_y, const char* search_query)
{
    if (!eng || eng->render_root < 0) return;
    be_paint_node(eng, eng->render_root, vp_x, vp_y, vp_w, vp_h, scroll_y, search_query);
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
        if (eng->dom[i].type == BE_NODE_ELEMENT && be_selector_matches(&eng->dom[i], sel))
            return i;
    }
    return -1;
}

/* ==================== Pipeline & Link Hit-Test ==================== */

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
