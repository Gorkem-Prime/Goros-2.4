#include "kernel.h"

/* GOROS 2.4 Not Defteri / Duzenleyici (Windows 11 koyu tema) */

#define NP_MAX_TABS     4
#define NP_BUF_CAP      16384
#define NP_TABBAR_H     32
#define NP_TOOLBAR_H    30
#define NP_STATUS_H     24
#define NP_HEADER_H     (NP_TABBAR_H + NP_TOOLBAR_H)

#define NP_COL_TABBAR   0xFF141210U
#define NP_COL_TAB_ACT  0xFF272727U
#define NP_COL_TAB_INA  0xFF1A1816U
#define NP_COL_TOOLBAR  0xFF202020U
#define NP_COL_EDITOR   0xFF272727U
#define NP_COL_STATUS   0xFF1F1F1FU
#define NP_COL_BORDER   0xFF3A3A3AU
#define NP_COL_TEXT     0xFFEAEAEA
#define NP_COL_MUTED    0xFFA0A0A0U
#define NP_COL_ACCENT   0xFF60CDFFU

typedef struct
{
    int used;
    char title[32];
    char path[VFS_PATH_MAX];
    char* text;
    size_t len;
    size_t cursor;
    size_t sel_start;
    size_t sel_end;
    int has_sel;
    int scroll_line;
    int dirty;
} np_tab_t;

typedef struct
{
    np_tab_t tabs[NP_MAX_TABS];
    int active;
    int active_menu; /* -1 = kapali, 0 = Dosya, 1 = Duzenle, 2 = Gorunum */
    int zoom;        /* yuzde: 100 */
    char status_msg[48];
} np_state_t;

static char np_clipboard[NP_BUF_CAP];
static size_t np_clipboard_len = 0;

static void np_clear_sel(np_tab_t* t)
{
    if (t == NULL) return;
    t->has_sel = 0;
    t->sel_start = 0;
    t->sel_end = 0;
}

static void np_delete_sel(np_tab_t* t)
{
    if (t == NULL || !t->has_sel || t->text == NULL) return;
    size_t a = t->sel_start < t->sel_end ? t->sel_start : t->sel_end;
    size_t b = t->sel_start < t->sel_end ? t->sel_end : t->sel_start;
    if (a > t->len) a = t->len;
    if (b > t->len) b = t->len;
    if (b > a)
    {
        memmove(t->text + a, t->text + b, t->len - b);
        t->len -= (b - a);
        t->text[t->len] = '\0';
        t->cursor = a;
        t->dirty = 1;
    }
    np_clear_sel(t);
}

static void np_copy_sel(const np_tab_t* t)
{
    if (t == NULL || !t->has_sel || t->text == NULL) return;
    size_t a = t->sel_start < t->sel_end ? t->sel_start : t->sel_end;
    size_t b = t->sel_start < t->sel_end ? t->sel_end : t->sel_start;
    if (a > t->len) a = t->len;
    if (b > t->len) b = t->len;
    size_t n = b - a;
    if (n >= sizeof(np_clipboard)) n = sizeof(np_clipboard) - 1;
    memcpy(np_clipboard, t->text + a, n);
    np_clipboard[n] = '\0';
    np_clipboard_len = n;
}

static void np_update_window_title(gui_window_t* window, np_state_t* st)
{
    if (window == NULL || st == NULL) return;
    if (st->active < 0 || st->active >= NP_MAX_TABS || !st->tabs[st->active].used)
    {
        window_set_title(window, "Notepad");
        return;
    }
    char wtitle[64];
    snprintf(wtitle, sizeof(wtitle), "%s%s - Notepad",
             st->tabs[st->active].dirty ? "*" : "",
             st->tabs[st->active].title);
    window_set_title(window, wtitle);
}

static int np_create_tab(np_state_t* st, const char* title, const char* path, const char* content)
{
    int slot = -1;
    for (int i = 0; i < NP_MAX_TABS; i++)
    {
        if (!st->tabs[i].used) { slot = i; break; }
    }
    if (slot < 0) return -1;

    char* buf = (char*)kcalloc(1, NP_BUF_CAP);
    if (buf == NULL) return -1;

    np_tab_t* t = &st->tabs[slot];
    memset(t, 0, sizeof(*t));
    t->used = 1;
    t->text = buf;
    strncpy(t->title, (title && title[0]) ? title : "Adsiz", sizeof(t->title) - 1);
    if (path != NULL && path[0] != '\0')
        strncpy(t->path, path, sizeof(t->path) - 1);

    if (content != NULL)
    {
        size_t n = strlen(content);
        if (n >= NP_BUF_CAP) n = NP_BUF_CAP - 1;
        memcpy(t->text, content, n);
        t->text[n] = '\0';
        t->len = n;
        t->cursor = n;
    }

    st->active = slot;
    st->active_menu = -1;
    return slot;
}

static void np_close_tab(gui_window_t* window, np_state_t* st, int idx)
{
    if (idx < 0 || idx >= NP_MAX_TABS || !st->tabs[idx].used) return;
    if (st->tabs[idx].text != NULL)
        kfree(st->tabs[idx].text);
    memset(&st->tabs[idx], 0, sizeof(st->tabs[idx]));

    int next = -1;
    for (int i = 0; i < NP_MAX_TABS; i++)
    {
        if (st->tabs[i].used) { next = i; break; }
    }
    if (next < 0)
    {
        np_create_tab(st, "Adsiz", NULL, NULL);
    }
    else
    {
        st->active = next;
    }
    np_update_window_title(window, st);
}

static void np_insert_str(np_tab_t* t, const char* s)
{
    if (t == NULL || t->text == NULL || s == NULL) return;
    size_t slen = strlen(s);
    if (slen == 0 || t->len + slen >= NP_BUF_CAP - 1) return;

    if (t->cursor < t->len)
        memmove(t->text + t->cursor + slen, t->text + t->cursor, t->len - t->cursor);
    memcpy(t->text + t->cursor, s, slen);
    t->len += slen;
    t->cursor += slen;
    t->text[t->len] = '\0';
    t->dirty = 1;
}

static void np_insert_char(np_tab_t* t, char c)
{
    char tmp[2];
    tmp[0] = c;
    tmp[1] = '\0';
    np_insert_str(t, tmp);
}

static void np_backspace(np_tab_t* t)
{
    if (t == NULL || t->text == NULL || t->cursor == 0 || t->len == 0) return;
    if (t->cursor < t->len)
        memmove(t->text + t->cursor - 1, t->text + t->cursor, t->len - t->cursor);
    t->cursor--;
    t->len--;
    t->text[t->len] = '\0';
    t->dirty = 1;
}

static void np_compute_cursor_lc(const np_tab_t* t, int* out_line, int* out_col)
{
    int line = 1;
    int col = 1;
    if (t != NULL && t->text != NULL)
    {
        size_t lim = (t->cursor <= t->len) ? t->cursor : t->len;
        for (size_t i = 0; i < lim; i++)
        {
            if (t->text[i] == '\n') { line++; col = 1; }
            else if (t->text[i] != '\r') { col++; }
        }
    }
    if (out_line) *out_line = line;
    if (out_col) *out_col = col;
}

static int np_count_lines(const np_tab_t* t)
{
    if (t == NULL || t->text == NULL || t->len == 0) return 1;
    int lines = 1;
    for (size_t i = 0; i < t->len; i++)
        if (t->text[i] == '\n') lines++;
    return lines;
}

static void np_ensure_cursor_visible(np_tab_t* t, uint32_t editor_h)
{
    int line = 1, col = 1;
    np_compute_cursor_lc(t, &line, &col);
    int line_idx = line - 1;
    int visible = (editor_h > 20) ? (int)((editor_h - 16) / 14) : 10;
    if (visible < 1) visible = 1;
    if (line_idx < t->scroll_line) t->scroll_line = line_idx;
    if (line_idx >= t->scroll_line + visible) t->scroll_line = line_idx - visible + 1;
    if (t->scroll_line < 0) t->scroll_line = 0;
}

static void np_save_active(gui_window_t* window, np_state_t* st)
{
    if (st->active < 0 || st->active >= NP_MAX_TABS || !st->tabs[st->active].used) return;
    np_tab_t* t = &st->tabs[st->active];

    if (t->path[0] == '\0')
    {
        if (vfs_lookup("/C/Users/GOROS/Documents") != NULL)
            strncpy(t->path, "/C/Users/GOROS/Documents/not.txt", sizeof(t->path) - 1);
        else
            strncpy(t->path, "/Home/Documents/not.txt", sizeof(t->path) - 1);
        strncpy(t->title, "not.txt", sizeof(t->title) - 1);
    }

    vfs_node_t* node = vfs_lookup(t->path);
    if (node == NULL)
        vfs_touch(t->path);
    node = vfs_lookup(t->path);
    if (node != NULL && vfs_write(node, t->text, t->len, 0) >= 0)
    {
        t->dirty = 0;
        strncpy(st->status_msg, "Saved", sizeof(st->status_msg) - 1);
    }
    else
    {
        strncpy(st->status_msg, "Save failed", sizeof(st->status_msg) - 1);
    }
    np_update_window_title(window, st);
}

static void np_draw_small_icon(int32_t x, int32_t y)
{
    /* Kucuk mavi Not Defteri simgesi */
    graphics_fill_rect(x + 2, y + 1, 12, 14, 0xFF3DA5D9U);
    graphics_draw_rect(x + 2, y + 1, 12, 14, 0xFFA6E1FFU);
    graphics_fill_rect(x + 4, y + 5, 8, 1, 0xFFFFFFFF);
    graphics_fill_rect(x + 4, y + 8, 8, 1, 0xFFFFFFFF);
    graphics_fill_rect(x + 4, y + 11, 5, 1, 0xFFFFFFFF);
}

static void np_draw(gui_window_t* window)
{
    np_state_t* st = (np_state_t*)window->user_data;
    if (st == NULL) return;

    int32_t ox = window->x;
    int32_t oy = window->y + GUI_TITLEBAR_HEIGHT;
    uint32_t w = window->width;
    uint32_t h = window->height - GUI_TITLEBAR_HEIGHT;

    /* 1. Ust sekme cubugu */
    graphics_fill_rect(ox, oy, w, NP_TABBAR_H, NP_COL_TABBAR);
    np_draw_small_icon(ox + 10, oy + 8);

    int32_t tx = ox + 32;
    for (int i = 0; i < NP_MAX_TABS; i++)
    {
        if (!st->tabs[i].used) continue;
        int active = (i == st->active);
        int32_t tw = 148;
        if (tx + tw + 30 > ox + (int32_t)w) tw = (ox + (int32_t)w) - tx - 30;
        if (tw < 60) break;

        graphics_fill_rect(tx, oy + 4, (uint32_t)tw, NP_TABBAR_H - 4,
                           active ? NP_COL_TAB_ACT : NP_COL_TAB_INA);
        if (active)
            graphics_draw_line(tx, oy + 4, tx + tw - 1, oy + 4, 0xFF4A4A4AU);

        char label[24];
        snprintf(label, sizeof(label), "%s%s", st->tabs[i].dirty ? "*" : "", st->tabs[i].title);
        graphics_draw_string(tx + 10, oy + 12, label,
                             active ? NP_COL_TEXT : NP_COL_MUTED, 0, 1);
        graphics_draw_string(tx + tw - 16, oy + 12, "x",
                             active ? NP_COL_TEXT : NP_COL_MUTED, 0, 1);
        tx += tw + 3;
    }

    /* + yeni sekme dugmesi */
    if (tx + 24 < ox + (int32_t)w)
    {
        graphics_draw_string(tx + 6, oy + 12, "+", NP_COL_TEXT, 0, 1);
    }

    /* 2. Menu ve bicimlendirme arac cubugu */
    int32_t ty = oy + NP_TABBAR_H;
    graphics_fill_rect(ox, ty, w, NP_TOOLBAR_H, NP_COL_TOOLBAR);
    graphics_draw_line(ox, ty + NP_TOOLBAR_H - 1, ox + (int32_t)w, ty + NP_TOOLBAR_H - 1, 0xFF2E2E2EU);

    graphics_draw_string(ox + 12, ty + 11, "File",   st->active_menu == 0 ? NP_COL_ACCENT : NP_COL_TEXT, 0, 1);
    graphics_draw_string(ox + 58, ty + 11, "Edit", st->active_menu == 1 ? NP_COL_ACCENT : NP_COL_TEXT, 0, 1);
    graphics_draw_string(ox + 118, ty + 11, "View", st->active_menu == 2 ? NP_COL_ACCENT : NP_COL_TEXT, 0, 1);

    /* Orta bicimlendirme simgeleri (fotograftaki gibi: H1, Liste, B, I, S, Link, Tablo, Ab) */
    if (w >= 460)
    {
        int32_t fx = ox + (int32_t)(w / 2) - 96;
        if (fx < ox + 178) fx = ox + 178;
        graphics_draw_string(fx,      ty + 11, "H1", NP_COL_TEXT, 0, 1);
        graphics_draw_string(fx + 28, ty + 11, "::", NP_COL_MUTED, 0, 1);
        graphics_draw_string(fx + 56, ty + 11, "B",  NP_COL_TEXT, 0, 1);
        graphics_draw_string(fx + 78, ty + 11, "I",  NP_COL_TEXT, 0, 1);
        graphics_draw_string(fx + 100, ty + 11, "S", NP_COL_TEXT, 0, 1);
        graphics_draw_string(fx + 122, ty + 11, "<>", NP_COL_MUTED, 0, 1);
        graphics_draw_string(fx + 148, ty + 11, "[]", NP_COL_MUTED, 0, 1);
        graphics_draw_string(fx + 174, ty + 11, "Ab", NP_COL_MUTED, 0, 1);
    }

    /* 3. Ana editor alani */
    int32_t ey = ty + NP_TOOLBAR_H;
    uint32_t eh = (h > NP_HEADER_H + NP_STATUS_H) ? (h - NP_HEADER_H - NP_STATUS_H) : 60;
    graphics_fill_rect(ox, ey, w, eh, NP_COL_EDITOR);

    np_tab_t* t = (st->active >= 0 && st->active < NP_MAX_TABS) ? &st->tabs[st->active] : NULL;
    int cur_line = 1, cur_col = 1;
    if (t != NULL && t->used && t->text != NULL)
    {
        np_compute_cursor_lc(t, &cur_line, &cur_col);
        int max_cols = (w > 28) ? (int)((w - 28) / 6) : 20;
        int max_rows = (eh > 16) ? (int)((eh - 12) / 14) : 4;

        int line = 0;
        size_t pos = 0;
        while (pos <= t->len && line < t->scroll_line + max_rows)
        {
            size_t line_start = pos;
            while (pos < t->len && t->text[pos] != '\n') pos++;
            size_t line_end = pos;

            if (line >= t->scroll_line)
            {
                int32_t ry = ey + 10 + (line - t->scroll_line) * 14;
                char rowbuf[220];
                int n = 0;
                for (size_t k = line_start; k < line_end && n < max_cols && n < (int)sizeof(rowbuf) - 1; k++)
                {
                    if (t->text[k] != '\r')
                        rowbuf[n++] = t->text[k];
                }
                rowbuf[n] = '\0';
                /* Secim vurgusu */
                if (t->has_sel)
                {
                    size_t sa = t->sel_start < t->sel_end ? t->sel_start : t->sel_end;
                    size_t sb = t->sel_start < t->sel_end ? t->sel_end : t->sel_start;
                    size_t ov_a = sa > line_start ? sa : line_start;
                    size_t ov_b = sb < line_end ? sb : line_end;
                    if (ov_b > ov_a)
                    {
                        int col_a = (int)(ov_a - line_start);
                        int col_b = (int)(ov_b - line_start);
                        if (col_a > max_cols) col_a = max_cols;
                        if (col_b > max_cols) col_b = max_cols;
                        if (col_b > col_a)
                            graphics_fill_rect(ox + 14 + col_a * 6, ry - 2,
                                               (uint32_t)((col_b - col_a) * 6), 13, 0xFF264F78U);
                    }
                }

                if (n > 0)
                    graphics_draw_string(ox + 14, ry, rowbuf, NP_COL_TEXT, 0, 1);

                /* Imlec (caret) */
                if (window->focused && t->cursor >= line_start && t->cursor <= line_end)
                {
                    int c_off = (int)(t->cursor - line_start);
                    if (c_off > max_cols) c_off = max_cols;
                    int32_t cx = ox + 14 + c_off * 6;
                    graphics_fill_rect(cx, ry - 1, 1, 12, 0xFFFFFFFF);
                }
            }

            if (pos < t->len && t->text[pos] == '\n') pos++;
            else break;
            line++;
        }
    }

    /* 4. Alt durum cubugu */
    int32_t sy = ey + (int32_t)eh;
    graphics_fill_rect(ox, sy, w, NP_STATUS_H, NP_COL_STATUS);
    graphics_draw_line(ox, sy, ox + (int32_t)w, sy, 0xFF333333U);

    char st_left[64];
    size_t chars = (t != NULL && t->used) ? t->len : 0;
    snprintf(st_left, sizeof(st_left), "Ln %d, Col %d   |   %llu chars",
             cur_line, cur_col, (unsigned long long)chars);
    graphics_draw_string(ox + 12, sy + 8, st_left, NP_COL_MUTED, 0, 1);

    if (w >= 460)
    {
        graphics_draw_string(ox + (int32_t)w - 290, sy + 8, "Plain text", NP_COL_MUTED, 0, 1);
        char zbuf[16];
        snprintf(zbuf, sizeof(zbuf), "%%%d", st->zoom);
        graphics_draw_string(ox + (int32_t)w - 190, sy + 8, zbuf, NP_COL_MUTED, 0, 1);
        graphics_draw_string(ox + (int32_t)w - 140, sy + 8, "CRLF  |  UTF-8", NP_COL_MUTED, 0, 1);
    }

    if (st->status_msg[0] != '\0')
        graphics_draw_string(ox + 220, sy + 8, st->status_msg, NP_COL_ACCENT, 0, 1);

    /* Acilir menuler */
    if (st->active_menu >= 0)
    {
        int32_t mx = ox + (st->active_menu == 0 ? 8 : (st->active_menu == 1 ? 54 : 114));
        int32_t my = ty + NP_TOOLBAR_H;
        graphics_fill_rect(mx, my, 138, 76, 0xFF2B2B2BU);
        graphics_draw_rect(mx, my, 138, 76, 0xFF4A4A4AU);
        if (st->active_menu == 0)
        {
            graphics_draw_string(mx + 10, my + 8,  "Yeni Sekme", NP_COL_TEXT, 0, 1);
            graphics_draw_string(mx + 10, my + 30, "Save (Ctrl+S)", NP_COL_TEXT, 0, 1);
            graphics_draw_string(mx + 10, my + 52, "Close Tab", NP_COL_TEXT, 0, 1);
        }
        else if (st->active_menu == 1)
        {
            graphics_draw_string(mx + 10, my + 8,  "Baslik (# )", NP_COL_TEXT, 0, 1);
            graphics_draw_string(mx + 10, my + 30, "List (- )", NP_COL_TEXT, 0, 1);
            graphics_draw_string(mx + 10, my + 52, "Clear All", NP_COL_TEXT, 0, 1);
        }
        else
        {
            graphics_draw_string(mx + 10, my + 8,  "Yakinlastir (+)", NP_COL_TEXT, 0, 1);
            graphics_draw_string(mx + 10, my + 30, "Uzaklastir (-)", NP_COL_TEXT, 0, 1);
            graphics_draw_string(mx + 10, my + 52, "Default (100%)", NP_COL_TEXT, 0, 1);
        }
    }
}

static gui_cursor_shape_t np_cursor(gui_window_t* window, int32_t x, int32_t y)
{
    uint32_t h = window->height - GUI_TITLEBAR_HEIGHT;
    int32_t eh = (h > NP_HEADER_H + NP_STATUS_H) ? (int32_t)(h - NP_HEADER_H - NP_STATUS_H) : 60;
    if (x >= 4 && x < (int32_t)window->width - 4 &&
        y >= NP_HEADER_H && y < NP_HEADER_H + eh)
        return GUI_CURSOR_IBEAM;
    return GUI_CURSOR_ARROW;
}

static void np_mouse(gui_window_t* window, int32_t x, int32_t y, uint8_t buttons)
{
    if ((buttons & MOUSE_BUTTON_LEFT) == 0) return;
    np_state_t* st = (np_state_t*)window->user_data;
    if (st == NULL) return;
    st->status_msg[0] = '\0';

    /* Acik menu tiklamasi */
    if (st->active_menu >= 0)
    {
        int32_t mx = (st->active_menu == 0 ? 8 : (st->active_menu == 1 ? 54 : 114));
        int32_t my = NP_HEADER_H;
        if (widgets_point_in_rect(x, y, mx, my, 138, 76))
        {
            int item = (y - my) / 24;
            np_tab_t* t = &st->tabs[st->active];
            if (st->active_menu == 0)
            {
                if (item == 0) { np_create_tab(st, "Adsiz", NULL, NULL); np_update_window_title(window, st); }
                else if (item == 1) np_save_active(window, st);
                else if (item == 2) np_close_tab(window, st, st->active);
            }
            else if (st->active_menu == 1 && t->used)
            {
                if (item == 0) np_insert_str(t, "# ");
                else if (item == 1) np_insert_str(t, "- ");
                else if (item == 2) { t->text[0] = '\0'; t->len = 0; t->cursor = 0; t->scroll_line = 0; t->dirty = 1; }
            }
            else if (st->active_menu == 2)
            {
                if (item == 0 && st->zoom < 200) st->zoom += 10;
                else if (item == 1 && st->zoom > 50) st->zoom -= 10;
                else if (item == 2) st->zoom = 100;
            }
            st->active_menu = -1;
            compositor_invalidate();
            return;
        }
        st->active_menu = -1;
    }

    /* Sekme cubugu */
    if (y >= 0 && y < NP_TABBAR_H)
    {
        int32_t tx = 32;
        for (int i = 0; i < NP_MAX_TABS; i++)
        {
            if (!st->tabs[i].used) continue;
            int32_t tw = 148;
            if (tx + tw + 30 > (int32_t)window->width) tw = (int32_t)window->width - tx - 30;
            if (tw < 60) break;

            if (x >= tx && x < tx + tw)
            {
                if (x >= tx + tw - 22)
                    np_close_tab(window, st, i);
                else
                {
                    st->active = i;
                    np_update_window_title(window, st);
                }
                compositor_invalidate();
                return;
            }
            tx += tw + 3;
        }
        if (x >= tx && x < tx + 26)
        {
            np_create_tab(st, "Adsiz", NULL, NULL);
            np_update_window_title(window, st);
            compositor_invalidate();
            return;
        }
        return;
    }

    /* Menu / Toolbar */
    if (y >= NP_TABBAR_H && y < NP_HEADER_H)
    {
        if (x >= 8 && x < 54) { st->active_menu = 0; compositor_invalidate(); return; }
        if (x >= 54 && x < 114) { st->active_menu = 1; compositor_invalidate(); return; }
        if (x >= 114 && x < 170) { st->active_menu = 2; compositor_invalidate(); return; }

        if (window->width >= 460 && st->active >= 0 && st->tabs[st->active].used)
        {
            np_tab_t* t = &st->tabs[st->active];
            int32_t fx = (int32_t)(window->width / 2) - 96;
            if (fx < 178) fx = 178;
            if (x >= fx && x < fx + 24)      np_insert_str(t, "# ");
            else if (x >= fx + 26 && x < fx + 50) np_insert_str(t, "- ");
            else if (x >= fx + 52 && x < fx + 72) np_insert_str(t, "****");
            else if (x >= fx + 74 && x < fx + 94) np_insert_str(t, "**");
            else if (x >= fx + 96 && x < fx + 116) np_insert_str(t, "~~~~");
            else if (x >= fx + 118 && x < fx + 142) np_insert_str(t, "[]()");
            else if (x >= fx + 144 && x < fx + 168) np_insert_str(t, "| | |");
            compositor_invalidate();
        }
        return;
    }

    /* Editor icinde tiklanan yere imlec koy */
    uint32_t h = window->height - GUI_TITLEBAR_HEIGHT;
    int32_t eh = (h > NP_HEADER_H + NP_STATUS_H) ? (int32_t)(h - NP_HEADER_H - NP_STATUS_H) : 60;
    if (y >= NP_HEADER_H && y < NP_HEADER_H + eh && st->active >= 0 && st->tabs[st->active].used)
    {
        np_tab_t* t = &st->tabs[st->active];
        int target_line = t->scroll_line + (y - (NP_HEADER_H + 8)) / 14;
        int target_col = (x > 14) ? (x - 14) / 6 : 0;
        if (target_line < 0) target_line = 0;

        int line = 0;
        size_t pos = 0;
        while (pos < t->len && line < target_line)
        {
            if (t->text[pos] == '\n') line++;
            pos++;
        }
        int col = 0;
        while (pos < t->len && t->text[pos] != '\n' && col < target_col)
        {
            pos++;
            col++;
        }
        t->cursor = pos;
        compositor_invalidate();
    }
}

static void np_scroll(gui_window_t* window, int32_t x, int32_t y, int8_t wheel)
{
    GOROS_UNUSED(x);
    GOROS_UNUSED(y);
    np_state_t* st = (np_state_t*)window->user_data;
    if (st == NULL || st->active < 0 || !st->tabs[st->active].used) return;
    np_tab_t* t = &st->tabs[st->active];
    int total = np_count_lines(t);
    t->scroll_line -= (int)wheel * 2;
    if (t->scroll_line < 0) t->scroll_line = 0;
    if (t->scroll_line >= total) t->scroll_line = total - 1;
    compositor_invalidate();
}

static void np_key(gui_window_t* window, char key)
{
    np_state_t* st = (np_state_t*)window->user_data;
    if (st == NULL || st->active < 0 || !st->tabs[st->active].used) return;
    np_tab_t* t = &st->tabs[st->active];
    st->status_msg[0] = '\0';

    if (key == 1) /* Ctrl+A: Tumunu Sec */
    {
        t->sel_start = 0;
        t->sel_end = t->len;
        t->cursor = t->len;
        t->has_sel = (t->len > 0);
        strncpy(st->status_msg, "Selected all", sizeof(st->status_msg) - 1);
    }
    else if (key == 3) /* Ctrl+C: Kopyala */
    {
        if (t->has_sel)
        {
            np_copy_sel(t);
            strncpy(st->status_msg, "Copied", sizeof(st->status_msg) - 1);
        }
    }
    else if (key == 24) /* Ctrl+X: Kes */
    {
        if (t->has_sel)
        {
            np_copy_sel(t);
            np_delete_sel(t);
            np_update_window_title(window, st);
            strncpy(st->status_msg, "Cut", sizeof(st->status_msg) - 1);
        }
    }
    else if (key == 22) /* Ctrl+V: Yapistir */
    {
        if (np_clipboard_len > 0)
        {
            if (t->has_sel) np_delete_sel(t);
            np_insert_str(t, np_clipboard);
            np_update_window_title(window, st);
            strncpy(st->status_msg, "Pasted", sizeof(st->status_msg) - 1);
        }
    }
    else if (key == 19) /* Ctrl+S: Kaydet */
    {
        np_save_active(window, st);
    }
    else if (key == 14) /* Ctrl+N: Yeni Sekme */
    {
        np_create_tab(st, "Adsiz", NULL, NULL);
        np_update_window_title(window, st);
    }
    else if (key == 27) /* ESC */
    {
        st->active_menu = -1;
        np_clear_sel(t);
    }
    else if (key == '\b' || key == 127)
    {
        if (t->has_sel) np_delete_sel(t);
        else np_backspace(t);
        np_update_window_title(window, st);
    }
    else if (key == '\n' || key == '\r')
    {
        if (t->has_sel) np_delete_sel(t);
        np_insert_char(t, '\n');
        np_update_window_title(window, st);
    }
    else if (key == '\t')
    {
        if (t->has_sel) np_delete_sel(t);
        np_insert_str(t, "    ");
        np_update_window_title(window, st);
    }
    else if (key >= 32 && key <= 126)
    {
        if (t->has_sel) np_delete_sel(t);
        np_insert_char(t, key);
        np_update_window_title(window, st);
    }

    uint32_t h = window->height - GUI_TITLEBAR_HEIGHT;
    uint32_t eh = (h > NP_HEADER_H + NP_STATUS_H) ? (h - NP_HEADER_H - NP_STATUS_H) : 60;
    np_ensure_cursor_visible(t, eh);
    compositor_invalidate();
}

static void np_close(gui_window_t* window)
{
    np_state_t* st = (np_state_t*)window->user_data;
    if (st != NULL)
    {
        for (int i = 0; i < NP_MAX_TABS; i++)
        {
            if (st->tabs[i].used && st->tabs[i].text != NULL)
                kfree(st->tabs[i].text);
        }
        kfree(st);
    }
    window->user_data = NULL;
}

static gui_window_t* notepad_create_internal(const char* title, const char* path, const char* content)
{
    np_state_t* st = (np_state_t*)kcalloc(1, sizeof(*st));
    if (st == NULL) return NULL;
    st->active_menu = -1;
    st->zoom = 100;

    if (np_create_tab(st, title ? title : "Adsiz", path, content) < 0)
    {
        kfree(st);
        return NULL;
    }

    gui_window_t* window = window_create("Untitled - Notepad", 130, 82, 740, 440, np_draw);
    if (window == NULL)
    {
        if (st->tabs[0].text) kfree(st->tabs[0].text);
        kfree(st);
        return NULL;
    }
    window->background = NP_COL_EDITOR;
    window->user_data = st;
    window->on_mouse = np_mouse;
    window->on_key = np_key;
    window->on_scroll = np_scroll;
    window->on_cursor = np_cursor;
    window->on_close = np_close;
    np_update_window_title(window, st);
    return window;
}

gui_window_t* notepad_open(void)
{
    return notepad_create_internal("Adsiz", NULL, NULL);
}

gui_window_t* notepad_open_file(const char* path)
{
    if (path == NULL || path[0] == '\0')
        return notepad_open();

    const char* name = strrchr(path, '/');
    name = (name != NULL) ? (name + 1) : path;

    char* content = (char*)kcalloc(1, NP_BUF_CAP);
    if (content == NULL) return notepad_create_internal(name, path, NULL);

    vfs_node_t* node = vfs_lookup(path);
    if (node != NULL && node->type == VFS_TYPE_FILE)
    {
        int n = vfs_read(node, content, NP_BUF_CAP - 1, 0);
        if (n > 0) content[n] = '\0';
    }

    gui_window_t* w = notepad_create_internal(name, path, content);
    kfree(content);
    return w;
}
