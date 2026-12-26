#include "kernel.h"
#include "recycle_bin.h"
#include "pe64.h"

/* GOROS masaustu kabugu:
 *  - Windows tarzi sabit izgara (grid) hareketi: smooth degil, yalnizca hucrelerde durur
 *  - Hicbir simge/dosya ic ice giremez (otomatik en yakin bos hucre cozumu)
 *  - Marquee coklu secim, coklu surukleme ve konum hafizasi
 *  - Dosya/klasor sag tik menusu + kirmizi Sil simgesi ile Geri Donusum Kutusuna tasima
 *  - Delete tusu ile secili dosyalari Geri Donusum Kutusuna gonderme
 */

#define DESKTOP_ICON_WIDTH       68
#define DESKTOP_ICON_HEIGHT      58
#define DESKTOP_GRID_ORIGIN_X    20
#define DESKTOP_GRID_ORIGIN_Y    38
#define DESKTOP_GRID_CELL_W      96
#define DESKTOP_GRID_CELL_H      92
#define DESKTOP_DYNAMIC_MAX      32
#define DESKTOP_LAYOUT_NAME_MAX  VFS_NAME_MAX

typedef struct
{
    const char* label;
    char symbol;
    uint32_t color;
    gui_window_t* (*open)(void);
} desktop_icon_t;

typedef struct
{
    char name[DESKTOP_LAYOUT_NAME_MAX];
    int32_t x;
    int32_t y;
    int used;
} desktop_layout_entry_t;

#define DESKTOP_BUILTIN_MAX      16

typedef struct
{
    uint32_t magic;
    uint32_t version;
    int32_t builtin_x[DESKTOP_BUILTIN_MAX];
    int32_t builtin_y[DESKTOP_BUILTIN_MAX];
    desktop_layout_entry_t dynamic[DESKTOP_DYNAMIC_MAX];
} desktop_layout_file_t;

#define DESKTOP_LAYOUT_MAGIC   0x474F524CU
#define DESKTOP_LAYOUT_VERSION 3U

typedef enum
{
    DESKTOP_DRAG_NONE = 0,
    DESKTOP_DRAG_MARQUEE,
    DESKTOP_DRAG_ICONS
} desktop_drag_mode_t;

typedef enum
{
    CTX_MENU_DESKTOP = 0,
    CTX_MENU_BUILTIN = 1,
    CTX_MENU_DYNAMIC = 2
} desktop_ctx_mode_t;

static char desktop_path[VFS_PATH_MAX] = "/Home/Desktop";
static char desktop_layout_path[VFS_PATH_MAX] = "/Home/.goros_desktop.layout";

static int context_menu_open;
static int32_t context_menu_x;
static int32_t context_menu_y;
static desktop_ctx_mode_t context_menu_mode;
static int context_menu_target;

static desktop_layout_entry_t dynamic_layout[DESKTOP_DYNAMIC_MAX];
static int32_t builtin_x[DESKTOP_BUILTIN_MAX];
static int32_t builtin_y[DESKTOP_BUILTIN_MAX];
static uint8_t builtin_selected[DESKTOP_BUILTIN_MAX];
static uint8_t dynamic_selected[DESKTOP_DYNAMIC_MAX];
static int32_t builtin_snapshot_x[DESKTOP_BUILTIN_MAX];
static int32_t builtin_snapshot_y[DESKTOP_BUILTIN_MAX];
static int32_t dynamic_snapshot_x[DESKTOP_DYNAMIC_MAX];
static int32_t dynamic_snapshot_y[DESKTOP_DYNAMIC_MAX];

static desktop_drag_mode_t drag_mode;
static int32_t drag_start_x;
static int32_t drag_start_y;
static int32_t drag_end_x;
static int32_t drag_end_y;
static int drag_moved;
static int drag_target_type;
static int drag_target_index;
static int last_dcol;
static int last_drow;

static uint64_t last_click_tick;
static int last_click_type;
static int last_click_index;
static int last_sel_type;
static int last_sel_index;

static gui_window_t* desktop_open_computer(void) { return explorer_open_path("computer://"); }
static gui_window_t* desktop_open_documents(void)
{
    if (vfs_lookup("/C/Users/GOROS/Documents") != NULL)
        return explorer_open_path("/C/Users/GOROS/Documents");
    return explorer_open_path("/Home/Documents");
}
static gui_window_t* desktop_open_desktop_folder(void) { return explorer_open_path(desktop_path); }

static const desktop_icon_t desktop_icons[] =
{
    { "This PC",   'P', 0xFF55A9D8, desktop_open_computer },
    { "Documents",     'D', 0xFFE6B84C, desktop_open_documents },
    { "Desktop",     'M', 0xFF4F9D75, desktop_open_desktop_folder },
    { "Terminal",     'T', 0xFF293D55, terminal_open },
    { "Settings",      'A', 0xFF6C9FC4, settings_open },
    { "Tasks",     'G', 0xFF4F9D75, taskmanager_open },
    { "Calculator",        'H', 0xFF5D83C3, calculator_open },
    { "Recycle Bin", 'R', 0xFF7B8FA1, recycle_bin_open },
    { "Browser",     'W', 0xFF2B6CB0, browser_open },
    { "Control Panel", 'C', 0xFF3E6C90, controlpanel_open }
};
#define DESKTOP_ICON_COUNT GOROS_ARRAY_SIZE(desktop_icons)

/* ==================== Izgara (Grid) Yardimcilari ==================== */

static void desktop_grid_dims(int* out_cols, int* out_rows)
{
    uint32_t w = graphics_width();
    uint32_t h = graphics_height();
    uint32_t wh = (h > GUI_TASKBAR_HEIGHT) ? (h - GUI_TASKBAR_HEIGHT) : h;

    int cols = (w > (uint32_t)(DESKTOP_GRID_ORIGIN_X + 20))
                   ? (int)((w - DESKTOP_GRID_ORIGIN_X - 8) / DESKTOP_GRID_CELL_W) : 1;
    int rows = (wh > (uint32_t)(DESKTOP_GRID_ORIGIN_Y + 20))
                   ? (int)((wh - DESKTOP_GRID_ORIGIN_Y - 8) / DESKTOP_GRID_CELL_H) : 1;
    if (cols < 1) cols = 1;
    if (rows < 1) rows = 1;
    *out_cols = cols;
    *out_rows = rows;
}

static void desktop_cell_to_px(int col, int row, int32_t* x, int32_t* y)
{
    int cols, rows;
    desktop_grid_dims(&cols, &rows);
    if (col < 0) col = 0;
    if (row < 0) row = 0;
    if (col >= cols) col = cols - 1;
    if (row >= rows) row = rows - 1;
    *x = DESKTOP_GRID_ORIGIN_X + col * DESKTOP_GRID_CELL_W;
    *y = DESKTOP_GRID_ORIGIN_Y + row * DESKTOP_GRID_CELL_H;
}

static void desktop_px_to_cell(int32_t x, int32_t y, int* col, int* row)
{
    int cols, rows;
    desktop_grid_dims(&cols, &rows);
    int rx = x - DESKTOP_GRID_ORIGIN_X;
    int ry = y - DESKTOP_GRID_ORIGIN_Y;
    int c = (rx >= 0) ? ((rx + DESKTOP_GRID_CELL_W / 2) / DESKTOP_GRID_CELL_W) : 0;
    int r = (ry >= 0) ? ((ry + DESKTOP_GRID_CELL_H / 2) / DESKTOP_GRID_CELL_H) : 0;
    if (c < 0) c = 0;
    if (r < 0) r = 0;
    if (c >= cols) c = cols - 1;
    if (r >= rows) r = rows - 1;
    *col = c;
    *row = r;
}

static int desktop_round_div(int32_t num, int32_t den)
{
    if (num >= 0) return (num + den / 2) / den;
    return -((-num + den / 2) / den);
}

static int desktop_get_dynamic_items(vfs_node_t** items)
{
    int count = vfs_list(desktop_path, items, DESKTOP_DYNAMIC_MAX);
    return count < 0 ? 0 : count;
}

static desktop_layout_entry_t* desktop_layout_for(const char* name, int create, int index)
{
    if (name == NULL) return NULL;
    for (uint32_t i = 0; i < DESKTOP_DYNAMIC_MAX; i++)
        if (dynamic_layout[i].used && strcmp(dynamic_layout[i].name, name) == 0)
            return &dynamic_layout[i];
    if (!create) return NULL;
    for (uint32_t i = 0; i < DESKTOP_DYNAMIC_MAX; i++)
    {
        if (!dynamic_layout[i].used)
        {
            desktop_layout_entry_t* entry = &dynamic_layout[i];
            memset(entry, 0, sizeof(*entry));
            strncpy(entry->name, name, sizeof(entry->name) - 1);
            entry->used = 1;
            int cols, rows;
            desktop_grid_dims(&cols, &rows);
            int c = 1 + (index / rows);
            int r = index % rows;
            if (c >= cols) c = cols - 1;
            desktop_cell_to_px(c, r, &entry->x, &entry->y);
            return entry;
        }
    }
    return NULL;
}

static void desktop_dynamic_position(vfs_node_t* node, int index, int32_t* x, int32_t* y)
{
    desktop_layout_entry_t* entry = desktop_layout_for(node->name, 1, index);
    if (entry != NULL) { *x = entry->x; *y = entry->y; }
    else
    {
        int cols, rows;
        desktop_grid_dims(&cols, &rows);
        desktop_cell_to_px(1 + (index / rows), index % rows, x, y);
    }
}

/* Belirtilen (col, row) hucresi baska bir ikon tarafindan dolu mu? */
static int desktop_cell_occupied(int col, int row, int skip_builtin_idx, int skip_dynamic_idx,
                                 vfs_node_t** items, int dyn_count,
                                 const uint8_t* occ_grid, int cols)
{
    if (occ_grid != NULL && occ_grid[row * cols + col])
        return 1;

    for (uint32_t i = 0; i < DESKTOP_ICON_COUNT; i++)
    {
        if ((int)i == skip_builtin_idx) continue;
        int bc, br;
        desktop_px_to_cell(builtin_x[i], builtin_y[i], &bc, &br);
        if (bc == col && br == row) return 1;
    }
    for (int i = 0; i < dyn_count; i++)
    {
        if (i == skip_dynamic_idx) continue;
        int32_t dx, dy;
        desktop_dynamic_position(items[i], i, &dx, &dy);
        int dc, dr;
        desktop_px_to_cell(dx, dy, &dc, &dr);
        if (dc == col && dr == row) return 1;
    }
    return 0;
}

/* Hedef hucre doluysa en yakin bos izgara hucresini bul (Manhattan/kare mesafe). */
static void desktop_find_nearest_free(int target_c, int target_r,
                                      uint8_t* occ_grid, int cols, int rows,
                                      int* out_c, int* out_r)
{
    if (target_c < 0) target_c = 0;
    if (target_r < 0) target_r = 0;
    if (target_c >= cols) target_c = cols - 1;
    if (target_r >= rows) target_r = rows - 1;

    if (!occ_grid[target_r * cols + target_c])
    {
        *out_c = target_c;
        *out_r = target_r;
        return;
    }

    int max_dist = cols + rows;
    int best_c = target_c, best_r = target_r;
    int best_d2 = 0x7FFFFFFF;

    for (int d = 1; d <= max_dist; d++)
    {
        int found = 0;
        for (int r = 0; r < rows; r++)
        {
            for (int c = 0; c < cols; c++)
            {
                if (occ_grid[r * cols + c]) continue;
                int dc = c - target_c;
                int dr = r - target_r;
                int ad = (dc < 0 ? -dc : dc) + (dr < 0 ? -dr : dr);
                if (ad != d) continue;
                int d2 = dc * dc + dr * dr;
                if (d2 < best_d2)
                {
                    best_d2 = d2;
                    best_c = c;
                    best_r = r;
                    found = 1;
                }
            }
        }
        if (found)
        {
            *out_c = best_c;
            *out_r = best_r;
            return;
        }
    }

    /* Son care: ilk bos hucre */
    for (int c = 0; c < cols; c++)
        for (int r = 0; r < rows; r++)
        {
            int idx = r * cols + c;
            if (idx >= 0 && idx < 1024 && !occ_grid[idx]) { *out_c = c; *out_r = r; return; }
        }

    *out_c = target_c;
    *out_r = target_r;
}

/* Tum simgeleri izgaraya hizala ve cakismalari tamamen coz. */
static void desktop_resolve_overlaps(void)
{
    int cols, rows;
    desktop_grid_dims(&cols, &rows);
    int total = cols * rows;
    if (total <= 0) return;

    static uint8_t occ[1024];
    if (total > (int)sizeof(occ)) total = (int)sizeof(occ);
    memset(occ, 0, (size_t)total);

    for (uint32_t i = 0; i < DESKTOP_ICON_COUNT; i++)
    {
        int c, r, fc, fr;
        desktop_px_to_cell(builtin_x[i], builtin_y[i], &c, &r);
        desktop_find_nearest_free(c, r, occ, cols, rows, &fc, &fr);
        desktop_cell_to_px(fc, fr, &builtin_x[i], &builtin_y[i]);
        if (fr * cols + fc < total) occ[fr * cols + fc] = 1;
    }

    vfs_node_t* items[DESKTOP_DYNAMIC_MAX];
    int count = desktop_get_dynamic_items(items);
    for (int i = 0; i < count; i++)
    {
        desktop_layout_entry_t* e = desktop_layout_for(items[i]->name, 1, i);
        if (e == NULL) continue;
        int c, r, fc, fr;
        desktop_px_to_cell(e->x, e->y, &c, &r);
        desktop_find_nearest_free(c, r, occ, cols, rows, &fc, &fr);
        desktop_cell_to_px(fc, fr, &e->x, &e->y);
        if (fr * cols + fc < total) occ[fr * cols + fc] = 1;
    }
}

static void desktop_default_builtin_position(uint32_t index, int32_t* x, int32_t* y)
{
    int cols, rows;
    desktop_grid_dims(&cols, &rows);
    int c = (int)(index / (uint32_t)rows);
    int r = (int)(index % (uint32_t)rows);
    desktop_cell_to_px(c, r, x, y);
}

static void desktop_build_item_path(const char* name, char* output, size_t output_size)
{
    if (strcmp(desktop_path, "/") == 0)
        snprintf(output, output_size, "/%s", name);
    else
        snprintf(output, output_size, "%s/%s", desktop_path, name);
}

static void desktop_remove_layout_entry(const char* name)
{
    for (uint32_t i = 0; i < DESKTOP_DYNAMIC_MAX; i++)
    {
        if (dynamic_layout[i].used && strcmp(dynamic_layout[i].name, name) == 0)
        {
            memset(&dynamic_layout[i], 0, sizeof(dynamic_layout[i]));
            return;
        }
    }
}

/* ==================== Cizim ==================== */

static void desktop_draw_delete_icon(int32_t x, int32_t y)
{
    /* Kirmizi cop kutusu / sil simgesi */
    graphics_fill_rect(x + 2, y + 1, 8, 2, 0xFFDC2626U);   /* kapak */
    graphics_fill_rect(x + 4, y,     4, 1, 0xFFDC2626U);   /* tutacak */
    graphics_fill_rect(x + 2, y + 4, 8, 8, 0xFFEF4444U);   /* govde */
    graphics_draw_rect(x + 2, y + 4, 8, 8, 0xFF991B1BU);
    graphics_draw_line(x + 4, y + 6, x + 8, y + 10, 0xFFFFFFFFU); /* X */
    graphics_draw_line(x + 8, y + 6, x + 4, y + 10, 0xFFFFFFFFU);
}

static void desktop_draw_dynamic_icon(int32_t x, int32_t y, vfs_node_t* node, int selected)
{
    if (node == NULL) return;
    if (selected)
    {
        graphics_fill_rect(x - 5, y - 5, 84, 82, 0x553B9BD2);
        graphics_draw_rect(x - 5, y - 5, 84, 82, 0xFF9BDFFF);
    }
    if (node->type == VFS_TYPE_DIRECTORY)
    {
        graphics_fill_rect(x + 10, y + 20, 54, 34, 0xFFB77A24);
        graphics_fill_rect(x + 12, y + 15, 24, 10, 0xFFFFD36A);
        graphics_fill_rect(x + 12, y + 23, 50, 27, 0xFFFFC451);
        graphics_draw_rect(x + 12, y + 23, 50, 27, 0xFFFFE6A6);
        graphics_draw_line(x + 15, y + 27, x + 58, y + 27, 0xFFFFEAB6);
    }
    else
    {
        graphics_fill_rect(x + 19, y + 10, 39, 48, 0xFFF5F8FC);
        graphics_draw_rect(x + 19, y + 10, 39, 48, 0xFFD6E6F2);
        graphics_fill_rect(x + 25, y + 22, 26, 2, 0xFF77A2C2);
        graphics_fill_rect(x + 25, y + 29, 26, 2, 0xFF77A2C2);
        graphics_fill_rect(x + 25, y + 36, 20, 2, 0xFF77A2C2);
        graphics_fill_rect(x + 25, y + 43, 23, 2, 0xFF77A2C2);
    }
    char label[18];
    size_t length = strlen(node->name);
    if (length > 13)
    {
        memcpy(label, node->name, 12); label[12] = '~'; label[13] = '\0';
    }
    else
    {
        strncpy(label, node->name, sizeof(label) - 1); label[sizeof(label) - 1] = '\0';
    }
    graphics_draw_string(x + 2, y + 63, label, 0xFFFFFFFF, 0, 1);
}

static uint32_t color_lerp(uint32_t a, uint32_t b, uint32_t step, uint32_t total)
{
    if (total == 0) return b;
    uint32_t ar=(a>>16)&255, ag=(a>>8)&255, ab=a&255;
    uint32_t br=(b>>16)&255, bg=(b>>8)&255, bb=b&255;
    return 0xFF000000U | (((ar*(total-step)+br*step)/total)<<16) |
           (((ag*(total-step)+bg*step)/total)<<8) | ((ab*(total-step)+bb*step)/total);
}

static void desktop_draw_g_mark(int32_t cx, int32_t cy, int32_t radius,
                                uint32_t ring_color, uint32_t core_color)
{
    int32_t outer = radius * radius;
    int32_t inner = (radius - 13) * (radius - 13);
    for (int32_t y = -radius; y <= radius; y++)
        for (int32_t x = -radius; x <= radius; x++)
        {
            int32_t d = x*x + y*y;
            if (d <= outer && d >= inner)
                graphics_draw_pixel(cx+x, cy+y, y < -radius/3 ? 0xFFBCEBFF : ring_color);
            else if (d < inner)
                graphics_draw_pixel(cx+x, cy+y, core_color);
        }
    int32_t t = radius / 5; if (t < 4) t = 4;
    graphics_fill_rect(cx-radius/2, cy-radius/2, radius, t, 0xFFFFFFFF);
    graphics_fill_rect(cx-radius/2, cy-radius/2, t, radius, 0xFFFFFFFF);
    graphics_fill_rect(cx-radius/2, cy+radius/2-t, radius, t, 0xFFFFFFFF);
    graphics_fill_rect(cx+radius/2-t, cy, t, radius/2, 0xFFFFFFFF);
    graphics_fill_rect(cx+radius/8, cy-t/2, radius*3/8, t, 0xFFFFFFFF);
}

static int wp_preset = 0;       /* 0..4 */
static int wp_fit_mode = 0;     /* 0=Doldur, 1=Sigdir, 2=Esnet, 3=Dose, 4=Ortala */
static int wp_solid = 0;        /* 0=Resim, 1=Duz Renk */
static uint32_t wp_solid_color = 0xFF1A1816U;
static uint32_t* wp_custom_px = NULL;
static uint32_t wp_custom_w = 0;
static uint32_t wp_custom_h = 0;

void desktop_set_wallpaper_preset(int preset_index)
{
    if (preset_index < 0) preset_index = 0;
    if (preset_index > 4) preset_index = 4;
    wp_preset = preset_index;
    wp_solid = 0;
    if (wp_custom_px != NULL) { kfree(wp_custom_px); wp_custom_px = NULL; wp_custom_w = wp_custom_h = 0; }
    desktop_invalidate_background();
    compositor_invalidate();
}

int desktop_get_wallpaper_preset(void) { return wp_preset; }

void desktop_set_wallpaper_fit(int fit_mode)
{
    if (fit_mode < 0) fit_mode = 0;
    if (fit_mode > 4) fit_mode = 4;
    wp_fit_mode = fit_mode;
    desktop_invalidate_background();
    compositor_invalidate();
}

int desktop_get_wallpaper_fit(void) { return wp_fit_mode; }

void desktop_set_wallpaper_solid(int solid)
{
    wp_solid = solid ? 1 : 0;
    desktop_invalidate_background();
    compositor_invalidate();
}

int desktop_get_wallpaper_solid(void) { return wp_solid; }

void desktop_set_wallpaper_color(uint32_t color)
{
    wp_solid_color = color;
    wp_solid = 1;
    desktop_invalidate_background();
    compositor_invalidate();
}

uint32_t desktop_get_wallpaper_color(void) { return wp_solid_color; }

int desktop_set_wallpaper_pixels(const uint32_t* pixels, uint32_t width, uint32_t height)
{
    if (pixels == NULL || width == 0 || height == 0) return 0;
    uint64_t count = (uint64_t)width * (uint64_t)height;
    if (count > 2048ULL * 2048ULL) return 0;
    uint32_t* copy = (uint32_t*)kcalloc((size_t)count, sizeof(uint32_t));
    if (copy == NULL) return 0;
    memcpy(copy, pixels, (size_t)count * sizeof(uint32_t));
    if (wp_custom_px != NULL) kfree(wp_custom_px);
    wp_custom_px = copy;
    wp_custom_w = width;
    wp_custom_h = height;
    wp_solid = 0;
    desktop_invalidate_background();
    compositor_invalidate();
    return 1;
}

const uint32_t* desktop_get_wallpaper_pixels(uint32_t* out_w, uint32_t* out_h)
{
    if (out_w) *out_w = wp_custom_w;
    if (out_h) *out_h = wp_custom_h;
    return wp_custom_px;
}

static void desktop_draw_custom_wallpaper(uint32_t width, uint32_t height)
{
    if (wp_custom_px == NULL || wp_custom_w == 0 || wp_custom_h == 0) return;

    if (wp_fit_mode == 3) /* Dose (Tile) */
    {
        for (uint32_t y = 0; y < height; y++)
        {
            uint32_t sy = y % wp_custom_h;
            for (uint32_t x = 0; x < width; x++)
                graphics_draw_pixel((int32_t)x, (int32_t)y, wp_custom_px[(size_t)sy * wp_custom_w + (x % wp_custom_w)]);
        }
        return;
    }
    if (wp_fit_mode == 4) /* Ortala (Center 1:1) */
    {
        graphics_fill_rect(0, 0, width, height, wp_solid_color);
        int32_t ox = ((int32_t)width - (int32_t)wp_custom_w) / 2;
        int32_t oy = ((int32_t)height - (int32_t)wp_custom_h) / 2;
        for (uint32_t y = 0; y < wp_custom_h; y++)
        {
            int32_t py = oy + (int32_t)y;
            if (py < 0 || py >= (int32_t)height) continue;
            for (uint32_t x = 0; x < wp_custom_w; x++)
            {
                int32_t px = ox + (int32_t)x;
                if (px < 0 || px >= (int32_t)width) continue;
                graphics_draw_pixel(px, py, wp_custom_px[(size_t)y * wp_custom_w + x]);
            }
        }
        return;
    }
    if (wp_fit_mode == 0) /* Doldur (Cover / Crop preserving aspect ratio) */
    {
        uint64_t lhs = (uint64_t)wp_custom_w * height;
        uint64_t rhs = (uint64_t)wp_custom_h * width;
        uint32_t crop_x = 0, crop_y = 0, crop_w = wp_custom_w, crop_h = wp_custom_h;
        if (lhs > rhs)
        {
            /* Goruntu ekrana gore daha genis: yanlardan kirp */
            crop_w = (uint32_t)(((uint64_t)wp_custom_h * width) / height);
            if (crop_w < 1) crop_w = 1;
            crop_x = (wp_custom_w - crop_w) / 2;
        }
        else if (lhs < rhs)
        {
            /* Goruntu ekrana gore daha uzun: ust/alttan kirp */
            crop_h = (uint32_t)(((uint64_t)wp_custom_w * height) / width);
            if (crop_h < 1) crop_h = 1;
            crop_y = (wp_custom_h - crop_h) / 2;
        }
        for (uint32_t y = 0; y < height; y++)
        {
            uint32_t sy = crop_y + (uint32_t)(((uint64_t)y * crop_h) / height);
            if (sy >= wp_custom_h) sy = wp_custom_h - 1;
            for (uint32_t x = 0; x < width; x++)
            {
                uint32_t sx = crop_x + (uint32_t)(((uint64_t)x * crop_w) / width);
                if (sx >= wp_custom_w) sx = wp_custom_w - 1;
                graphics_draw_pixel((int32_t)x, (int32_t)y, wp_custom_px[(size_t)sy * wp_custom_w + sx]);
            }
        }
        return;
    }
    if (wp_fit_mode == 1) /* Sigdir (Contain / Letterbox preserving aspect ratio) */
    {
        graphics_fill_rect(0, 0, width, height, 0xFF0A0A0CU);
        uint32_t dw = width;
        uint32_t dh = (uint32_t)(((uint64_t)wp_custom_h * width) / wp_custom_w);
        if (dh > height)
        {
            dh = height;
            dw = (uint32_t)(((uint64_t)wp_custom_w * height) / wp_custom_h);
        }
        if (dw < 1) dw = 1;
        if (dh < 1) dh = 1;
        int32_t ox = ((int32_t)width - (int32_t)dw) / 2;
        int32_t oy = ((int32_t)height - (int32_t)dh) / 2;
        for (uint32_t y = 0; y < dh; y++)
        {
            uint32_t sy = (uint32_t)(((uint64_t)y * wp_custom_h) / dh);
            if (sy >= wp_custom_h) sy = wp_custom_h - 1;
            for (uint32_t x = 0; x < dw; x++)
            {
                uint32_t sx = (uint32_t)(((uint64_t)x * wp_custom_w) / dw);
                if (sx >= wp_custom_w) sx = wp_custom_w - 1;
                graphics_draw_pixel(ox + (int32_t)x, oy + (int32_t)y, wp_custom_px[(size_t)sy * wp_custom_w + sx]);
            }
        }
        return;
    }
    /* 2: Esnet (Stretch) */
    for (uint32_t y = 0; y < height; y++)
    {
        uint32_t sy = (uint32_t)(((uint64_t)y * wp_custom_h) / height);
        if (sy >= wp_custom_h) sy = wp_custom_h - 1;
        for (uint32_t x = 0; x < width; x++)
        {
            uint32_t sx = (uint32_t)(((uint64_t)x * wp_custom_w) / width);
            if (sx >= wp_custom_w) sx = wp_custom_w - 1;
            graphics_draw_pixel((int32_t)x, (int32_t)y, wp_custom_px[(size_t)sy * wp_custom_w + sx]);
        }
    }
}

static void desktop_draw_wallpaper(uint32_t width, uint32_t height)
{
    const goros_theme_t* theme = theme_get();

    if (wp_solid)
    {
        graphics_fill_rect(0, 0, width, height, wp_solid_color);
        graphics_fill_rect(0, (int32_t)height - 3, width, 3, theme->accent);
        return;
    }

    if (wp_custom_px != NULL && wp_custom_w > 0 && wp_custom_h > 0)
    {
        desktop_draw_custom_wallpaper(width, height);
        graphics_fill_rect(0, (int32_t)height - 3, width, 3, theme->accent);
        return;
    }

    uint32_t top = 0xFF07101F, bottom = 0xFF183A5A, accent_line = 0xFF2C82B6;
    if (wp_preset == 0)
    {
        top = theme_get_mode() == THEME_MODE_DARK ? 0xFF07101F : 0xFF061A3D;
        bottom = theme_get_mode() == THEME_MODE_DARK ? 0xFF183A5A : 0xFF178AC0;
        accent_line = 0xFF2C82B6;
    }
    else if (wp_preset == 1) /* Koyu Mavi Bloom */
    {
        top = 0xFF02081CU; bottom = 0xFF0B3B96U; accent_line = 0xFF2C7EF8U;
    }
    else if (wp_preset == 2) /* Acik Mavi Bloom */
    {
        top = 0xFF0A4DA2U; bottom = 0xFF4CA8F0U; accent_line = 0xFF8CD5FFU;
    }
    else if (wp_preset == 3) /* Mor Gunbatimi */
    {
        top = 0xFF160B36U; bottom = 0xFF8E246CU; accent_line = 0xFFFF8F52U;
    }
    else /* Sicak Abstract */
    {
        top = 0xFF1C1026U; bottom = 0xFFB8432EU; accent_line = 0xFFFFB74DU;
    }

    uint32_t bands = 48;
    for (uint32_t i = 0; i < bands; i++)
    {
        int32_t y = (int32_t)((uint64_t)height * i / bands);
        graphics_fill_rect(0, y, width, height / bands + 2,
                           color_lerp(top, bottom, i, bands - 1));
    }
    int32_t cx=(int32_t)(width*3/4), cy=(int32_t)(height*9/20);
    for (int32_t i=-13;i<=13;i++)
    {
        int32_t spread=i*(int32_t)(width/36);
        graphics_draw_line(cx+spread,cy+(int32_t)(height/3),cx+spread/4,cy-(int32_t)(height/3),
                           (i%3==0)?accent_line:color_lerp(top, accent_line, 1, 2));
    }
    if (wp_preset == 0)
    {
        for (int32_t i=0;i<9;i++)
        {
            int32_t sx=(int32_t)(width/2)+i*22;
            int32_t sy=(int32_t)(height*4/5)+i*5;
            graphics_draw_line(sx,sy,(int32_t)width-1,sy-(int32_t)(height/3),
                               (i&1)?0xFF2B7EAE:0xFF328FC0);
        }
        int32_t mark_cx=(int32_t)(width*3/4), mark_cy=(int32_t)(height*2/5);
        int32_t radius=(int32_t)(height/5); if(radius>112)radius=112; if(radius<56)radius=56;
        desktop_draw_g_mark(mark_cx,mark_cy,radius,0xFF58B5E8,0xFF0D4776);
        graphics_draw_string(mark_cx-55,mark_cy+radius+18,"GOROS",0xFFEAF7FF,0,3);
        graphics_draw_string(mark_cx-62,mark_cy+radius+48,"64-BIT OPERATING SYSTEM",0xFFBBDDF2,0,1);
        graphics_draw_string(24,16,"GOROS 2.4  /  DESKTOP",0xFFE4F3FF,0,1);
        graphics_draw_string(24,28,"Your workspace",0xFFB9D7EC,0,1);
    }
    graphics_fill_rect(0,(int32_t)height-3,width,3,theme->accent);
}

static void desktop_draw_builtin_logo(int32_t x, int32_t y, char symbol)
{
    switch (symbol)
    {
        case 'P': /* Bilgisayar */
            graphics_fill_rect(x + 13, y + 10, 42, 26, 0xFF1E2D3D);
            graphics_draw_rect(x + 13, y + 10, 42, 26, 0xFFEAF7FF);
            graphics_fill_rect(x + 16, y + 13, 36, 19, 0xFF3DA5D9);
            graphics_fill_rect(x + 18, y + 15, 16, 5,  0xFF9BE1FB);
            graphics_fill_rect(x + 30, y + 36, 8,  6,  0xFFDDEAF4);
            graphics_fill_rect(x + 22, y + 42, 24, 4,  0xFFFFFFFF);
            break;

        case 'D': /* Belgeler */
            graphics_fill_rect(x + 12, y + 18, 44, 28, 0xFFD99B26);
            graphics_fill_rect(x + 12, y + 13, 18, 7,  0xFFFFD36A);
            graphics_fill_rect(x + 20, y + 14, 26, 20, 0xFFFFFFFF);
            graphics_draw_rect(x + 20, y + 14, 26, 20, 0xFF9E7B42);
            graphics_fill_rect(x + 24, y + 18, 16, 2,  0xFF6E92B0);
            graphics_fill_rect(x + 24, y + 23, 14, 2,  0xFF6E92B0);
            graphics_fill_rect(x + 12, y + 26, 44, 20, 0xFFFFC95E);
            graphics_draw_rect(x + 12, y + 26, 44, 20, 0xFFFFEAB6);
            break;

        case 'M': /* Masaustu */
            graphics_fill_rect(x + 12, y + 11, 44, 30, 0xFF1A3147);
            graphics_draw_rect(x + 12, y + 11, 44, 30, 0xFFEAF7FF);
            graphics_fill_rect(x + 14, y + 13, 40, 22, 0xFF4CA8E0);
            graphics_fill_rect(x + 14, y + 35, 40, 4,  0xFF1F2F40);
            graphics_fill_rect(x + 17, y + 16, 6,  6,  0xFFFFD166);
            graphics_fill_rect(x + 17, y + 25, 6,  6,  0xFFFFFFFF);
            graphics_fill_rect(x + 30, y + 41, 8,  4,  0xFFDDEAF4);
            graphics_fill_rect(x + 24, y + 45, 20, 2,  0xFFFFFFFF);
            break;

        case 'T': /* Terminal */
            graphics_fill_rect(x + 12, y + 11, 44, 34, 0xFF0F1924);
            graphics_draw_rect(x + 12, y + 11, 44, 34, 0xFF6CA8D4);
            graphics_fill_rect(x + 12, y + 11, 44, 7,  0xFF2B4154);
            graphics_draw_line(x + 18, y + 24, x + 24, y + 29, 0xFF4ADE80);
            graphics_draw_line(x + 24, y + 29, x + 18, y + 34, 0xFF4ADE80);
            graphics_fill_rect(x + 28, y + 33, 12, 2,  0xFFE2F1FF);
            break;

        case 'A': /* Ayarlar (Disli cark) */
            graphics_fill_rect(x + 22, y + 18, 24, 22, 0xFFEAF2F8);
            graphics_fill_rect(x + 18, y + 22, 32, 14, 0xFFEAF2F8);
            graphics_fill_rect(x + 30, y + 12, 8,  6,  0xFFEAF2F8);
            graphics_fill_rect(x + 30, y + 40, 8,  6,  0xFFEAF2F8);
            graphics_fill_rect(x + 13, y + 25, 6,  8,  0xFFEAF2F8);
            graphics_fill_rect(x + 49, y + 25, 6,  8,  0xFFEAF2F8);
            graphics_fill_rect(x + 27, y + 23, 14, 12, 0xFF6C9FC4);
            graphics_draw_rect(x + 27, y + 23, 14, 12, 0xFF2E5470);
            break;

        case 'G': /* Gorevler (Performans grafigi) */
            graphics_fill_rect(x + 12, y + 12, 44, 34, 0xFF132A2E);
            graphics_draw_rect(x + 12, y + 12, 44, 34, 0xFF8BE2B0);
            graphics_draw_line(x + 15, y + 30, x + 23, y + 30, 0xFF4ADE80);
            graphics_draw_line(x + 23, y + 30, x + 27, y + 19, 0xFF4ADE80);
            graphics_draw_line(x + 27, y + 19, x + 32, y + 38, 0xFF4ADE80);
            graphics_draw_line(x + 32, y + 38, x + 37, y + 24, 0xFF4ADE80);
            graphics_draw_line(x + 37, y + 24, x + 41, y + 30, 0xFF4ADE80);
            graphics_draw_line(x + 41, y + 30, x + 52, y + 30, 0xFF4ADE80);
            break;

        case 'H': /* Hesap Makinesi */
            graphics_fill_rect(x + 17, y + 9, 34, 40, 0xFFEAF2F8);
            graphics_draw_rect(x + 17, y + 9, 34, 40, 0xFF2E4963);
            graphics_fill_rect(x + 21, y + 13, 26, 9,  0xFF9ED4B0);
            graphics_fill_rect(x + 21, y + 26, 7, 5, 0xFF5D83C3);
            graphics_fill_rect(x + 31, y + 26, 7, 5, 0xFF5D83C3);
            graphics_fill_rect(x + 40, y + 26, 7, 5, 0xFFD9643A);
            graphics_fill_rect(x + 21, y + 34, 7, 5, 0xFF5D83C3);
            graphics_fill_rect(x + 31, y + 34, 7, 5, 0xFF5D83C3);
            graphics_fill_rect(x + 40, y + 34, 7, 5, 0xFFD9643A);
            graphics_fill_rect(x + 21, y + 42, 17, 4, 0xFF5D83C3);
            graphics_fill_rect(x + 40, y + 42, 7, 4, 0xFF2ECC71);
            break;

        case 'R': /* Geri Donusum Kutusu */
            graphics_fill_rect(x + 26, y + 8,  16, 4,  0xFFDFE8EF);
            graphics_fill_rect(x + 16, y + 12, 36, 5,  0xFFFFFFFF);
            graphics_fill_rect(x + 18, y + 17, 32, 30, 0xFFC5D2DD);
            graphics_draw_rect(x + 18, y + 17, 32, 30, 0xFF3E5263);
            if (recycle_bin_get_count() > 0)
            {
                graphics_fill_rect(x + 22, y + 11, 10, 6, 0xFFFFE082);
                graphics_fill_rect(x + 34, y + 10, 12, 7, 0xFF9BE1FB);
            }
            graphics_fill_rect(x + 24, y + 22, 3, 20, 0xFF5E7385);
            graphics_fill_rect(x + 32, y + 22, 3, 20, 0xFF5E7385);
            graphics_fill_rect(x + 40, y + 22, 3, 20, 0xFF5E7385);
            break;

        case 'C': /* Denetim Masasi */
            graphics_fill_rect(x + 12, y + 11, 44, 34, 0xFFEAF2F8);
            graphics_draw_rect(x + 12, y + 11, 44, 34, 0xFF244967);
            graphics_fill_rect(x + 18, y + 19, 32, 4,  0xFF3E6C90);
            graphics_fill_rect(x + 18, y + 29, 32, 4,  0xFF3E6C90);
            graphics_fill_rect(x + 18, y + 39, 32, 4,  0xFF3E6C90);
            graphics_fill_rect(x + 24, y + 16, 7,  10, 0xFF4CA8E0);
            graphics_fill_rect(x + 38, y + 26, 7,  10, 0xFF4ADE80);
            graphics_fill_rect(x + 29, y + 36, 7,  10, 0xFFFFD166);
            break;

        case 'W': /* Tarayici (Dunya) */
        default:
            graphics_fill_rect(x + 18, y + 14, 32, 30, 0xFF55B6E8);
            graphics_fill_rect(x + 15, y + 19, 38, 20, 0xFF55B6E8);
            graphics_fill_rect(x + 23, y + 11, 22, 36, 0xFF55B6E8);
            graphics_draw_rect(x + 18, y + 14, 32, 30, 0xFFEAF7FF);
            graphics_draw_line(x + 15, y + 29, x + 53, y + 29, 0xFFFFFFFF);
            graphics_draw_line(x + 34, y + 11, x + 34, y + 47, 0xFFFFFFFF);
            graphics_fill_rect(x + 24, y + 19, 8,  7,  0xFF66C97E);
            graphics_fill_rect(x + 36, y + 31, 9,  8,  0xFF66C97E);
            break;
    }
}

static void desktop_draw_icon(int32_t x, int32_t y, const desktop_icon_t* icon, int selected)
{
    if (selected)
    {
        graphics_fill_rect(x-5,y-5,DESKTOP_ICON_WIDTH+10,DESKTOP_ICON_HEIGHT+24,0x553B9BD2);
        graphics_draw_rect(x-5,y-5,DESKTOP_ICON_WIDTH+10,DESKTOP_ICON_HEIGHT+24,0xFF9BDFFF);
    }
    graphics_fill_rect(x+5,y+5,DESKTOP_ICON_WIDTH,DESKTOP_ICON_HEIGHT,0x44000000);
    graphics_fill_rect(x+2,y+1,DESKTOP_ICON_WIDTH-4,DESKTOP_ICON_HEIGHT-4,icon->color);
    graphics_fill_rect(x+3,y+2,DESKTOP_ICON_WIDTH-6,2,0x99FFFFFF);
    graphics_draw_rect(x+2,y+1,DESKTOP_ICON_WIDTH-4,DESKTOP_ICON_HEIGHT-4,0xFFECF6FF);
    desktop_draw_builtin_logo(x, y, icon->symbol);
    graphics_draw_string(x+4,y+DESKTOP_ICON_HEIGHT+2,icon->label,0xFFFFFFFF,0,1);
}

static uint32_t desktop_ctx_menu_height(void)
{
    if (context_menu_mode == CTX_MENU_DYNAMIC) return 86;
    if (context_menu_mode == CTX_MENU_BUILTIN)
        return (context_menu_target == 7) ? 86 : 62; /* 7 = Geri Donusum */
    return 234;
}

static void desktop_ctx_draw_item_icon(int32_t x, int32_t y, int kind)
{
    switch (kind)
    {
        case 0: /* Gorunum (2x2 izgara) */
            graphics_draw_rect(x, y, 5, 5, 0xFFEAEAEAU);
            graphics_draw_rect(x + 7, y, 5, 5, 0xFFEAEAEAU);
            graphics_draw_rect(x, y + 7, 5, 5, 0xFFEAEAEAU);
            graphics_draw_rect(x + 7, y + 7, 5, 5, 0xFFEAEAEAU);
            break;
        case 1: /* Siralama (oklar) */
            graphics_draw_line(x + 3, y + 1, x + 3, y + 11, 0xFFEAEAEAU);
            graphics_draw_line(x + 1, y + 3, x + 3, y + 1, 0xFFEAEAEAU);
            graphics_draw_line(x + 8, y + 1, x + 8, y + 11, 0xFF60CDFFU);
            graphics_draw_line(x + 8, y + 11, x + 10, y + 9, 0xFF60CDFFU);
            break;
        case 2: /* Yenile */
            graphics_draw_rect(x + 2, y + 2, 8, 8, 0xFF60CDFFU);
            graphics_fill_rect(x + 8, y + 1, 3, 3, 0xFFFFFFFFU);
            break;
        case 3: /* Yeni (+) */
            graphics_draw_rect(x + 1, y + 1, 10, 10, 0xFFEAEAEAU);
            graphics_draw_line(x + 6, y + 3, x + 6, y + 9, 0xFF60CDFFU);
            graphics_draw_line(x + 3, y + 6, x + 9, y + 6, 0xFF60CDFFU);
            break;
        case 4: /* Belge */
            graphics_draw_rect(x + 2, y + 1, 8, 10, 0xFFEAEAEAU);
            graphics_fill_rect(x + 4, y + 4, 4, 1, 0xFF60CDFFU);
            graphics_fill_rect(x + 4, y + 7, 4, 1, 0xFFEAEAEAU);
            break;
        case 5: /* Ozellikler */
            graphics_draw_line(x + 2, y + 10, x + 10, y + 2, 0xFFEAEAEAU);
            graphics_fill_rect(x + 8, y + 1, 3, 3, 0xFF60CDFFU);
            break;
        case 6: /* Terminal */
            graphics_fill_rect(x, y + 1, 12, 10, 0xFF000000U);
            graphics_draw_rect(x, y + 1, 12, 10, 0xFF8A8A8AU);
            graphics_draw_line(x + 2, y + 4, x + 5, y + 6, 0xFFFFFFFFU);
            graphics_draw_line(x + 5, y + 6, x + 2, y + 8, 0xFFFFFFFFU);
            graphics_fill_rect(x + 6, y + 8, 4, 1, 0xFFFFFFFFU);
            break;
        case 7: /* Ayarlar */
            graphics_fill_rect(x + 3, y + 3, 6, 6, 0xFFEAEAEAU);
            graphics_fill_rect(x + 5, y + 5, 2, 2, 0xFF262626U);
            break;
        default: break;
    }
}

static void desktop_draw_context_menu(void)
{
    if (!context_menu_open) return;
    int32_t x = context_menu_x, y = context_menu_y;
    const uint32_t menu_w = 228;
    const uint32_t menu_h = desktop_ctx_menu_height();
    uint32_t sw = graphics_width();
    uint32_t sh = graphics_height() > GUI_TASKBAR_HEIGHT ? graphics_height() - GUI_TASKBAR_HEIGHT : graphics_height();
    if (x + (int32_t)menu_w > (int32_t)sw) x = (int32_t)sw - (int32_t)menu_w - 2;
    if (y + (int32_t)menu_h > (int32_t)sh) y = (int32_t)sh - (int32_t)menu_h - 2;
    if (x < 2) x = 2;
    if (y < 2) y = 2;
    context_menu_x = x; context_menu_y = y;

    /* Windows 11 koyu sag tik menusu */
    graphics_fill_rect(x + 5, y + 5, menu_w, menu_h, 0x66000000U);
    graphics_fill_rect(x, y, menu_w, menu_h, 0xFF262626U);
    graphics_draw_rect(x, y, menu_w, menu_h, 0xFF424242U);

    if (context_menu_mode == CTX_MENU_DYNAMIC)
    {
        vfs_node_t* items[DESKTOP_DYNAMIC_MAX];
        int count = desktop_get_dynamic_items(items);
        int sel_n = 0;
        for (int i = 0; i < count; i++) if (dynamic_selected[i]) sel_n++;
        char short_t[26];
        if (sel_n > 1)
            snprintf(short_t, sizeof(short_t), "%d items selected", sel_n);
        else
        {
            const char* title = (context_menu_target >= 0 && context_menu_target < count)
                                    ? items[context_menu_target]->name : "Item";
            strncpy(short_t, title, sizeof(short_t) - 1);
            short_t[sizeof(short_t) - 1] = '\0';
        }
        graphics_draw_string(x + 12, y + 10, short_t, 0xFFA0A0A0U, 0, 1);
        graphics_draw_line(x + 10, y + 25, x + (int32_t)menu_w - 10, y + 25, 0xFF3A3A3AU);
        graphics_draw_string(x + 14, y + 36, "Open", 0xFFF0F0F0U, 0, 1);
        graphics_draw_line(x + 10, y + 52, x + (int32_t)menu_w - 10, y + 52, 0xFF3A3A3AU);
        desktop_draw_delete_icon(x + 12, y + 60);
        if (sel_n > 1)
        {
            char del_lbl[28];
            snprintf(del_lbl, sizeof(del_lbl), "Delete Selected (%d)", sel_n);
            graphics_draw_string(x + 30, y + 62, del_lbl, 0xFFFF7A7AU, 0, 1);
        }
        else
            graphics_draw_string(x + 30, y + 62, "Delete (Recycle Bin)", 0xFFFF7A7AU, 0, 1);
    }
    else if (context_menu_mode == CTX_MENU_BUILTIN)
    {
        const char* title = (context_menu_target >= 0 && context_menu_target < (int)DESKTOP_ICON_COUNT)
                                ? desktop_icons[context_menu_target].label : "Application";
        graphics_draw_string(x + 12, y + 10, title, 0xFFA0A0A0U, 0, 1);
        graphics_draw_line(x + 10, y + 25, x + (int32_t)menu_w - 10, y + 25, 0xFF3A3A3AU);
        graphics_draw_string(x + 14, y + 36, "Open", 0xFFF0F0F0U, 0, 1);
        if (context_menu_target == 7) /* Geri Donusum */
        {
            graphics_draw_line(x + 10, y + 52, x + (int32_t)menu_w - 10, y + 52, 0xFF3A3A3AU);
            desktop_draw_delete_icon(x + 12, y + 60);
            graphics_draw_string(x + 30, y + 62, "Empty Bin", 0xFFFF7A7AU, 0, 1);
        }
    }
    else
    {
        /* Bolum 1: Gorunum / Siralama / Yenile */
        desktop_ctx_draw_item_icon(x + 12, y + 12, 0);
        graphics_draw_string(x + 34, y + 13, "View", 0xFFF0F0F0U, 0, 1);
        graphics_draw_string(x + (int32_t)menu_w - 16, y + 13, ">", 0xFFA0A0A0U, 0, 1);

        desktop_ctx_draw_item_icon(x + 12, y + 36, 1);
        graphics_draw_string(x + 34, y + 37, "Sort by", 0xFFF0F0F0U, 0, 1);
        graphics_draw_string(x + (int32_t)menu_w - 16, y + 37, ">", 0xFFA0A0A0U, 0, 1);

        desktop_ctx_draw_item_icon(x + 12, y + 60, 2);
        graphics_draw_string(x + 34, y + 61, "Refresh", 0xFFF0F0F0U, 0, 1);

        graphics_draw_line(x + 10, y + 80, x + (int32_t)menu_w - 10, y + 80, 0xFF3C3C3CU);

        /* Bolum 2: Yeni Klasor / Yeni Belge / Ozellikler */
        desktop_ctx_draw_item_icon(x + 12, y + 89, 3);
        graphics_draw_string(x + 34, y + 90, "New folder", 0xFFF0F0F0U, 0, 1);

        desktop_ctx_draw_item_icon(x + 12, y + 113, 4);
        graphics_draw_string(x + 34, y + 114, "New text document", 0xFFF0F0F0U, 0, 1);

        desktop_ctx_draw_item_icon(x + 12, y + 137, 5);
        graphics_draw_string(x + 34, y + 138, "Properties", 0xFFF0F0F0U, 0, 1);
        graphics_draw_string(x + (int32_t)menu_w - 64, y + 138, "Alt+Enter", 0xFF9A9A9AU, 0, 1);

        graphics_draw_line(x + 10, y + 157, x + (int32_t)menu_w - 10, y + 157, 0xFF3C3C3CU);

        /* Bolum 3: Terminalde Ac / Ayarlar */
        desktop_ctx_draw_item_icon(x + 12, y + 167, 6);
        graphics_draw_string(x + 34, y + 168, "Open in Terminal", 0xFFF0F0F0U, 0, 1);

        desktop_ctx_draw_item_icon(x + 12, y + 195, 7);
        graphics_draw_string(x + 34, y + 196, "Display settings", 0xFFF0F0F0U, 0, 1);
    }
}

static int desktop_create_item(int directory)
{
    char path[VFS_PATH_MAX];
    const char* base = directory ? "New Folder" : "New Text Document";
    for (uint32_t n = 1; n < 1000; n++)
    {
        if (directory) snprintf(path, sizeof(path), "%s/%s %u", desktop_path, base, n);
        else snprintf(path, sizeof(path), "%s/%s %u.txt", desktop_path, base, n);
        if (vfs_lookup(path) != NULL) continue;
        int result = vfs_create(path, directory ? VFS_TYPE_DIRECTORY : VFS_TYPE_FILE);
        if (result == GOROS_OK && !directory)
        {
            vfs_node_t* file = vfs_lookup(path);
            static const char text[] = "GOROS text document\r\n";
            if (file != NULL) vfs_write(file, text, sizeof(text) - 1, 0);
        }
        if (result == GOROS_OK) desktop_resolve_overlaps();
        return result == GOROS_OK;
    }
    return 0;
}

static void desktop_clear_selection(void)
{
    memset(builtin_selected, 0, sizeof(builtin_selected));
    memset(dynamic_selected, 0, sizeof(dynamic_selected));
}

static void desktop_snapshot_positions(void)
{
    for (uint32_t i = 0; i < DESKTOP_ICON_COUNT; i++)
    { builtin_snapshot_x[i] = builtin_x[i]; builtin_snapshot_y[i] = builtin_y[i]; }
    vfs_node_t* items[DESKTOP_DYNAMIC_MAX];
    int count = desktop_get_dynamic_items(items);
    for (int i = 0; i < count; i++)
        desktop_dynamic_position(items[i], i, &dynamic_snapshot_x[i], &dynamic_snapshot_y[i]);
}

static void desktop_open_target(int type, int index)
{
    if (type == 1 && index >= 0 && index < (int)DESKTOP_ICON_COUNT)
    {
        if (desktop_icons[index].open) desktop_icons[index].open();
    }
    else if (type == 2 && index >= 0)
    {
        vfs_node_t* items[DESKTOP_DYNAMIC_MAX];
        int count = desktop_get_dynamic_items(items);
        if (index < count)
        {
            char path[VFS_PATH_MAX];
            desktop_build_item_path(items[index]->name, path, sizeof(path));
            if (items[index]->type == VFS_TYPE_DIRECTORY) explorer_open_path(path);
            else explorer_open_file_path(path);
        }
    }
}

static void desktop_save_layout(void);

static void desktop_delete_dynamic_index(int index)
{
    vfs_node_t* items[DESKTOP_DYNAMIC_MAX];
    int count = desktop_get_dynamic_items(items);
    if (index < 0 || index >= count) return;
    char path[VFS_PATH_MAX];
    desktop_build_item_path(items[index]->name, path, sizeof(path));
    char name_copy[VFS_NAME_MAX];
    strncpy(name_copy, items[index]->name, sizeof(name_copy) - 1);
    name_copy[sizeof(name_copy) - 1] = '\0';

    if (recycle_bin_delete_file(path) == GOROS_OK)
    {
        desktop_remove_layout_entry(name_copy);
        desktop_clear_selection();
        desktop_save_layout();
    }
}

static void desktop_delete_selected(void)
{
    vfs_node_t* items[DESKTOP_DYNAMIC_MAX];
    int count = desktop_get_dynamic_items(items);
    char to_del[DESKTOP_DYNAMIC_MAX][VFS_NAME_MAX];
    int del_n = 0;

    for (int i = 0; i < count; i++)
    {
        if (dynamic_selected[i])
        {
            strncpy(to_del[del_n], items[i]->name, VFS_NAME_MAX - 1);
            to_del[del_n][VFS_NAME_MAX - 1] = '\0';
            del_n++;
        }
    }
    if (del_n == 0) return;

    for (int i = 0; i < del_n; i++)
    {
        char path[VFS_PATH_MAX];
        desktop_build_item_path(to_del[i], path, sizeof(path));
        if (recycle_bin_delete_file(path) == GOROS_OK)
            desktop_remove_layout_entry(to_del[i]);
    }
    desktop_clear_selection();
    desktop_save_layout();
    compositor_invalidate();
}

static void desktop_load_layout(void)
{
    vfs_node_t* file = vfs_lookup(desktop_layout_path);
    if (file == NULL || file->type != VFS_TYPE_FILE || file->size < sizeof(desktop_layout_file_t))
        return;
    desktop_layout_file_t saved;
    memset(&saved, 0, sizeof(saved));
    int read = vfs_read(file, &saved, sizeof(saved), 0);
    if (read != (int)sizeof(saved) || saved.magic != DESKTOP_LAYOUT_MAGIC ||
        saved.version != DESKTOP_LAYOUT_VERSION)
        return;
    for (uint32_t i = 0; i < DESKTOP_ICON_COUNT; i++)
    {
        builtin_x[i] = saved.builtin_x[i];
        builtin_y[i] = saved.builtin_y[i];
    }
    memcpy(dynamic_layout, saved.dynamic, sizeof(dynamic_layout));
}

static void desktop_save_layout(void)
{
    desktop_layout_file_t saved;
    memset(&saved, 0, sizeof(saved));
    saved.magic = DESKTOP_LAYOUT_MAGIC;
    saved.version = DESKTOP_LAYOUT_VERSION;
    for (uint32_t i = 0; i < DESKTOP_ICON_COUNT; i++)
    {
        saved.builtin_x[i] = builtin_x[i];
        saved.builtin_y[i] = builtin_y[i];
    }
    memcpy(saved.dynamic, dynamic_layout, sizeof(dynamic_layout));

    vfs_node_t* file = vfs_lookup(desktop_layout_path);
    if (file == NULL)
    {
        if (vfs_touch(desktop_layout_path) != GOROS_OK)
            return;
        file = vfs_lookup(desktop_layout_path);
    }
    if (file != NULL)
        (void)vfs_write(file, &saved, sizeof(saved), 0);
}

void desktop_initialize(void)
{
    memset(dynamic_layout, 0, sizeof(dynamic_layout));
    desktop_clear_selection();
    context_menu_open = 0;
    context_menu_mode = CTX_MENU_DESKTOP;
    context_menu_target = -1;
    drag_mode = DESKTOP_DRAG_NONE;
    last_click_tick = 0; last_click_type = 0; last_click_index = -1;
    last_dcol = 0; last_drow = 0;
    for (uint32_t i = 0; i < DESKTOP_ICON_COUNT; i++)
        desktop_default_builtin_position(i, &builtin_x[i], &builtin_y[i]);
    if (vfs_lookup("/C/Users/GOROS/Desktop") != NULL)
    {
        strncpy(desktop_path, "/C/Users/GOROS/Desktop", sizeof(desktop_path) - 1);
    }
    else
    {
        strncpy(desktop_path, "/Home/Desktop", sizeof(desktop_path) - 1);
    }
    /* QEMU vvfat uzerinde nokta-onekli uzun dosya yazimi 'Error handling renames (-2)'
     * ile QEMU'yu dusurebildigi icin masaustu yerlesimini bellek-ici /Home altinda tut. */
    strncpy(desktop_layout_path, "/Home/.goros_desktop.layout", sizeof(desktop_layout_path) - 1);
    desktop_path[sizeof(desktop_path) - 1] = '\0';
    desktop_layout_path[sizeof(desktop_layout_path) - 1] = '\0';
    desktop_load_layout();
    desktop_resolve_overlaps();
}

const char* desktop_get_path(void) { return desktop_path; }

void desktop_invalidate_background(void)
{
    framebuffer_invalidate_background();
    compositor_invalidate();
}

void desktop_display_changed(void)
{
    desktop_resolve_overlaps();
    desktop_save_layout();
    desktop_invalidate_background();
}

void desktop_render(void)
{
    uint32_t width = graphics_width(), height = graphics_height();
    if (width == 0 || height <= GUI_TASKBAR_HEIGHT) return;
    uint32_t work_height = height - GUI_TASKBAR_HEIGHT;
    if (!framebuffer_restore_background())
    {
        desktop_draw_wallpaper(width, work_height);
        framebuffer_capture_background();
    }

    /* Surukleme sirasinda kademeli hedef izgara cercevelerini goster */
    if (drag_mode == DESKTOP_DRAG_ICONS && drag_moved)
    {
        for (uint32_t i = 0; i < DESKTOP_ICON_COUNT; i++)
            if (builtin_selected[i])
                graphics_draw_rect(builtin_x[i] - 6, builtin_y[i] - 6,
                                   DESKTOP_ICON_WIDTH + 12, DESKTOP_ICON_HEIGHT + 26, 0x99FFFFFFU);
        vfs_node_t* items[DESKTOP_DYNAMIC_MAX];
        int count = desktop_get_dynamic_items(items);
        for (int i = 0; i < count; i++)
        {
            if (!dynamic_selected[i]) continue;
            int32_t x, y;
            desktop_dynamic_position(items[i], i, &x, &y);
            graphics_draw_rect(x - 6, y - 6, 86, 84, 0x99FFFFFFU);
        }
    }

    for (uint32_t i = 0; i < DESKTOP_ICON_COUNT; i++)
    {
        if (builtin_y[i] + DESKTOP_ICON_HEIGHT + 18 >= (int32_t)work_height) continue;
        desktop_draw_icon(builtin_x[i], builtin_y[i], &desktop_icons[i], builtin_selected[i]);
    }
    vfs_node_t* items[DESKTOP_DYNAMIC_MAX];
    int count = desktop_get_dynamic_items(items);
    for (int i = 0; i < count; i++)
    {
        int32_t x, y;
        desktop_dynamic_position(items[i], i, &x, &y);
        if (y + 84 >= (int32_t)work_height) continue;
        desktop_draw_dynamic_icon(x, y, items[i], dynamic_selected[i]);
    }

    if (drag_mode == DESKTOP_DRAG_MARQUEE)
    {
        int32_t x = drag_start_x < drag_end_x ? drag_start_x : drag_end_x;
        int32_t y = drag_start_y < drag_end_y ? drag_start_y : drag_end_y;
        uint32_t w = (uint32_t)(drag_start_x > drag_end_x ? drag_start_x - drag_end_x : drag_end_x - drag_start_x);
        uint32_t h = (uint32_t)(drag_start_y > drag_end_y ? drag_start_y - drag_end_y : drag_end_y - drag_start_y);
        graphics_blend_rect(x, y, w, h, 0x443B9BD2);
        graphics_draw_rect(x, y, w, h, 0xFF9BDFFF);
    }
    desktop_draw_context_menu();
}

static int desktop_hit_test(int32_t x, int32_t y, int* out_type, int* out_index)
{
    for (uint32_t i = 0; i < DESKTOP_ICON_COUNT; i++)
    {
        if (widgets_point_in_rect(x, y, builtin_x[i] - 5, builtin_y[i] - 5,
                                  DESKTOP_ICON_WIDTH + 10, DESKTOP_ICON_HEIGHT + 24))
        {
            *out_type = 1; *out_index = (int)i; return 1;
        }
    }
    vfs_node_t* items[DESKTOP_DYNAMIC_MAX];
    int count = desktop_get_dynamic_items(items);
    for (int i = 0; i < count; i++)
    {
        int32_t dx, dy;
        desktop_dynamic_position(items[i], i, &dx, &dy);
        if (widgets_point_in_rect(x, y, dx - 5, dy - 5, 84, 82))
        {
            *out_type = 2; *out_index = i; return 1;
        }
    }
    *out_type = 0; *out_index = -1; return 0;
}

void desktop_handle_click(int32_t x, int32_t y)
{
    if (context_menu_open)
    {
        int32_t mx = context_menu_x, my = context_menu_y;
        uint32_t mh = desktop_ctx_menu_height();
        desktop_ctx_mode_t mode = context_menu_mode;
        int tgt = context_menu_target;
        context_menu_open = 0;

        if (widgets_point_in_rect(x, y, mx, my, 228, mh))
        {
            if (mode == CTX_MENU_DYNAMIC)
            {
                if (y >= my + 28 && y < my + 52)
                    desktop_open_target(2, tgt);
                else if (y >= my + 52)
                {
                    vfs_node_t* items[DESKTOP_DYNAMIC_MAX];
                    int count = desktop_get_dynamic_items(items);
                    int sel_n = 0;
                    for (int i = 0; i < count; i++) if (dynamic_selected[i]) sel_n++;
                    if (sel_n > 1) desktop_delete_selected();
                    else desktop_delete_dynamic_index(tgt);
                }
            }
            else if (mode == CTX_MENU_BUILTIN)
            {
                if (y >= my + 28 && y < my + 52)
                    desktop_open_target(1, tgt);
                else if (tgt == 7 && y >= my + 52)
                    recycle_bin_empty();
            }
            else
            {
                if (y >= my + 4 && y < my + 30) { desktop_resolve_overlaps(); }
                else if (y >= my + 30 && y < my + 54) { desktop_resolve_overlaps(); desktop_save_layout(); }
                else if (y >= my + 54 && y < my + 80) { compositor_invalidate(); }
                else if (y >= my + 82 && y < my + 108) desktop_create_item(1);
                else if (y >= my + 108 && y < my + 132) desktop_create_item(0);
                else if (y >= my + 132 && y < my + 157) controlpanel_open_item("System");
                else if (y >= my + 159 && y < my + 188) terminal_open();
                else if (y >= my + 188 && y < my + 228) settings_open();
            }
        }
        compositor_invalidate();
        return;
    }

    drag_mode = DESKTOP_DRAG_NONE;
    drag_moved = 0;
    drag_target_type = 0;
    drag_target_index = -1;
    last_dcol = 0;
    last_drow = 0;

    int hit_type = 0, hit_index = -1;
    desktop_hit_test(x, y, &hit_type, &hit_index);

    if (hit_type != 0)
    {
        uint8_t k_shift = 0, k_ctrl = 0, k_alt = 0;
        keyboard_get_state(NULL, NULL, &k_shift, &k_ctrl, &k_alt);
        GOROS_UNUSED(k_alt);
        int already = (hit_type == 1) ? builtin_selected[hit_index] : dynamic_selected[hit_index];
        if (k_ctrl)
        {
            if (hit_type == 1) builtin_selected[hit_index] = (uint8_t)!builtin_selected[hit_index];
            else dynamic_selected[hit_index] = (uint8_t)!dynamic_selected[hit_index];
        }
        else if (k_shift && hit_type == 2 && last_sel_type == 2 && last_sel_index >= 0)
        {
            int a = (last_sel_index < hit_index) ? last_sel_index : hit_index;
            int b = (last_sel_index < hit_index) ? hit_index : last_sel_index;
            vfs_node_t* items[DESKTOP_DYNAMIC_MAX];
            int count = desktop_get_dynamic_items(items);
            if (b >= count) b = count - 1;
            for (int i = a; i <= b; i++) dynamic_selected[i] = 1;
        }
        else if (!already)
        {
            desktop_clear_selection();
            if (hit_type == 1) builtin_selected[hit_index] = 1;
            else dynamic_selected[hit_index] = 1;
        }
        last_sel_type = hit_type;
        last_sel_index = hit_index;
        int still_sel = (hit_type == 1) ? builtin_selected[hit_index] : dynamic_selected[hit_index];
        if (still_sel)
        {
            drag_mode = DESKTOP_DRAG_ICONS;
            drag_target_type = hit_type;
            drag_target_index = hit_index;
            drag_start_x = drag_end_x = x;
            drag_start_y = drag_end_y = y;
            desktop_snapshot_positions();
        }
        context_menu_open = 0;
    }
    else
    {
        desktop_clear_selection();
        drag_mode = DESKTOP_DRAG_MARQUEE;
        drag_start_x = drag_end_x = x;
        drag_start_y = drag_end_y = y;
        drag_moved = 0;
        last_click_type = 0;
        context_menu_open = 0;
    }
    compositor_invalidate();
}

static int desktop_rect_intersects(int32_t ax, int32_t ay, uint32_t aw, uint32_t ah,
                                   int32_t bx, int32_t by, uint32_t bw, uint32_t bh)
{
    return ax < (bx + (int32_t)bw) && bx < (ax + (int32_t)aw) &&
           ay < (by + (int32_t)bh) && by < (ay + (int32_t)ah);
}

void desktop_handle_mouse_move(int32_t x, int32_t y, uint8_t buttons)
{
    if ((buttons & MOUSE_BUTTON_LEFT) == 0 || drag_mode == DESKTOP_DRAG_NONE) return;
    drag_end_x = x;
    drag_end_y = y;

    if (drag_mode == DESKTOP_DRAG_MARQUEE)
    {
        int32_t rx = drag_start_x < drag_end_x ? drag_start_x : drag_end_x;
        int32_t ry = drag_start_y < drag_end_y ? drag_start_y : drag_end_y;
        uint32_t rw = (uint32_t)(drag_start_x > drag_end_x ? drag_start_x - drag_end_x : drag_end_x - drag_start_x);
        uint32_t rh = (uint32_t)(drag_start_y > drag_end_y ? drag_start_y - drag_end_y : drag_end_y - drag_start_y);
        desktop_clear_selection();
        if (rw > 3 || rh > 3)
        {
            for (uint32_t i = 0; i < DESKTOP_ICON_COUNT; i++)
                builtin_selected[i] = (uint8_t)desktop_rect_intersects(rx, ry, rw, rh,
                    builtin_x[i] - 5, builtin_y[i] - 5, DESKTOP_ICON_WIDTH + 10, DESKTOP_ICON_HEIGHT + 24);
            vfs_node_t* items[DESKTOP_DYNAMIC_MAX];
            int count = desktop_get_dynamic_items(items);
            for (int i = 0; i < count; i++)
            {
                int32_t ix, iy;
                desktop_dynamic_position(items[i], i, &ix, &iy);
                dynamic_selected[i] = (uint8_t)desktop_rect_intersects(rx, ry, rw, rh,
                    ix - 5, iy - 5, 84, 82);
            }
        }
        compositor_invalidate();
        return;
    }

    /* Kademeli izgara surukleme: ASLA smooth hareket etmez, yalnizca hucrelerde durur ve ic ice girmez! */
    int dcol = desktop_round_div(x - drag_start_x, DESKTOP_GRID_CELL_W);
    int drow = desktop_round_div(y - drag_start_y, DESKTOP_GRID_CELL_H);
    if (dcol == last_dcol && drow == last_drow)
        return; /* Ayni hucredeyse hic kipirdatma! */

    drag_moved = 1;
    last_dcol = dcol;
    last_drow = drow;

    int cols, rows;
    desktop_grid_dims(&cols, &rows);
    int total = cols * rows;
    static uint8_t occ[1024];
    if (total > (int)sizeof(occ)) total = (int)sizeof(occ);
    memset(occ, 0, (size_t)total);

    vfs_node_t* items[DESKTOP_DYNAMIC_MAX];
    int count = desktop_get_dynamic_items(items);

    /* Secili olmayan tum ikonlarin hucrelerini dolu olarak isaretle */
    for (uint32_t i = 0; i < DESKTOP_ICON_COUNT; i++)
    {
        if (builtin_selected[i]) continue;
        int c, r;
        desktop_px_to_cell(builtin_snapshot_x[i], builtin_snapshot_y[i], &c, &r);
        if (r * cols + c < total) occ[r * cols + c] = 1;
    }
    for (int i = 0; i < count; i++)
    {
        if (dynamic_selected[i]) continue;
        int c, r;
        desktop_px_to_cell(dynamic_snapshot_x[i], dynamic_snapshot_y[i], &c, &r);
        if (r * cols + c < total) occ[r * cols + c] = 1;
    }

    /* Secili her ikonu hedef kademeli hucreye (doluysa en yakin bos hucreye) yerlestir */
    for (uint32_t i = 0; i < DESKTOP_ICON_COUNT; i++)
    {
        if (!builtin_selected[i]) continue;
        int sc, sr, fc, fr;
        desktop_px_to_cell(builtin_snapshot_x[i], builtin_snapshot_y[i], &sc, &sr);
        desktop_find_nearest_free(sc + dcol, sr + drow, occ, cols, rows, &fc, &fr);
        desktop_cell_to_px(fc, fr, &builtin_x[i], &builtin_y[i]);
        if (fr * cols + fc < total) occ[fr * cols + fc] = 1;
    }
    for (int i = 0; i < count; i++)
    {
        if (!dynamic_selected[i]) continue;
        desktop_layout_entry_t* entry = desktop_layout_for(items[i]->name, 1, i);
        if (entry == NULL) continue;
        int sc, sr, fc, fr;
        desktop_px_to_cell(dynamic_snapshot_x[i], dynamic_snapshot_y[i], &sc, &sr);
        desktop_find_nearest_free(sc + dcol, sr + drow, occ, cols, rows, &fc, &fr);
        desktop_cell_to_px(fc, fr, &entry->x, &entry->y);
        if (fr * cols + fc < total) occ[fr * cols + fc] = 1;
    }

    compositor_invalidate();
}

void desktop_handle_mouse_up(int32_t x, int32_t y)
{
    GOROS_UNUSED(x); GOROS_UNUSED(y);
    if (drag_mode == DESKTOP_DRAG_ICONS && !drag_moved && drag_target_type != 0)
    {
        uint64_t now = scheduler_get_ticks();
        if (last_click_type == drag_target_type && last_click_index == drag_target_index &&
            now - last_click_tick <= 500)
        {
            int type = drag_target_type, index = drag_target_index;
            last_click_type = 0; last_click_index = -1;
            drag_mode = DESKTOP_DRAG_NONE;
            desktop_open_target(type, index);
        }
        else
        {
            last_click_type = drag_target_type;
            last_click_index = drag_target_index;
            last_click_tick = now;
        }
    }
    else if (drag_mode == DESKTOP_DRAG_ICONS && drag_moved)
    {
        last_click_type = 0; last_click_index = -1;
        desktop_resolve_overlaps();
        desktop_save_layout();
    }
    drag_mode = DESKTOP_DRAG_NONE;
    drag_target_type = 0;
    drag_target_index = -1;
    drag_moved = 0;
    last_dcol = 0;
    last_drow = 0;
    compositor_invalidate();
}

void desktop_handle_right_click(int32_t x, int32_t y)
{
    if (y >= (int32_t)graphics_height() - GUI_TASKBAR_HEIGHT) return;

    int hit_type = 0, hit_index = -1;
    desktop_hit_test(x, y, &hit_type, &hit_index);

    if (hit_type == 2)
    {
        if (!dynamic_selected[hit_index])
        {
            desktop_clear_selection();
            dynamic_selected[hit_index] = 1;
        }
        last_sel_type = 2;
        last_sel_index = hit_index;
        context_menu_mode = CTX_MENU_DYNAMIC;
        context_menu_target = hit_index;
    }
    else if (hit_type == 1)
    {
        desktop_clear_selection();
        builtin_selected[hit_index] = 1;
        context_menu_mode = CTX_MENU_BUILTIN;
        context_menu_target = hit_index;
    }
    else
    {
        context_menu_mode = CTX_MENU_DESKTOP;
        context_menu_target = -1;
    }

    context_menu_x = x;
    context_menu_y = y;
    context_menu_open = 1;
    drag_mode = DESKTOP_DRAG_NONE;
    compositor_invalidate();
}

int desktop_handle_key(char key)
{
    if (key == KEY_DELETE)
    {
        desktop_delete_selected();
        return 1;
    }
    if (key == 0x01) /* Ctrl+A: tum masaustu dosya/klasorlerini sec */
    {
        vfs_node_t* items[DESKTOP_DYNAMIC_MAX];
        int count = desktop_get_dynamic_items(items);
        desktop_clear_selection();
        for (int i = 0; i < count; i++) dynamic_selected[i] = 1;
        compositor_invalidate();
        return 1;
    }
    return 0;
}
