#include "kernel.h"

/* GOROS GUI Bileşenleri */

#define WIDGET_CHAR_WIDTH  6
#define WIDGET_CHAR_HEIGHT 8

int widgets_point_in_rect(int32_t px, int32_t py, int32_t x, int32_t y,
                          uint32_t width, uint32_t height)
{
    return px >= x && py >= y &&
           px < x + (int32_t)width && py < y + (int32_t)height;
}

void widgets_draw_panel(int32_t x, int32_t y, uint32_t width, uint32_t height,
                        uint32_t background, uint32_t border)
{
    if (width == 0 || height == 0)
        return;

    graphics_fill_rect(x, y, width, height, background);

    if (border != 0)
        graphics_draw_rect(x, y, width, height, border);
}

void widgets_draw_button(int32_t x, int32_t y, uint32_t width, uint32_t height,
                         const char* label, widget_state_t state)
{
    const goros_theme_t* theme = theme_get();
    uint32_t background = theme->button_background;
    uint32_t foreground = theme->text;

    if (state == WIDGET_STATE_HOVER)
        background = theme->button_hover;
    else if (state == WIDGET_STATE_PRESSED)
        background = theme->button_pressed;
    else if (state == WIDGET_STATE_DISABLED)
    {
        background = theme->window_background;
        foreground = theme->text_dim;
    }

    graphics_fill_rect(x, y, width, height, background);
    graphics_draw_rect(x, y, width, height, theme->border);

    if (label != NULL)
    {
        uint32_t scale = 1;
        size_t length = strlen(label);
        int32_t text_width = (int32_t)(length * WIDGET_CHAR_WIDTH * scale);
        int32_t text_height = (int32_t)(WIDGET_CHAR_HEIGHT * scale);

        int32_t text_x = x + ((int32_t)width - text_width) / 2;
        int32_t text_y = y + ((int32_t)height - text_height) / 2;

        if (text_x < x + 2)
            text_x = x + 2;

        graphics_draw_string(text_x, text_y, label, foreground, 0, scale);
    }
}

void widgets_draw_label(int32_t x, int32_t y, const char* text, uint32_t color,
                        uint32_t scale)
{
    if (text == NULL)
        return;

    graphics_draw_string(x, y, text, color, 0, (scale == 0) ? 1 : scale);
}

void widgets_draw_text_box(int32_t x, int32_t y, uint32_t width, uint32_t height,
                           const char* text, int focused)
{
    const goros_theme_t* theme = theme_get();

    graphics_fill_rect(x, y, width, height, theme->window_background);
    graphics_draw_rect(x, y, width, height, focused ? theme->accent : theme->border);

    if (text != NULL)
        graphics_draw_string(x + 6, y + ((int32_t)height - WIDGET_CHAR_HEIGHT) / 2,
                             text, theme->text, 0, 1);
}

void widgets_draw_checkbox(int32_t x, int32_t y, const char* label, int checked)
{
    const goros_theme_t* theme = theme_get();

    graphics_fill_rect(x, y, 16, 16, theme->window_background);
    graphics_draw_rect(x, y, 16, 16, theme->border);

    if (checked)
    {
        graphics_fill_rect(x + 3, y + 3, 10, 10, theme->accent);
        graphics_fill_rect(x + 3, y + 3, 10, 2, theme->success);
    }

    if (label != NULL)
        graphics_draw_string(x + 24, y + 4, label, theme->text, 0, 1);
}

void widgets_draw_progress(int32_t x, int32_t y, uint32_t width, uint32_t height,
                           uint32_t value, uint32_t maximum)
{
    const goros_theme_t* theme = theme_get();

    if (maximum == 0)
        maximum = 1;

    if (value > maximum)
        value = maximum;

    graphics_fill_rect(x, y, width, height, theme->button_background);
    graphics_draw_rect(x, y, width, height, theme->border);

    uint32_t filled = (uint32_t)(((uint64_t)(width - 4) * value) / maximum);

    if (filled > 0 && height > 4)
        graphics_fill_rect(x + 2, y + 2, filled, height - 4, theme->accent);
}

void widgets_draw_separator(int32_t x, int32_t y, uint32_t width)
{
    uint32_t color = theme_get()->border;

    graphics_fill_rect(x, y, width, 1, color);
}
