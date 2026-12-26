#include "kernel.h"

/* GOROS Bileşikleştirici (Compositor) */

static int compositor_dirty = 1;
static int compositor_cursor_dirty = 1;
static uint8_t previous_buttons = 0;
static uint64_t last_titlebar_click_tick = 0;
static uint32_t last_titlebar_window_id = 0;
static int32_t last_titlebar_click_x = 0;
static int32_t last_titlebar_click_y = 0;
static int32_t last_cursor_x = -1;
static int32_t last_cursor_y = -1;
static gui_cursor_shape_t current_cursor_shape = GUI_CURSOR_ARROW;

void compositor_initialize(void)
{
    compositor_dirty = 1;
    compositor_cursor_dirty = 1;
    previous_buttons = 0;
    last_titlebar_click_tick = 0;
    last_titlebar_window_id = 0;
    last_titlebar_click_x = 0;
    last_titlebar_click_y = 0;
    last_cursor_x = -1;
    last_cursor_y = -1;
    current_cursor_shape = GUI_CURSOR_ARROW;

    const framebuffer_info_t* info = framebuffer_get_info();
    if (info->ready)
        mouse_set_bounds(info->width, info->height);
}

void compositor_invalidate(void)
{
    compositor_dirty = 1;
    compositor_cursor_dirty = 1;
}

static void compositor_invalidate_cursor(void)
{
    compositor_cursor_dirty = 1;
}

static uint8_t compositor_hit_test_resize(const gui_window_t* window, int32_t x, int32_t y)
{
    if (window == NULL || window->id == 0 || !window->visible ||
        window->minimized || window->maximized || !window->resizable)
        return GUI_RESIZE_NONE;

    int32_t rx = x - window->x;
    int32_t ry = y - window->y;
    int32_t w = (int32_t)window->width;
    int32_t h = (int32_t)window->height;
    if (rx < -2 || rx > w + 2 || ry < -2 || ry > h + 2)
        return GUI_RESIZE_NONE;

    uint8_t edges = GUI_RESIZE_NONE;
    int32_t m = 6;
    if (rx <= m) edges |= GUI_RESIZE_LEFT;
    else if (rx >= w - m) edges |= GUI_RESIZE_RIGHT;
    if (ry <= m) edges |= GUI_RESIZE_TOP;
    else if (ry >= h - m) edges |= GUI_RESIZE_BOTTOM;

    /* Baslik dugmeleri (kapat/buyut/kucult) ust kenar boyutlandirmayi engellemesin */
    if ((edges & GUI_RESIZE_TOP) != 0 && rx >= w - 74 && ry < GUI_TITLEBAR_HEIGHT && rx < w - 5)
        edges &= (uint8_t)~GUI_RESIZE_TOP;

    return edges;
}

static gui_cursor_shape_t compositor_cursor_for_resize(uint8_t edges)
{
    int l = (edges & GUI_RESIZE_LEFT) != 0;
    int r = (edges & GUI_RESIZE_RIGHT) != 0;
    int t = (edges & GUI_RESIZE_TOP) != 0;
    int b = (edges & GUI_RESIZE_BOTTOM) != 0;

    if ((l && t) || (r && b)) return GUI_CURSOR_RESIZE_NWSE;
    if ((r && t) || (l && b)) return GUI_CURSOR_RESIZE_NESW;
    if (l || r) return GUI_CURSOR_RESIZE_WE;
    if (t || b) return GUI_CURSOR_RESIZE_NS;
    return GUI_CURSOR_ARROW;
}

static gui_cursor_shape_t compositor_compute_cursor_shape(int32_t lx, int32_t ly)
{
    for (uint32_t i = 0; i < GUI_MAX_WINDOWS; i++)
    {
        gui_window_t* w = window_get_by_index(i);
        if (w != NULL && w->resizing != GUI_RESIZE_NONE)
            return compositor_cursor_for_resize(w->resizing);
    }

    int32_t taskbar_top = (int32_t)graphics_height() - GUI_TASKBAR_HEIGHT;
    if (ly >= taskbar_top)
        return GUI_CURSOR_ARROW;

    gui_window_t* w = window_get_at(lx, ly);
    if (w != NULL)
    {
        uint8_t edges = compositor_hit_test_resize(w, lx, ly);
        if (edges != GUI_RESIZE_NONE)
            return compositor_cursor_for_resize(edges);

        int32_t rx = lx - w->x;
        int32_t ry = ly - w->y - GUI_TITLEBAR_HEIGHT;
        if (ry >= 0 && w->on_cursor != NULL)
            return w->on_cursor(w, rx, ry);
    }
    return GUI_CURSOR_ARROW;
}

static void compositor_draw_cursor(void)
{
    mouse_state_t state;
    mouse_get_state(&state);

    const goros_theme_t* theme = theme_get();
    int32_t x = graphics_to_logical_x(state.x);
    int32_t y = graphics_to_logical_y(state.y);
    uint32_t fg = 0xFFFFFFFFU;
    uint32_t bg = 0xFF000000U;

    switch (current_cursor_shape)
    {
        case GUI_CURSOR_IBEAM:
            /* Yazi imleci (I-beam) */
            graphics_fill_rect(x - 1, y - 8, 3, 17, bg);
            graphics_fill_rect(x - 4, y - 9, 9, 3, bg);
            graphics_fill_rect(x - 4, y + 7, 9, 3, bg);
            graphics_draw_line(x, y - 7, x, y + 7, fg);
            graphics_draw_line(x - 3, y - 8, x + 3, y - 8, fg);
            graphics_draw_line(x - 3, y + 8, x + 3, y + 8, fg);
            break;

        case GUI_CURSOR_RESIZE_WE:
            /* Yatay cift ok (<->) */
            graphics_fill_rect(x - 9, y - 1, 19, 3, bg);
            graphics_draw_line(x - 8, y, x + 8, y, fg);
            graphics_draw_line(x - 8, y, x - 4, y - 4, fg);
            graphics_draw_line(x - 8, y, x - 4, y + 4, fg);
            graphics_draw_line(x + 8, y, x + 4, y - 4, fg);
            graphics_draw_line(x + 8, y, x + 4, y + 4, fg);
            break;

        case GUI_CURSOR_RESIZE_NS:
            /* Dikey cift ok */
            graphics_fill_rect(x - 1, y - 9, 3, 19, bg);
            graphics_draw_line(x, y - 8, x, y + 8, fg);
            graphics_draw_line(x, y - 8, x - 4, y - 4, fg);
            graphics_draw_line(x, y - 8, x + 4, y - 4, fg);
            graphics_draw_line(x, y + 8, x - 4, y + 4, fg);
            graphics_draw_line(x, y + 8, x + 4, y + 4, fg);
            break;

        case GUI_CURSOR_RESIZE_NWSE:
            /* Capraz cift ok (\) */
            graphics_draw_line(x - 6, y - 5, x + 7, y + 8, bg);
            graphics_draw_line(x - 6, y - 6, x + 6, y + 6, fg);
            graphics_draw_line(x - 6, y - 6, x - 1, y - 6, fg);
            graphics_draw_line(x - 6, y - 6, x - 6, y - 1, fg);
            graphics_draw_line(x + 6, y + 6, x + 1, y + 6, fg);
            graphics_draw_line(x + 6, y + 6, x + 6, y + 1, fg);
            break;

        case GUI_CURSOR_RESIZE_NESW:
            /* Capraz cift ok (/) */
            graphics_draw_line(x - 6, y + 7, x + 7, y - 6, bg);
            graphics_draw_line(x - 6, y + 6, x + 6, y - 6, fg);
            graphics_draw_line(x - 6, y + 6, x - 1, y + 6, fg);
            graphics_draw_line(x - 6, y + 6, x - 6, y + 1, fg);
            graphics_draw_line(x + 6, y - 6, x + 1, y - 6, fg);
            graphics_draw_line(x + 6, y - 6, x + 6, y - 1, fg);
            break;

        default:
            /* Varsayilan ok */
            graphics_draw_line(x + 1, y + 1, x + 1, y + 13, 0xFF000000);
            graphics_draw_line(x + 1, y + 13, x + 5, y + 10, 0xFF000000);
            graphics_draw_line(x + 1, y + 1, x + 9, y + 9, 0xFF000000);
            graphics_draw_line(x, y, x, y + 12, theme->cursor);
            graphics_draw_line(x, y, x + 8, y + 8, theme->cursor);
            graphics_draw_line(x, y + 12, x + 4, y + 9, theme->cursor);
            graphics_draw_line(x + 4, y + 9, x + 7, y + 12, theme->cursor);
            graphics_fill_rect(x, y, 2, 2, theme->cursor);
            break;
    }
}

static uint32_t compositor_blend(uint32_t top, uint32_t bottom,
                                 uint32_t step, uint32_t total)
{
    if (total == 0)
        return bottom;

    uint32_t tr = (top >> 16) & 0xFF;
    uint32_t tg = (top >> 8) & 0xFF;
    uint32_t tb = top & 0xFF;
    uint32_t br = (bottom >> 16) & 0xFF;
    uint32_t bg = (bottom >> 8) & 0xFF;
    uint32_t bb = bottom & 0xFF;

    uint32_t r = (tr * (total - step) + br * step) / total;
    uint32_t g = (tg * (total - step) + bg * step) / total;
    uint32_t b = (tb * (total - step) + bb * step) / total;
    return 0xFF000000U | (r << 16) | (g << 8) | b;
}

static void compositor_draw_title_button(int32_t x, int32_t y, uint32_t width,
                                         uint32_t height, uint32_t background,
                                         int kind, uint32_t foreground)
{
    graphics_fill_rect(x, y, width, height, background);
    graphics_draw_rect(x, y, width, height, 0xFF6F91AA);

    if (kind == 0) /* minimize */
    {
        graphics_fill_rect(x + 6, y + 11, 8, 2, foreground);
    }
    else if (kind == 1) /* maximize / restore */
    {
        graphics_draw_rect(x + 5, y + 4, 10, 9, foreground);
        graphics_draw_line(x + 5, y + 6, x + 14, y + 6, foreground);
    }
    else /* close */
    {
        graphics_draw_line(x + 6, y + 5, x + 14, y + 13, foreground);
        graphics_draw_line(x + 14, y + 5, x + 6, y + 13, foreground);
    }
}

void compositor_draw_window(gui_window_t* window)
{
    if (window == NULL || window->id == 0 || !window->visible || window->minimized)
        return;

    const goros_theme_t* theme = theme_get();
    int32_t x = window->x;
    int32_t y = window->y;
    uint32_t width = window->width;
    uint32_t height = window->height;

    /* Aero golgesi ve pencere govdesi. */
    graphics_fill_rect(x + 5, y + 5, width, height, theme->shadow);
    graphics_fill_rect(x, y, width, height, theme->window_background);
    graphics_draw_rect(x, y, width, height,
                       window->focused ? theme->window_border_active : theme->window_border);

    /* Baslik cubugu: yukarida acik, alt kisimda daha doygun mavi. */
    uint32_t top = window->focused ? 0xFFE8F5FF : 0xFFF2F7FB;
    uint32_t bottom = window->focused ? theme->titlebar_active : theme->titlebar_background;
    for (uint32_t band = 0; band < GUI_TITLEBAR_HEIGHT - 2; band += 2)
    {
        uint32_t color = compositor_blend(top, bottom, band,
                                          GUI_TITLEBAR_HEIGHT - 3);
        graphics_fill_rect(x + 1, y + 1 + (int32_t)band,
                           width - 2, 2, color);
    }
    graphics_fill_rect(x + 1, y + GUI_TITLEBAR_HEIGHT - 3,
                       width - 2, 1, window->focused ? 0xFF4B84B5 : 0xFF98B1C5);

    /* Pencere simgesi. */
    graphics_fill_rect(x + 8, y + 8, 17, 16, 0xFF4387B8);
    graphics_draw_rect(x + 8, y + 8, 17, 16, 0xFFE5F5FF);
    graphics_draw_string(x + 13, y + 12, "G", 0xFFFFFFFF, 0, 1);

    char title[40];
    size_t max_title = (width > 112) ? (width - 112) / 6 : 4;
    if (max_title >= sizeof(title))
        max_title = sizeof(title) - 1;

    size_t i = 0;
    for (; i < max_title && window->title[i] != '\0'; i++)
        title[i] = window->title[i];
    title[i] = '\0';

    graphics_draw_string(x + 32, y + 12, title, theme->titlebar_text, 0, 1);

    /* Kucult, buyut/geri al ve kapat dugmeleri. */
    int32_t controls_y = y + 6;
    int32_t close_x = x + (int32_t)width - 27;
    int32_t max_x = x + (int32_t)width - 50;
    int32_t min_x = x + (int32_t)width - 73;
    compositor_draw_title_button(min_x, controls_y, 20, 19,
                                  window->focused ? 0xFFB7D8EC : 0xFFDCE8F1,
                                  0, 0xFF244967);
    compositor_draw_title_button(max_x, controls_y, 20, 19,
                                  window->focused ? 0xFF9CC8E6 : 0xFFDCE8F1,
                                  1, 0xFF244967);
    compositor_draw_title_button(close_x, controls_y, 22, 19,
                                  0xFFB94343, 2, 0xFFFFFFFF);

    /* Uygulama icerigi. */
    if (window->on_draw != NULL)
        window->on_draw(window);

    graphics_draw_rect(x + 1, y + 1, width - 2, height - 2,
                       window->focused ? theme->window_border_active : theme->window_border);
}

void compositor_render(void)
{
    uint32_t width = graphics_width();
    uint32_t height = graphics_height();

    if (width == 0 || height == 0)
        return;

    /* Fare hareketinde pencereleri tekrar boyama: yalnizca imlec katmanini guncelle. */
    if (!compositor_dirty)
    {
        if (!compositor_cursor_dirty)
            return;
        mouse_state_t state;
        mouse_get_state(&state);
        /* Imlec hareketinde tum kareyi RAMFB'ye kopyalamak yerine yalnizca
         * eski/yeni imlec alanlarini geri yukle ve ekrana aktar. */
        if (last_cursor_x >= 0 && last_cursor_y >= 0 &&
            framebuffer_restore_composed_rect(last_cursor_x - 16, last_cursor_y - 16, 64, 64) &&
            framebuffer_restore_composed_rect(state.x - 16, state.y - 16, 64, 64))
        {
            framebuffer_flush_rect(last_cursor_x - 16, last_cursor_y - 16, 64, 64);
            compositor_draw_cursor();
            framebuffer_flush_rect(state.x - 16, state.y - 16, 64, 64);
            last_cursor_x = state.x;
            last_cursor_y = state.y;
            compositor_cursor_dirty = 0;
            return;
        }
        compositor_dirty = 1;
    }

    compositor_dirty = 0;

    desktop_render();

    /* Önce odaklanmamış pencereler */
    for (uint32_t i = 0; i < GUI_MAX_WINDOWS; i++)
    {
        gui_window_t* window = window_get_by_index(i);

        if (window != NULL && !window->focused)
            compositor_draw_window(window);
    }

    /* Odaklanan pencere en üstte */
    gui_window_t* focused = window_get_focused();

    if (focused != NULL)
        compositor_draw_window(focused);

    taskbar_render();
    framebuffer_capture_composed();
    compositor_draw_cursor();
    framebuffer_flush();
    mouse_state_t cursor_state;
    mouse_get_state(&cursor_state);
    last_cursor_x = cursor_state.x;
    last_cursor_y = cursor_state.y;
    compositor_cursor_dirty = 0;
}

static int compositor_handle_mouse_wheel(int32_t x, int32_t y, int8_t wheel)
{
    if (wheel == 0) return 0;
    gui_window_t* window = window_get_at(x, y);
    if (window == NULL || window->on_scroll == NULL) return 0;
    if (x < window->x || x >= window->x + (int32_t)window->width ||
        y < window->y + GUI_TITLEBAR_HEIGHT || y >= window->y + (int32_t)window->height)
        return 0;

    window->on_scroll(window, x - window->x,
                      y - window->y - GUI_TITLEBAR_HEIGHT, wheel);
    return 1;
}

static void compositor_handle_mouse_right_press(int32_t x, int32_t y, uint8_t buttons)
{
    int32_t screen_height = (int32_t)graphics_height();
    int32_t taskbar_top = screen_height - GUI_TASKBAR_HEIGHT;

    if (taskbar_handle_right_click(x, y))
        return;
    if (y >= taskbar_top)
        return;

    gui_window_t* window = window_get_at(x, y);
    if (window != NULL)
    {
        window_focus(window);
        if (window->on_mouse != NULL)
            window->on_mouse(window, x - window->x,
                             y - window->y - GUI_TITLEBAR_HEIGHT, buttons);
    }
    else
    {
        desktop_handle_right_click(x, y);
    }
    compositor_invalidate();
}

static void compositor_handle_mouse_press(int32_t x, int32_t y, uint8_t buttons)
{
    int32_t screen_height = (int32_t)graphics_height();
    int32_t taskbar_top = screen_height - GUI_TASKBAR_HEIGHT;

    if (taskbar_handle_click(x, y))
        return;

    if (y >= taskbar_top)
        return;

    gui_window_t* window = window_get_at(x, y);

    if (window == NULL)
    {
        desktop_handle_click(x, y);
        return;
    }

    window_focus(window);

    int32_t relative_x = x - window->x;
    int32_t relative_y = y - window->y;

    /* Kenar/kose boyutlandirma baslatma */
    uint8_t resize_edges = compositor_hit_test_resize(window, x, y);
    if (resize_edges != GUI_RESIZE_NONE)
    {
        window->resizing = resize_edges;
        window->drag_start_cursor_x = x;
        window->drag_start_cursor_y = y;
        window->drag_origin_x = window->x;
        window->drag_origin_y = window->y;
        window->resize_origin_width = window->width;
        window->resize_origin_height = window->height;
        current_cursor_shape = compositor_cursor_for_resize(resize_edges);
        compositor_invalidate();
        return;
    }

    /* Pencere kontrol dugmeleri. */
    if (relative_y < GUI_TITLEBAR_HEIGHT)
    {
        if (relative_x >= (int32_t)window->width - 28)
        {
            window_destroy(window);
            return;
        }

        if (relative_x >= (int32_t)window->width - 51)
        {
            window_toggle_maximize(window);
            return;
        }

        if (relative_x >= (int32_t)window->width - 74)
        {
            window_minimize(window);
            return;
        }

        /* Baslik cubuguna hizli cift tikla: buyut / geri al. */
        uint64_t now = scheduler_get_ticks();
        int32_t dx = x - last_titlebar_click_x;
        int32_t dy = y - last_titlebar_click_y;
        if (last_titlebar_window_id == window->id &&
            now - last_titlebar_click_tick <= 500 &&
            dx >= -5 && dx <= 5 && dy >= -5 && dy <= 5)
        {
            last_titlebar_window_id = 0;
            window_toggle_maximize(window);
            return;
        }

        last_titlebar_click_tick = now;
        last_titlebar_window_id = window->id;
        last_titlebar_click_x = x;
        last_titlebar_click_y = y;

        /* Baslik cubugu surukleme. */
        window->dragging = 1;
        window->drag_offset_x = x - window->x;
        window->drag_offset_y = y - window->y;
        window->drag_start_cursor_x = x;
        window->drag_start_cursor_y = y;
        window->drag_origin_x = window->x;
        window->drag_origin_y = window->y;
        compositor_invalidate();
        return;
    }

    /* İçerik tıklaması */
    if (window->on_mouse != NULL)
    {
        window->on_mouse(window, relative_x, relative_y - GUI_TITLEBAR_HEIGHT, buttons);
        compositor_invalidate();
    }
}

void compositor_process_input(void)
{
    /* IRQ12'ye ek olarak AUX baytlarini polling ile de yakala. */
    mouse_poll();

    mouse_event_t mouse_event;
    while (mouse_get_event(&mouse_event))
    {
        uint8_t buttons = mouse_event.buttons;
        int32_t logical_x = graphics_to_logical_x(mouse_event.x);
        int32_t logical_y = graphics_to_logical_y(mouse_event.y);
        int cursor_moved = mouse_event.dx != 0 || mouse_event.dy != 0;
        int ui_changed = 0;
        int left_changed = (mouse_event.button_changed & MOUSE_BUTTON_LEFT) != 0;
        int right_changed = (mouse_event.button_changed & MOUSE_BUTTON_RIGHT) != 0;
        int pressed = (buttons & MOUSE_BUTTON_LEFT) != 0 &&
                      ((previous_buttons & MOUSE_BUTTON_LEFT) == 0 || left_changed);
        int released = (buttons & MOUSE_BUTTON_LEFT) == 0 &&
                       ((previous_buttons & MOUSE_BUTTON_LEFT) != 0 || left_changed);
        int right_pressed = (buttons & MOUSE_BUTTON_RIGHT) != 0 &&
                            ((previous_buttons & MOUSE_BUTTON_RIGHT) == 0 || right_changed);

        gui_window_t* resizing = NULL;
        gui_window_t* dragging = NULL;
        for (uint32_t i = 0; i < GUI_MAX_WINDOWS; i++)
        {
            gui_window_t* window = window_get_by_index(i);
            if (window == NULL) continue;
            if (window->resizing != GUI_RESIZE_NONE)
            {
                resizing = window;
                break;
            }
            if (window->dragging)
            {
                dragging = window;
                break;
            }
        }

        if (resizing != NULL)
        {
            if (buttons & MOUSE_BUTTON_LEFT)
            {
                int32_t dx = logical_x - resizing->drag_start_cursor_x;
                int32_t dy = logical_y - resizing->drag_start_cursor_y;
                int32_t new_x = resizing->drag_origin_x;
                int32_t new_y = resizing->drag_origin_y;
                int32_t new_w = (int32_t)resizing->resize_origin_width;
                int32_t new_h = (int32_t)resizing->resize_origin_height;
                int32_t min_w = 200;
                int32_t min_h = 130;
                int32_t max_screen_w = (int32_t)graphics_width();
                int32_t max_work_h = (int32_t)graphics_height() - GUI_TASKBAR_HEIGHT;
                if (max_work_h < min_h) max_work_h = (int32_t)graphics_height();

                if (resizing->resizing & GUI_RESIZE_RIGHT)
                {
                    new_w += dx;
                    if (new_w < min_w) new_w = min_w;
                    if (max_screen_w > 0 && new_x + new_w > max_screen_w)
                        new_w = max_screen_w - new_x;
                }
                if (resizing->resizing & GUI_RESIZE_BOTTOM)
                {
                    new_h += dy;
                    if (new_h < min_h) new_h = min_h;
                    if (max_work_h > 0 && new_y + new_h > max_work_h)
                        new_h = max_work_h - new_y;
                }
                if (resizing->resizing & GUI_RESIZE_LEFT)
                {
                    int32_t right_edge = resizing->drag_origin_x + (int32_t)resizing->resize_origin_width;
                    new_x += dx;
                    if (new_x < 0) new_x = 0;
                    new_w = right_edge - new_x;
                    if (new_w < min_w) { new_w = min_w; new_x = right_edge - min_w; }
                }
                if (resizing->resizing & GUI_RESIZE_TOP)
                {
                    int32_t bottom_edge = resizing->drag_origin_y + (int32_t)resizing->resize_origin_height;
                    new_y += dy;
                    if (new_y < 0) new_y = 0;
                    new_h = bottom_edge - new_y;
                    if (new_h < min_h) { new_h = min_h; new_y = bottom_edge - min_h; }
                }

                if (new_x != resizing->x || new_y != resizing->y ||
                    (uint32_t)new_w != resizing->width || (uint32_t)new_h != resizing->height)
                {
                    resizing->x = new_x;
                    resizing->y = new_y;
                    resizing->width = (uint32_t)new_w;
                    resizing->height = (uint32_t)new_h;
                    ui_changed = 1;
                }
                current_cursor_shape = compositor_cursor_for_resize(resizing->resizing);
            }
            else
            {
                resizing->resizing = GUI_RESIZE_NONE;
                current_cursor_shape = compositor_compute_cursor_shape(logical_x, logical_y);
                ui_changed = 1;
            }
        }
        else if (dragging != NULL)
        {
            if (buttons & MOUSE_BUTTON_LEFT)
            {
                /* Baslik cubugunu piksel hassasiyetinde, akici surukle. */
                int32_t delta_x = logical_x - dragging->drag_start_cursor_x;
                int32_t delta_y = logical_y - dragging->drag_start_cursor_y;
                int32_t new_x = dragging->drag_origin_x + delta_x;
                int32_t new_y = dragging->drag_origin_y + delta_y;
                if (new_y < 0) new_y = 0;
                if (new_x != dragging->x || new_y != dragging->y)
                {
                    int32_t old_x = dragging->x;
                    int32_t old_y = dragging->y;
                    window_move(dragging, new_x, new_y);
                    if (dragging->x != old_x || dragging->y != old_y)
                        ui_changed = 1;
                }
            }
            else
            {
                dragging->dragging = 0;
                ui_changed = 1;
            }
        }
        else if (right_pressed)
        {
            compositor_handle_mouse_right_press(logical_x, logical_y, buttons);
            ui_changed = 1;
        }
        else if (pressed)
        {
            compositor_handle_mouse_press(logical_x, logical_y, buttons);
            ui_changed = 1;
        }
        else if ((buttons & MOUSE_BUTTON_LEFT) != 0)
        {
            if (taskbar_handle_mouse_move(logical_x, logical_y, buttons))
                ui_changed = 1;
            desktop_handle_mouse_move(logical_x, logical_y, buttons);
            /* Secim dikdortgeni veya ikon surukleme yalnizca bu durumda tam kare ister. */
            if (cursor_moved)
                ui_changed = 1;
        }
        else if (buttons == 0 && cursor_moved)
        {
            gui_cursor_shape_t next_shape = compositor_compute_cursor_shape(logical_x, logical_y);
            if (next_shape != current_cursor_shape)
            {
                current_cursor_shape = next_shape;
                compositor_invalidate_cursor();
            }
        }

        if (released)
        {
            if (dragging == NULL)
                desktop_handle_mouse_up(logical_x, logical_y);
            ui_changed = 1;
        }

        /* Wheel events are independent of button/motion events. Route to the
         * topmost client window under the pointer, as desktop users expect. */
        if (mouse_event.wheel != 0 &&
            compositor_handle_mouse_wheel(logical_x, logical_y, mouse_event.wheel))
            ui_changed = 1;

        if (ui_changed)
            compositor_invalidate();
        else if (cursor_moved)
            compositor_invalidate_cursor();

        previous_buttons = buttons;
    }

    keyboard_event_t key_event;
    gui_window_t* focused = window_get_focused();
    while (keyboard_get_event(&key_event))
    {
        if (!key_event.pressed)
            continue;

        /* PS/2 Set-1 Windows keys: E0 5B (left) and E0 5C (right). */
        if (key_event.extended &&
            (key_event.scancode == 0x5B || key_event.scancode == 0x5C))
        {
            taskbar_toggle_start_menu();
            focused = window_get_focused();
            continue;
        }

        if (key_event.ascii != 0)
        {
            if (taskbar_handle_key(key_event.ascii))
                continue;
            if (focused != NULL && focused->on_key != NULL)
            {
                focused->on_key(focused, key_event.ascii);
                focused = window_get_focused();
                compositor_invalidate();
            }
            else if (focused == NULL)
            {
                if (desktop_handle_key(key_event.ascii))
                    compositor_invalidate();
            }
        }
    }
}
