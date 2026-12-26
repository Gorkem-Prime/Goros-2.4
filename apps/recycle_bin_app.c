#include "kernel.h"
#include "recycle_bin.h"

/* GOROS 2.4 - Geri Donusum Kutusu Uygulamasi */

#define RB_ROW_HEIGHT 26

typedef struct
{
    int selected;
    int scroll;
    char status[96];
} rb_app_state_t;

static void rb_app_draw(gui_window_t* window)
{
    rb_app_state_t* st = (rb_app_state_t*)window->user_data;
    const goros_theme_t* theme = theme_get();
    int32_t ox = window->x;
    int32_t oy = window->y + GUI_TITLEBAR_HEIGHT;
    uint32_t h = window->height - GUI_TITLEBAR_HEIGHT;
    uint32_t w = window->width;

    graphics_fill_rect(ox, oy, w, h, theme->window_background);

    /* Ust arac cubugu */
    widgets_draw_button(ox + 10,  oy + 10, 108, 28, "Undo",      WIDGET_STATE_NORMAL);
    widgets_draw_button(ox + 126, oy + 10, 118, 28, "Delete Permanently",   WIDGET_STATE_NORMAL);
    widgets_draw_button(ox + 252, oy + 10, 146, 28, "Empty Bin", WIDGET_STATE_NORMAL);
    widgets_draw_button(ox + (int32_t)w - 92, oy + 10, 82, 28, "Refresh", WIDGET_STATE_NORMAL);

    /* Liste alani */
    int32_t ly = oy + 48;
    uint32_t lh = (h > 82) ? (h - 82) : 60;
    graphics_fill_rect(ox + 10, ly, w - 20, lh, theme->taskbar_background);
    graphics_draw_rect(ox + 10, ly, w - 20, lh, theme->border);

    uint32_t count = recycle_bin_get_count();
    if (st->selected >= (int)count)
        st->selected = (count > 0) ? (int)count - 1 : -1;

    uint32_t vis = (lh > 8) ? (lh - 8) / RB_ROW_HEIGHT : 0;
    for (uint32_t row = 0; row < vis; row++)
    {
        uint32_t idx = (uint32_t)st->scroll + row;
        if (idx >= count) break;

        const recycle_entry_t* e = recycle_bin_get_entry(idx);
        if (e == NULL) continue;

        int32_t ry = ly + 4 + (int32_t)row * RB_ROW_HEIGHT;
        if ((int)idx == st->selected)
            graphics_fill_rect(ox + 12, ry, w - 24, RB_ROW_HEIGHT, theme->selection);

        char line[140];
        snprintf(line, sizeof(line), "%s   (%llu B)   <- %s",
                 e->name, (unsigned long long)e->size, e->orig_path);
        graphics_draw_string(ox + 18, ry + 9, line, theme->text, 0, 1);
    }

    if (count == 0)
        graphics_draw_string(ox + 22, ly + 18, "Recycle Bin is empty.", theme->text_dim, 0, 1);

    char footer[128];
    snprintf(footer, sizeof(footer), "%u items  |  %s", count,
             st->status[0] ? st->status : "Restore the selected item or empty the bin.");
    graphics_draw_string(ox + 12, oy + (int32_t)h - 20, footer, theme->text_dim, 0, 1);
}

static void rb_app_mouse(gui_window_t* window, int32_t x, int32_t y, uint8_t buttons)
{
    if ((buttons & MOUSE_BUTTON_LEFT) == 0) return;
    rb_app_state_t* st = (rb_app_state_t*)window->user_data;
    uint32_t w = window->width;
    uint32_t h = window->height - GUI_TITLEBAR_HEIGHT;

    /* Geri Al */
    if (widgets_point_in_rect(x, y, 10, 10, 108, 28))
    {
        if (st->selected >= 0)
        {
            int rc = recycle_bin_restore((uint32_t)st->selected);
            snprintf(st->status, sizeof(st->status),
                     rc == GOROS_OK ? "Item restored to original location." : "Restore error (%d).", rc);
            if (rc == GOROS_OK) st->selected = -1;
        }
        else
            snprintf(st->status, sizeof(st->status), "Select an item first.");
        compositor_invalidate();
        return;
    }

    /* Kalici Sil */
    if (widgets_point_in_rect(x, y, 126, 10, 118, 28))
    {
        if (st->selected >= 0)
        {
            int rc = recycle_bin_delete_permanent((uint32_t)st->selected);
            snprintf(st->status, sizeof(st->status),
                     rc == GOROS_OK ? "Item permanently deleted." : "Delete error (%d).", rc);
            if (rc == GOROS_OK) st->selected = -1;
        }
        else
            snprintf(st->status, sizeof(st->status), "Select an item first.");
        compositor_invalidate();
        return;
    }

    /* Kutuyu Bosalt */
    if (widgets_point_in_rect(x, y, 252, 10, 146, 28))
    {
        recycle_bin_empty();
        st->selected = -1;
        st->scroll = 0;
        snprintf(st->status, sizeof(st->status), "Recycle Bin completely emptied.");
        compositor_invalidate();
        return;
    }

    /* Yenile */
    if (widgets_point_in_rect(x, y, (int32_t)w - 92, 10, 82, 28))
    {
        snprintf(st->status, sizeof(st->status), "Refreshed.");
        compositor_invalidate();
        return;
    }

    /* Liste secimi */
    int32_t ly = 48 + 4;
    if (y >= ly && y < (int32_t)h - 34 && x >= 10 && x < (int32_t)w - 10)
    {
        int row = (y - ly) / RB_ROW_HEIGHT;
        int idx = st->scroll + row;
        uint32_t count = recycle_bin_get_count();
        if (idx >= 0 && (uint32_t)idx < count)
        {
            st->selected = idx;
            compositor_invalidate();
        }
    }
}

static void rb_app_scroll(gui_window_t* window, int32_t x, int32_t y, int8_t wheel)
{
    rb_app_state_t* st = (rb_app_state_t*)window->user_data;
    if (st == NULL || wheel == 0) return;
    uint32_t h = window->height - GUI_TITLEBAR_HEIGHT;
    uint32_t list_h = (h > 82U) ? (h - 82U) : 60U;
    uint32_t visible = (list_h > 8U) ? (list_h - 8U) / RB_ROW_HEIGHT : 0U;
    if (x < 10 || x >= (int32_t)window->width - 10 || y < 48 ||
        y >= (int32_t)h - 34)
        return;
    uint32_t count = recycle_bin_get_count();
    int max_scroll = (int)count - (int)visible;
    if (max_scroll < 0) max_scroll = 0;
    int next = st->scroll - (int)wheel * 3;
    if (next < 0) next = 0;
    if (next > max_scroll) next = max_scroll;
    if (next != st->scroll)
    {
        st->scroll = next;
        compositor_invalidate();
    }
}

static void rb_app_close(gui_window_t* window)
{
    kfree(window->user_data);
    window->user_data = NULL;
}

gui_window_t* recycle_bin_open(void)
{
    recycle_bin_initialize();
    rb_app_state_t* st = (rb_app_state_t*)kcalloc(1, sizeof(*st));
    if (st == NULL) return NULL;
    st->selected = -1;

    gui_window_t* win = window_create("Recycle Bin", 180, 110, 620, 380, rb_app_draw);
    if (win == NULL)
    {
        kfree(st);
        return NULL;
    }
    win->user_data = st;
    win->on_mouse = rb_app_mouse;
    win->on_scroll = rb_app_scroll;
    win->on_close = rb_app_close;
    return win;
}
