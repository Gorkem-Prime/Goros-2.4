#include "kernel.h"

/* GOROS Grafik Sürücüsü ve Metin Konsolu */

#define GRAPHICS_FONT_WIDTH   5
#define GRAPHICS_FONT_HEIGHT  7
#define GRAPHICS_FONT_SPACING 1
#define CONSOLE_SCALE         2

/* 5x7 bitmap yazı tipi (ASCII 32..126), her karakter 5 sütun */
static const uint8_t font5x7[95][GRAPHICS_FONT_WIDTH] =
{
    {0x00,0x00,0x00,0x00,0x00}, {0x00,0x00,0x5F,0x00,0x00}, {0x00,0x07,0x00,0x07,0x00},
    {0x14,0x7F,0x14,0x7F,0x14}, {0x24,0x2A,0x7F,0x2A,0x12}, {0x23,0x13,0x08,0x64,0x62},
    {0x36,0x49,0x55,0x22,0x50}, {0x00,0x05,0x03,0x00,0x00}, {0x00,0x1C,0x22,0x41,0x00},
    {0x00,0x41,0x22,0x1C,0x00}, {0x14,0x08,0x3E,0x08,0x14}, {0x08,0x08,0x3E,0x08,0x08},
    {0x00,0x50,0x30,0x00,0x00}, {0x08,0x08,0x08,0x08,0x08}, {0x00,0x60,0x60,0x00,0x00},
    {0x20,0x10,0x08,0x04,0x02}, {0x3E,0x51,0x49,0x45,0x3E}, {0x00,0x42,0x7F,0x40,0x00},
    {0x42,0x61,0x51,0x49,0x46}, {0x21,0x41,0x45,0x4B,0x31}, {0x18,0x14,0x12,0x7F,0x10},
    {0x27,0x45,0x45,0x45,0x39}, {0x3C,0x4A,0x49,0x49,0x30}, {0x01,0x71,0x09,0x05,0x03},
    {0x36,0x49,0x49,0x49,0x36}, {0x06,0x49,0x49,0x29,0x1E}, {0x00,0x36,0x36,0x00,0x00},
    {0x00,0x56,0x36,0x00,0x00}, {0x08,0x14,0x22,0x41,0x00}, {0x14,0x14,0x14,0x14,0x14},
    {0x00,0x41,0x22,0x14,0x08}, {0x02,0x01,0x51,0x09,0x06}, {0x32,0x49,0x79,0x41,0x3E},
    {0x7E,0x11,0x11,0x11,0x7E}, {0x7F,0x49,0x49,0x49,0x36}, {0x3E,0x41,0x41,0x41,0x22},
    {0x7F,0x41,0x41,0x22,0x1C}, {0x7F,0x49,0x49,0x49,0x41}, {0x7F,0x09,0x09,0x09,0x01},
    {0x3E,0x41,0x49,0x49,0x7A}, {0x7F,0x08,0x08,0x08,0x7F}, {0x00,0x41,0x7F,0x41,0x00},
    {0x20,0x40,0x41,0x3F,0x01}, {0x7F,0x08,0x14,0x22,0x41}, {0x7F,0x40,0x40,0x40,0x40},
    {0x7F,0x02,0x0C,0x02,0x7F}, {0x7F,0x04,0x08,0x10,0x7F}, {0x3E,0x41,0x41,0x41,0x3E},
    {0x7F,0x09,0x09,0x09,0x06}, {0x3E,0x41,0x51,0x21,0x5E}, {0x7F,0x09,0x19,0x29,0x46},
    {0x46,0x49,0x49,0x49,0x31}, {0x01,0x01,0x7F,0x01,0x01}, {0x3F,0x40,0x40,0x40,0x3F},
    {0x1F,0x20,0x40,0x20,0x1F}, {0x3F,0x40,0x38,0x40,0x3F}, {0x63,0x14,0x08,0x14,0x63},
    {0x07,0x08,0x70,0x08,0x07}, {0x61,0x51,0x49,0x45,0x43}, {0x00,0x7F,0x41,0x41,0x00},
    {0x02,0x04,0x08,0x10,0x20}, {0x00,0x41,0x41,0x7F,0x00}, {0x04,0x02,0x01,0x02,0x04},
    {0x40,0x40,0x40,0x40,0x40}, {0x00,0x01,0x02,0x04,0x00}, {0x20,0x54,0x54,0x54,0x78},
    {0x7F,0x48,0x44,0x44,0x38}, {0x38,0x44,0x44,0x44,0x20}, {0x38,0x44,0x44,0x48,0x7F},
    {0x38,0x54,0x54,0x54,0x18}, {0x08,0x7E,0x09,0x01,0x02}, {0x0C,0x52,0x52,0x52,0x3E},
    {0x7F,0x08,0x04,0x04,0x78}, {0x00,0x44,0x7D,0x40,0x00}, {0x20,0x40,0x44,0x3D,0x00},
    {0x7F,0x10,0x28,0x44,0x00}, {0x00,0x41,0x7F,0x40,0x00}, {0x7C,0x04,0x18,0x04,0x78},
    {0x7C,0x08,0x04,0x04,0x78}, {0x38,0x44,0x44,0x44,0x38}, {0x7C,0x14,0x14,0x14,0x08},
    {0x08,0x14,0x14,0x18,0x7C}, {0x7C,0x08,0x04,0x04,0x08}, {0x48,0x54,0x54,0x54,0x20},
    {0x04,0x3F,0x44,0x40,0x20}, {0x3C,0x40,0x40,0x20,0x7C}, {0x1C,0x20,0x40,0x20,0x1C},
    {0x3C,0x40,0x30,0x40,0x3C}, {0x44,0x28,0x10,0x28,0x44}, {0x0C,0x50,0x50,0x50,0x3C},
    {0x44,0x64,0x54,0x4C,0x44}, {0x00,0x08,0x36,0x41,0x00}, {0x00,0x00,0x7F,0x00,0x00},
    {0x00,0x41,0x36,0x08,0x00}, {0x08,0x04,0x08,0x10,0x08},
};

static uint32_t screen_width = 0;
static uint32_t screen_height = 0;
static uint32_t graphics_scale_percent = 100;

static uint32_t console_column = 0;
static uint32_t console_row = 0;
static uint32_t console_fg = 0xFFE6E6E6;
static uint32_t console_bg = 0xFF101014;
static int console_ready = 0;

int graphics_initialize(void)
{
    const framebuffer_info_t* info = framebuffer_get_info();

    screen_width = info->ready ? (uint32_t)((uint64_t)info->width * 100U / graphics_scale_percent) : 0;
    screen_height = info->ready ? (uint32_t)((uint64_t)info->height * 100U / graphics_scale_percent) : 0;
    console_ready = framebuffer_is_ready();
    graphics_console_clear();

    return framebuffer_is_ready() ? GOROS_OK : GOROS_ERR_IO;
}

uint32_t graphics_width(void)
{
    return screen_width;
}

uint32_t graphics_height(void)
{
    return screen_height;
}

int graphics_set_scale(uint32_t percent)
{
    if (percent != 100 && percent != 125 && percent != 150)
        return GOROS_ERR_UNSUPPORTED;
    graphics_scale_percent = percent;
    const framebuffer_info_t* info = framebuffer_get_info();
    screen_width = info->ready ? (uint32_t)((uint64_t)info->width * 100U / percent) : 0;
    screen_height = info->ready ? (uint32_t)((uint64_t)info->height * 100U / percent) : 0;
    return GOROS_OK;
}

uint32_t graphics_get_scale(void)
{
    return graphics_scale_percent;
}

int32_t graphics_to_logical_x(int32_t physical_x)
{
    if (physical_x <= 0) return 0;
    return (int32_t)((int64_t)physical_x * 100 / graphics_scale_percent);
}

int32_t graphics_to_logical_y(int32_t physical_y)
{
    if (physical_y <= 0) return 0;
    return (int32_t)((int64_t)physical_y * 100 / graphics_scale_percent);
}

static int32_t graphics_scale_edge(int32_t value)
{
    return (int32_t)((int64_t)value * graphics_scale_percent / 100);
}

void graphics_clear(uint32_t color)
{
    framebuffer_clear(color);
}

void graphics_draw_pixel(int32_t x, int32_t y, uint32_t color)
{
    if (x < 0 || y < 0)
        return;

    int32_t px0 = graphics_scale_edge(x);
    int32_t py0 = graphics_scale_edge(y);
    int32_t px1 = graphics_scale_edge(x + 1);
    int32_t py1 = graphics_scale_edge(y + 1);
    if (px1 <= px0) px1 = px0 + 1;
    if (py1 <= py0) py1 = py0 + 1;
    framebuffer_fill_rect((uint32_t)px0, (uint32_t)py0,
                          (uint32_t)(px1 - px0), (uint32_t)(py1 - py0), color);
}

void graphics_fill_rect(int32_t x, int32_t y, uint32_t width,
                        uint32_t height, uint32_t color)
{
    if (x < 0 || y < 0 || width == 0 || height == 0)
        return;

    int32_t px0 = graphics_scale_edge(x);
    int32_t py0 = graphics_scale_edge(y);
    int32_t px1 = graphics_scale_edge(x + (int32_t)width);
    int32_t py1 = graphics_scale_edge(y + (int32_t)height);
    if (px1 <= px0) px1 = px0 + 1;
    if (py1 <= py0) py1 = py0 + 1;
    framebuffer_fill_rect((uint32_t)px0, (uint32_t)py0,
                          (uint32_t)(px1 - px0), (uint32_t)(py1 - py0), color);
}

void graphics_blend_rect(int32_t x, int32_t y, uint32_t width,
                         uint32_t height, uint32_t color)
{
    if (x < 0 || y < 0 || width == 0 || height == 0)
        return;

    const framebuffer_info_t* info = framebuffer_get_info();
    if (!info->ready)
        return;

    uint32_t alpha = (color >> 24) & 0xFFU;
    if (alpha == 0)
        return;
    if (alpha == 255)
    {
        graphics_fill_rect(x, y, width, height, color);
        return;
    }

    int32_t px0 = graphics_scale_edge(x);
    int32_t py0 = graphics_scale_edge(y);
    int32_t px1 = graphics_scale_edge(x + (int32_t)width);
    int32_t py1 = graphics_scale_edge(y + (int32_t)height);
    if (px0 < 0) px0 = 0;
    if (py0 < 0) py0 = 0;
    if (px1 > (int32_t)info->width) px1 = (int32_t)info->width;
    if (py1 > (int32_t)info->height) py1 = (int32_t)info->height;
    if (px1 <= px0 || py1 <= py0)
        return;

    uint32_t sr = (color >> 16) & 0xFFU;
    uint32_t sg = (color >> 8) & 0xFFU;
    uint32_t sb = color & 0xFFU;
    uint32_t inverse = 255U - alpha;

    for (int32_t py = py0; py < py1; py++)
    {
        for (int32_t px = px0; px < px1; px++)
        {
            uint32_t dst = framebuffer_get_pixel((uint32_t)px, (uint32_t)py);
            uint32_t dr = (dst >> 16) & 0xFFU;
            uint32_t dg = (dst >> 8) & 0xFFU;
            uint32_t db = dst & 0xFFU;
            uint32_t r = (sr * alpha + dr * inverse + 127U) / 255U;
            uint32_t g = (sg * alpha + dg * inverse + 127U) / 255U;
            uint32_t b = (sb * alpha + db * inverse + 127U) / 255U;
            framebuffer_put_pixel((uint32_t)px, (uint32_t)py,
                                  0xFF000000U | (r << 16) | (g << 8) | b);
        }
    }
}

void graphics_draw_rect(int32_t x, int32_t y, uint32_t width,
                        uint32_t height, uint32_t color)
{
    if (width == 0 || height == 0)
        return;

    graphics_fill_rect(x, y, width, 1, color);
    graphics_fill_rect(x, y + (int32_t)height - 1, width, 1, color);
    graphics_fill_rect(x, y, 1, height, color);
    graphics_fill_rect(x + (int32_t)width - 1, y, 1, height, color);
}

void graphics_draw_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint32_t color)
{
    int32_t dx = (x1 > x0) ? (x1 - x0) : (x0 - x1);
    int32_t dy = (y1 > y0) ? (y1 - y0) : (y0 - y1);
    int32_t sx = (x0 < x1) ? 1 : -1;
    int32_t sy = (y0 < y1) ? 1 : -1;
    int32_t error = dx - dy;

    for (;;)
    {
        graphics_draw_pixel(x0, y0, color);

        if (x0 == x1 && y0 == y1)
            break;

        int32_t doubled = error * 2;

        if (doubled > -dy)
        {
            error -= dy;
            x0 += sx;
        }

        if (doubled < dx)
        {
            error += dx;
            y0 += sy;
        }
    }
}

void graphics_draw_char(int32_t x, int32_t y, char c, uint32_t fg, uint32_t bg,
                        uint32_t scale)
{
    if (scale == 0)
        scale = 1;

    if ((uint8_t)c < 32 || (uint8_t)c > 126)
        c = '?';

    const uint8_t* glyph = font5x7[(uint8_t)c - 32];

    for (uint32_t column = 0; column < GRAPHICS_FONT_WIDTH; column++)
    {
        for (uint32_t row = 0; row < GRAPHICS_FONT_HEIGHT; row++)
        {
            int set = (glyph[column] & (1U << row)) != 0;

            if (set)
                graphics_fill_rect(x + (int32_t)(column * scale), y + (int32_t)(row * scale),
                                   scale, scale, fg);
            else if (bg != 0)
                graphics_fill_rect(x + (int32_t)(column * scale), y + (int32_t)(row * scale),
                                   scale, scale, bg);
        }

        if (bg != 0)
            graphics_fill_rect(x + (int32_t)((column + GRAPHICS_FONT_WIDTH) * scale),
                               y, scale, GRAPHICS_FONT_HEIGHT * scale, bg);
    }
}

void graphics_draw_string(int32_t x, int32_t y, const char* text,
                          uint32_t fg, uint32_t bg, uint32_t scale)
{
    if (text == NULL)
        return;

    if (scale == 0)
        scale = 1;

    int32_t cursor_x = x;
    int32_t cursor_y = y;

    for (const char* p = text; *p != '\0'; p++)
    {
        if (*p == '\n')
        {
            cursor_x = x;
            cursor_y += (int32_t)((GRAPHICS_FONT_HEIGHT + 2) * scale);
            continue;
        }

        graphics_draw_char(cursor_x, cursor_y, *p, fg, bg, scale);
        cursor_x += (int32_t)((GRAPHICS_FONT_WIDTH + GRAPHICS_FONT_SPACING) * scale);
    }
}

/* Metin konsolu */

void graphics_console_set_color(uint32_t fg, uint32_t bg)
{
    console_fg = fg;
    console_bg = bg;
}

static void console_scroll(void)
{
    if (!framebuffer_is_ready())
        return;

    const framebuffer_info_t* info = framebuffer_get_info();
    uint32_t line_height = (GRAPHICS_FONT_HEIGHT + 2) * CONSOLE_SCALE;
    uint32_t copied_rows = info->height - line_height;

    /* Backbuffer etkin olsa da konsol kaydirmasi ayni cizim yuzeyinde kalir. */
    for (uint32_t y = 0; y < copied_rows; y++)
    {
        for (uint32_t x = 0; x < info->width; x++)
            framebuffer_put_pixel(x, y, framebuffer_get_pixel(x, y + line_height));
    }

    framebuffer_fill_rect(0, copied_rows, info->width, line_height, console_bg);
    framebuffer_flush();
}

void graphics_console_clear(void)
{
    console_column = 0;
    console_row = 0;

    if (!console_ready)
        return;

    framebuffer_clear(console_bg);
}

void graphics_console_putc(char c)
{
    if (!console_ready)
        return;

    uint32_t char_width = (GRAPHICS_FONT_WIDTH + GRAPHICS_FONT_SPACING) * CONSOLE_SCALE;
    uint32_t char_height = (GRAPHICS_FONT_HEIGHT + 2) * CONSOLE_SCALE;
    uint32_t columns = screen_width / char_width;
    uint32_t rows = screen_height / char_height;

    if (columns == 0 || rows == 0)
        return;

    if (c == '\n')
    {
        console_column = 0;
        console_row++;
    }
    else if (c == '\r')
    {
        console_column = 0;
    }
    else if (c == '\b')
    {
        if (console_column > 0)
            console_column--;
    }
    else if (c == '\t')
    {
        uint32_t spaces = 4 - (console_column % 4);

        for (uint32_t i = 0; i < spaces; i++)
            graphics_console_putc(' ');

        return;
    }
    else
    {
        graphics_draw_char((int32_t)(console_column * char_width),
                           (int32_t)(console_row * char_height),
                           c, console_fg, console_bg, CONSOLE_SCALE);
        console_column++;
    }

    if (console_column >= columns)
    {
        console_column = 0;
        console_row++;
    }

    while (console_row >= rows)
    {
        console_scroll();
        console_row--;
    }
}

void graphics_console_puts(const char* text)
{
    if (text == NULL)
        return;

    while (*text != '\0')
        graphics_console_putc(*text++);
}
