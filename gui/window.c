#include "kernel.h"

/* GOROS pencere yoneticisi */

static gui_window_t windows[GUI_MAX_WINDOWS];
static uint32_t next_window_id = 1;
static gui_window_t* focused_window = NULL;
static uint8_t hidden_by_maximize[GUI_MAX_WINDOWS];

static int window_rect_overlaps(int32_t ax, int32_t ay, uint32_t aw, uint32_t ah,
                                int32_t bx, int32_t by, uint32_t bw, uint32_t bh)
{
    return ax < bx + (int32_t)bw && bx < ax + (int32_t)aw &&
           ay < by + (int32_t)bh && by < ay + (int32_t)ah;
}

static int window_position_free(const gui_window_t* moving, int32_t x, int32_t y,
                                uint32_t width, uint32_t height)
{
    for (uint32_t i = 0; i < GUI_MAX_WINDOWS; i++)
    {
        const gui_window_t* other = &windows[i];
        if (other == moving || other->id == 0 || !other->visible || other->minimized)
            continue;
        if (window_rect_overlaps(x, y, width, height,
                                 other->x, other->y, other->width, other->height))
            return 0;
    }
    return 1;
}

static int window_find_free_position(const gui_window_t* moving, int32_t preferred_x,
                                     int32_t preferred_y, uint32_t width, uint32_t height,
                                     int32_t* result_x, int32_t* result_y)
{
    uint32_t screen_width = graphics_width();
    uint32_t screen_height = graphics_height();
    uint32_t work_height = screen_height > GUI_TASKBAR_HEIGHT
                               ? screen_height - GUI_TASKBAR_HEIGHT : screen_height;
    if (width > screen_width || height > work_height)
        return 0;

    if (preferred_x < 0) preferred_x = 0;
    if (preferred_y < 0) preferred_y = 0;
    if ((uint32_t)preferred_x + width > screen_width)
        preferred_x = (int32_t)(screen_width - width);
    if ((uint32_t)preferred_y + height > work_height)
        preferred_y = (int32_t)(work_height - height);

    if (window_position_free(moving, preferred_x, preferred_y, width, height))
    {
        *result_x = preferred_x;
        *result_y = preferred_y;
        return 1;
    }

    /* Search from the upper-left in small placement increments; windows never cover each other. */
    for (int32_t y = 8; (uint64_t)y + height <= work_height; y += 16)
    {
        for (int32_t x = 8; (uint64_t)x + width <= screen_width; x += 16)
        {
            if (window_position_free(moving, x, y, width, height))
            {
                *result_x = x;
                *result_y = y;
                return 1;
            }
        }
    }
    return 0;
}

static void window_restore_maximize_siblings(void)
{
    for (uint32_t i = 0; i < GUI_MAX_WINDOWS; i++)
    {
        if (hidden_by_maximize[i] && windows[i].id != 0)
        {
            windows[i].visible = 1;
            windows[i].minimized = 0;
        }
        hidden_by_maximize[i] = 0;
    }
}

static void window_leave_maximized(gui_window_t* window)
{
    if (window == NULL || !window->maximized)
        return;
    window->x = window->restore_x;
    window->y = window->restore_y;
    window->width = window->restore_width;
    window->height = window->restore_height;
    window->maximized = 0;
    window_restore_maximize_siblings();
}

static void window_focus_fallback(gui_window_t* excluded)
{
    for (uint32_t i = GUI_MAX_WINDOWS; i > 0; i--)
    {
        gui_window_t* candidate = &windows[i - 1];
        if (candidate == excluded || candidate->id == 0 ||
            !candidate->visible || candidate->minimized)
            continue;

        window_focus(candidate);
        return;
    }
}

void window_initialize(void)
{
    memset(windows, 0, sizeof(windows));
    next_window_id = 1;
    focused_window = NULL;
    memset(hidden_by_maximize, 0, sizeof(hidden_by_maximize));
}

gui_window_t* window_create(const char* title, int32_t x, int32_t y,
                            uint32_t width, uint32_t height, window_draw_fn on_draw)
{
    uint32_t screen_width = graphics_width();
    uint32_t screen_height = graphics_height();
    uint32_t work_height = screen_height > GUI_TASKBAR_HEIGHT
                               ? screen_height - GUI_TASKBAR_HEIGHT : screen_height;

    /* Opening another app exits exclusive maximize first. */
    for (uint32_t i = 0; i < GUI_MAX_WINDOWS; i++)
        if (windows[i].id != 0 && windows[i].maximized)
            window_leave_maximized(&windows[i]);

    if (width < 180) width = 180;
    if (height < 110) height = 110;
    if (screen_width != 0 && width > screen_width) width = screen_width;
    if (work_height != 0 && height > work_height) height = work_height;

    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (screen_width != 0 && (uint32_t)x + width > screen_width)
        x = (int32_t)(screen_width - width) / 2;
    if (work_height != 0 && (uint32_t)y + height > work_height)
        y = (int32_t)(work_height - height) / 2;

    uint32_t slot = GUI_MAX_WINDOWS;
    for (uint32_t i = 0; i < GUI_MAX_WINDOWS; i++)
        if (windows[i].id == 0) { slot = i; break; }
    if (slot == GUI_MAX_WINDOWS)
        return NULL;

    int32_t placed_x = x, placed_y = y;
    int found_position = window_find_free_position(NULL, x, y, width, height,
                                                   &placed_x, &placed_y);
    if (!found_position)
    {
        /* Ekran doluysa diger uygulamalari kapatmak/kucultmek yerine kademeli ust uste yerlestir. */
        int32_t offset = (int32_t)((slot % 8U) * 24U);
        placed_x = x + offset;
        placed_y = y + offset;
        if (screen_width != 0 && (uint32_t)placed_x + width > screen_width)
            placed_x = (screen_width > width) ? (int32_t)(screen_width - width) : 0;
        if (work_height != 0 && (uint32_t)placed_y + height > work_height)
            placed_y = (work_height > height) ? (int32_t)(work_height - height) : 0;
        if (placed_x < 0) placed_x = 0;
        if (placed_y < 0) placed_y = 0;
    }

    gui_window_t* window = &windows[slot];
    memset(window, 0, sizeof(*window));
    window->id = next_window_id++;
    strncpy(window->title, title != NULL ? title : "Window", sizeof(window->title) - 1);
    window->x = placed_x;
    window->y = placed_y;
    window->width = width;
    window->height = height;
    window->restore_x = placed_x;
    window->restore_y = placed_y;
    window->restore_width = width;
    window->restore_height = height;
    window->visible = 1;
    window->resizable = 1;
    window->background = theme_get()->window_background;
    window->on_draw = on_draw;
    window_focus(window);
    compositor_invalidate();
    return window;
}

void window_destroy(gui_window_t* window)
{
    if (window == NULL || window->id == 0)
        return;

    if (window->maximized)
        window_leave_maximized(window);
    if (window->on_close != NULL)
        window->on_close(window);

    for (uint32_t i = 0; i < GUI_MAX_WINDOWS; i++)
        if (&windows[i] == window) hidden_by_maximize[i] = 0;
    int was_focused = focused_window == window;
    if (was_focused)
    {
        focused_window = NULL;
        window->focused = 0;
    }

    memset(window, 0, sizeof(*window));
    if (was_focused)
        window_focus_fallback(NULL);
    compositor_invalidate();
}

void window_focus(gui_window_t* window)
{
    if (window == NULL || window->id == 0)
        return;

    for (uint32_t i = 0; i < GUI_MAX_WINDOWS; i++)
        windows[i].focused = 0;

    window->focused = 1;
    window->minimized = 0;
    window->visible = 1;
    focused_window = window;
    compositor_invalidate();
}

gui_window_t* window_get_focused(void)
{
    return focused_window;
}

gui_window_t* window_get_by_id(uint32_t id)
{
    if (id == 0)
        return NULL;

    for (uint32_t i = 0; i < GUI_MAX_WINDOWS; i++)
        if (windows[i].id == id)
            return &windows[i];

    return NULL;
}

gui_window_t* window_get_by_index(uint32_t index)
{
    if (index >= GUI_MAX_WINDOWS || windows[index].id == 0)
        return NULL;

    return &windows[index];
}

gui_window_t* window_get_at(int32_t x, int32_t y)
{
    /* Odaktaki pencere compositor tarafindan en ustte cizilir. */
    if (focused_window != NULL && focused_window->id != 0 &&
        focused_window->visible && !focused_window->minimized &&
        widgets_point_in_rect(x, y, focused_window->x, focused_window->y,
                              focused_window->width, focused_window->height))
        return focused_window;

    /* Diger pencereler cizim sirasinin tersinden kontrol edilir. */
    for (uint32_t i = GUI_MAX_WINDOWS; i > 0; i--)
    {
        gui_window_t* window = &windows[i - 1];
        if (window == focused_window || window->id == 0 ||
            !window->visible || window->minimized)
            continue;

        if (widgets_point_in_rect(x, y, window->x, window->y,
                                  window->width, window->height))
            return window;
    }

    return NULL;
}

uint32_t window_get_count(void)
{
    uint32_t count = 0;
    for (uint32_t i = 0; i < GUI_MAX_WINDOWS; i++)
        if (windows[i].id != 0)
            count++;
    return count;
}

void window_move(gui_window_t* window, int32_t x, int32_t y)
{
    if (window == NULL || window->id == 0 || window->maximized)
        return;

    uint32_t screen_width = graphics_width();
    uint32_t screen_height = graphics_height();
    uint32_t work_height = screen_height > GUI_TASKBAR_HEIGHT
                               ? screen_height - GUI_TASKBAR_HEIGHT : screen_height;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (screen_width <= window->width) x = 0;
    else if ((uint32_t)x + window->width > screen_width)
        x = (int32_t)(screen_width - window->width);
    if (work_height <= window->height) y = 0;
    else if ((uint32_t)y + window->height > work_height)
        y = (int32_t)(work_height - window->height);

    /* Pencereler serbestce ust uste gelebilir; surukleme sirasinda cakisma engeli yok. */
    if (window->x == x && window->y == y)
        return;
    window->x = x;
    window->y = y;
    compositor_invalidate();
}

void window_resize(gui_window_t* window, uint32_t width, uint32_t height)
{
    if (window == NULL || window->id == 0 || window->maximized)
        return;

    if (width < 180)
        width = 180;
    if (height < 110)
        height = 110;

    uint32_t screen_width = graphics_width();
    uint32_t screen_height = graphics_height();
    uint32_t work_height = (screen_height > GUI_TASKBAR_HEIGHT)
                               ? screen_height - GUI_TASKBAR_HEIGHT : screen_height;

    if (screen_width != 0 && width > screen_width)
        width = screen_width;
    if (work_height != 0 && height > work_height)
        height = work_height;

    window->width = width;
    window->height = height;
    compositor_invalidate();
}

void window_toggle_maximize(gui_window_t* window)
{
    if (window == NULL || window->id == 0)
        return;

    if (!window->maximized)
    {
        window->restore_x = window->x;
        window->restore_y = window->y;
        window->restore_width = window->width;
        window->restore_height = window->height;

        for (uint32_t i = 0; i < GUI_MAX_WINDOWS; i++)
        {
            gui_window_t* other = &windows[i];
            hidden_by_maximize[i] = (other != window && other->id != 0 &&
                                     other->visible && !other->minimized);
            if (hidden_by_maximize[i])
                other->visible = 0;
        }

        window->x = 0;
        window->y = 0;
        window->width = graphics_width();
        window->height = graphics_height() > GUI_TASKBAR_HEIGHT
                             ? graphics_height() - GUI_TASKBAR_HEIGHT
                             : graphics_height();
        window->maximized = 1;
    }
    else
    {
        window_leave_maximized(window);
    }

    window_focus(window);
    compositor_invalidate();
}

void window_set_title(gui_window_t* window, const char* title)
{
    if (window == NULL || window->id == 0 || title == NULL)
        return;

    strncpy(window->title, title, sizeof(window->title) - 1);
    window->title[sizeof(window->title) - 1] = '\0';
    compositor_invalidate();
}

void window_show(gui_window_t* window)
{
    if (window == NULL || window->id == 0)
        return;

    window->visible = 1;
    window->minimized = 0;
    compositor_invalidate();
}

void window_hide(gui_window_t* window)
{
    if (window == NULL || window->id == 0)
        return;

    window->visible = 0;
    if (focused_window == window)
    {
        focused_window = NULL;
        window->focused = 0;
        window_focus_fallback(window);
    }
    compositor_invalidate();
}

void window_minimize(gui_window_t* window)
{
    if (window == NULL || window->id == 0)
        return;

    if (window->maximized)
        window_leave_maximized(window);
    window->minimized = 1;
    if (focused_window == window)
    {
        focused_window = NULL;
        window->focused = 0;
        window_focus_fallback(window);
    }
    compositor_invalidate();
}

void window_restore(gui_window_t* window)
{
    if (window == NULL || window->id == 0)
        return;

    window_show(window);
    if (window->visible && !window->minimized)
        window_focus(window);
}


void window_reflow_all(void)
{
    uint8_t was_visible[GUI_MAX_WINDOWS];
    uint8_t was_minimized[GUI_MAX_WINDOWS];

    for (uint32_t i = 0; i < GUI_MAX_WINDOWS; i++)
        if (windows[i].id != 0 && windows[i].maximized)
            window_leave_maximized(&windows[i]);

    for (uint32_t i = 0; i < GUI_MAX_WINDOWS; i++)
    {
        gui_window_t* window = &windows[i];
        was_visible[i] = (uint8_t)(window->id != 0 && window->visible);
        was_minimized[i] = (uint8_t)(window->id == 0 || window->minimized);
        if (window->id != 0)
            window->minimized = 1;
    }

    uint32_t screen_width = graphics_width();
    uint32_t screen_height = graphics_height();
    uint32_t work_height = screen_height > GUI_TASKBAR_HEIGHT
                               ? screen_height - GUI_TASKBAR_HEIGHT : screen_height;

    for (uint32_t i = 0; i < GUI_MAX_WINDOWS; i++)
    {
        gui_window_t* window = &windows[i];
        if (window->id == 0)
            continue;

        if (window->width > screen_width) window->width = screen_width;
        if (window->height > work_height) window->height = work_height;
        if (window->width < 180 && screen_width >= 180) window->width = 180;
        if (window->height < 110 && work_height >= 110) window->height = 110;
        if (!was_visible[i] || was_minimized[i])
            continue;

        int32_t px = window->x;
        int32_t py = window->y;
        if (px < 0) px = 0;
        if (py < 0) py = 0;
        if ((uint32_t)px + window->width > screen_width)
            px = (int32_t)(screen_width - window->width);
        if ((uint32_t)py + window->height > work_height)
            py = (int32_t)(work_height - window->height);

        window->visible = 1;
        window->minimized = 0;
        if (!window_find_free_position(window, px, py, window->width, window->height,
                                       &window->x, &window->y))
            window->minimized = 1;
    }

    compositor_invalidate();
}
