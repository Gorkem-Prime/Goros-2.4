#include "kernel.h"

/* GOROS 2.4 Ayarlar - Kisisellestirme > Arka Plan (Onizleme + Uygula butonu) */

#define SET_SIDEBAR_W   196
#define SET_TOPBAR_H    38
#define SET_NAV_COUNT   9

#define SET_BG          0xFF201D1BU
#define SET_SIDEBAR_BG  0xFF1A1816U
#define SET_CARD_BG     0xFF2B2724U
#define SET_CARD_BDR    0xFF3A3531U
#define SET_BTN_BG      0xFF35312EU
#define SET_TEXT        0xFFF2F2F2U
#define SET_DIM         0xFFA8A29EU
#define SET_ACCENT      0xFFD0A9F5U

static const char* const set_nav_labels[SET_NAV_COUNT] =
{
    "Home",
    "System",
    "Network & internet",
    "Personalization",
    "Apps",
    "Accounts",
    "Time & language",
    "Accessibility",
    "GOROS Update"
};

static const char* const set_fit_labels[5] =
{
    "Fill", "Fit", "Stretch", "Tile", "Center"
};

static const uint32_t set_solid_palette[6] =
{
    0xFF1A1816U, 0xFF0B3B96U, 0xFF125A3CU, 0xFF6B215AU, 0xFF8C3B1AU, 0xFF263238U
};

static int set_pending_init = 0;
static int set_pending_solid = 0;
static int set_pending_preset = 0;
static int set_pending_fit = 0;
static uint32_t set_pending_color = 0xFF1A1816U;
static uint32_t* set_pending_px = NULL;
static uint32_t set_pending_w = 0;
static uint32_t set_pending_h = 0;
static char set_pending_file[96] = { 0 };
static char set_global_status[96] = { 0 };
static int set_dirty = 0;

typedef struct
{
    int page; /* varsayilan: 3 = Kisisellestirme > Arka Plan */
    char search[40];
} set_state_t;

static void set_clear_pending_px(void)
{
    if (set_pending_px != NULL)
    {
        kfree(set_pending_px);
        set_pending_px = NULL;
    }
    set_pending_w = 0;
    set_pending_h = 0;
}

static void set_sync_pending_from_desktop(void)
{
    set_pending_solid = desktop_get_wallpaper_solid();
    set_pending_preset = desktop_get_wallpaper_preset();
    set_pending_fit = desktop_get_wallpaper_fit();
    set_pending_color = desktop_get_wallpaper_color();
    set_dirty = 0;
    set_pending_init = 1;
}

static void settings_apply_pending(void)
{
    desktop_set_wallpaper_fit(set_pending_fit);
    if (set_pending_solid)
    {
        desktop_set_wallpaper_color(set_pending_color);
        strncpy(set_global_status, "Solid color background applied!", sizeof(set_global_status) - 1);
    }
    else if (set_pending_px != NULL && set_pending_w > 0 && set_pending_h > 0)
    {
        if (desktop_set_wallpaper_pixels(set_pending_px, set_pending_w, set_pending_h))
            snprintf(set_global_status, sizeof(set_global_status), "Applied: %s",
                     set_pending_file[0] ? set_pending_file : "Selected photo");
        else
            strncpy(set_global_status, "Could not copy background to memory", sizeof(set_global_status) - 1);
    }
    else
    {
        desktop_set_wallpaper_preset(set_pending_preset);
        set_pending_file[0] = '\0';
        strncpy(set_global_status, "Preset wallpaper applied!", sizeof(set_global_status) - 1);
    }
    set_dirty = 0;
    compositor_invalidate();
}

static void settings_on_wallpaper_picked(const char* path)
{
    if (path == NULL || path[0] == '\0') return;
    uint32_t* px = NULL;
    uint32_t w = 0, h = 0;
    char err[96];
    err[0] = '\0';

    if (imageviewer_decode_file(path, &px, &w, &h, err, sizeof(err)))
    {
        set_clear_pending_px();
        set_pending_px = px;
        set_pending_w = w;
        set_pending_h = h;
        set_pending_solid = 0;
        const char* base = strrchr(path, '/');
        base = base ? base + 1 : path;
        strncpy(set_pending_file, base, sizeof(set_pending_file) - 1);
        set_pending_file[sizeof(set_pending_file) - 1] = '\0';
        set_dirty = 1;
        snprintf(set_global_status, sizeof(set_global_status), "Selected: %s (%ux%u) - Click Apply", base, w, h);
    }
    else
    {
        snprintf(set_global_status, sizeof(set_global_status), "Error: %s",
                 err[0] ? err : "Could not open image");
    }
    compositor_invalidate();
}

static void set_draw_card(int32_t x, int32_t y, uint32_t w, uint32_t h)
{
    graphics_fill_rect(x, y, w, h, SET_CARD_BG);
    graphics_draw_rect(x, y, w, h, SET_CARD_BDR);
}

static void set_draw_thumb(int32_t x, int32_t y, uint32_t w, uint32_t h, int preset, int selected)
{
    uint32_t top = 0xFF07101FU, bot = 0xFF183A5AU, line = 0xFF2C82B6U;
    if (preset == 1)      { top = 0xFF02081CU; bot = 0xFF0B3B96U; line = 0xFF2C7EF8U; }
    else if (preset == 2) { top = 0xFF0A4DA2U; bot = 0xFF4CA8F0U; line = 0xFF8CD5FFU; }
    else if (preset == 3) { top = 0xFF160B36U; bot = 0xFF8E246CU; line = 0xFFFF8F52U; }
    else if (preset == 4) { top = 0xFF1C1026U; bot = 0xFFB8432EU; line = 0xFFFFB74DU; }

    for (uint32_t i = 0; i < h; i += 2)
        graphics_fill_rect(x, y + (int32_t)i, w, 2, (i < h / 2) ? top : bot);
    graphics_draw_line(x + 4, y + (int32_t)h - 4, x + (int32_t)w - 6, y + 6, line);
    graphics_draw_line(x + (int32_t)w / 3, y + (int32_t)h - 2, x + (int32_t)w - 4, y + (int32_t)h / 3, line);

    if (preset == 0)
    {
        /* Varsayilan GOROS duvar kagidi mini logosu */
        int32_t mx = x + (int32_t)(w * 3 / 4);
        int32_t my = y + (int32_t)(h * 2 / 5);
        int32_t r = (int32_t)(h / 5);
        if (r < 6) r = 6;
        graphics_fill_rect(mx - r, my - r, (uint32_t)(r * 2), (uint32_t)(r * 2), 0xFF0D4776U);
        graphics_draw_rect(mx - r, my - r, (uint32_t)(r * 2), (uint32_t)(r * 2), 0xFF58B5E8U);
        graphics_draw_string(mx - 3, my - 3, "G", 0xFFEAF7FFU, 0, 1);
    }

    graphics_draw_rect(x, y, w, h, selected ? SET_ACCENT : 0xFF4A4540U);
    if (selected)
        graphics_draw_rect(x - 1, y - 1, w + 2, h + 2, SET_ACCENT);
}

static void set_draw_preview_wallpaper(int32_t x, int32_t y, uint32_t w, uint32_t h)
{
    if (set_pending_solid)
    {
        graphics_fill_rect(x, y, w, h, set_pending_color);
        return;
    }

    uint32_t cw = 0, ch = 0;
    const uint32_t* cpx = set_pending_px;
    if (cpx != NULL)
    {
        cw = set_pending_w;
        ch = set_pending_h;
    }
    else
    {
        cpx = desktop_get_wallpaper_pixels(&cw, &ch);
    }

    if (cpx != NULL && cw > 0 && ch > 0)
    {
        int fit = set_pending_fit;
        graphics_fill_rect(x, y, w, h, 0xFF0A0A0CU);
        if (fit == 3) /* Dose */
        {
            for (uint32_t py = 0; py < h; py++)
                for (uint32_t px = 0; px < w; px++)
                    graphics_draw_pixel(x + (int32_t)px, y + (int32_t)py, cpx[(size_t)(py % ch) * cw + (px % cw)]);
            return;
        }
        if (fit == 1) /* Sigdir */
        {
            uint32_t dw = w;
            uint32_t dh = (uint32_t)(((uint64_t)ch * w) / cw);
            if (dh > h) { dh = h; dw = (uint32_t)(((uint64_t)cw * h) / ch); }
            if (dw < 1) dw = 1;
            if (dh < 1) dh = 1;
            int32_t ox = x + ((int32_t)w - (int32_t)dw) / 2;
            int32_t oy = y + ((int32_t)h - (int32_t)dh) / 2;
            for (uint32_t py = 0; py < dh; py++)
            {
                uint32_t sy = (uint32_t)(((uint64_t)py * ch) / dh);
                for (uint32_t px = 0; px < dw; px++)
                {
                    uint32_t sx = (uint32_t)(((uint64_t)px * cw) / dw);
                    graphics_draw_pixel(ox + (int32_t)px, oy + (int32_t)py, cpx[(size_t)sy * cw + sx]);
                }
            }
            return;
        }
        if (fit == 0) /* Doldur */
        {
            uint64_t lhs = (uint64_t)cw * h;
            uint64_t rhs = (uint64_t)ch * w;
            uint32_t cx0 = 0, cy0 = 0, crw = cw, crh = ch;
            if (lhs > rhs) { crw = (uint32_t)(((uint64_t)ch * w) / h); cx0 = (cw - crw) / 2; }
            else if (lhs < rhs) { crh = (uint32_t)(((uint64_t)cw * h) / w); cy0 = (ch - crh) / 2; }
            if (crw < 1) crw = 1;
            if (crh < 1) crh = 1;
            for (uint32_t py = 0; py < h; py++)
            {
                uint32_t sy = cy0 + (uint32_t)(((uint64_t)py * crh) / h);
                if (sy >= ch) sy = ch - 1;
                for (uint32_t px = 0; px < w; px++)
                {
                    uint32_t sx = cx0 + (uint32_t)(((uint64_t)px * crw) / w);
                    if (sx >= cw) sx = cw - 1;
                    graphics_draw_pixel(x + (int32_t)px, y + (int32_t)py, cpx[(size_t)sy * cw + sx]);
                }
            }
            return;
        }
        /* Esnet / Ortala onizleme */
        for (uint32_t py = 0; py < h; py++)
        {
            uint32_t sy = (uint32_t)(((uint64_t)py * ch) / h);
            for (uint32_t px = 0; px < w; px++)
            {
                uint32_t sx = (uint32_t)(((uint64_t)px * cw) / w);
                graphics_draw_pixel(x + (int32_t)px, y + (int32_t)py, cpx[(size_t)sy * cw + sx]);
            }
        }
        return;
    }

    set_draw_thumb(x, y, w, h, set_pending_preset, 0);
}

static void set_draw_personalize_page(int32_t cx, int32_t cy, uint32_t cw)
{
    graphics_draw_string(cx, cy, "Personalization  >  Background", SET_TEXT, 0, 2);
    cy += 30;

    /* Canli onizleme monitoru */
    int32_t pw = 186, ph = 104;
    set_draw_preview_wallpaper(cx, cy, (uint32_t)pw, (uint32_t)ph);
    graphics_draw_rect(cx, cy, (uint32_t)pw, (uint32_t)ph, 0xFF000000U);
    graphics_draw_rect(cx + 1, cy + 1, (uint32_t)pw - 2, (uint32_t)ph - 2, 0xFF55504AU);

    /* Onizleme icinde kucuk koyu pencere */
    graphics_fill_rect(cx + 88, cy + 18, 82, 66, 0xFF2B221DU);
    graphics_draw_rect(cx + 88, cy + 18, 82, 66, 0xFF6B5B4EU);
    graphics_fill_rect(cx + 96, cy + 28, 42, 3, 0xFFEAEAEAU);
    graphics_fill_rect(cx + 96, cy + 36, 62, 2, 0xFFA0A0A0U);
    graphics_fill_rect(cx + 96, cy + 43, 56, 2, 0xFFA0A0A0U);
    graphics_fill_rect(cx + 144, cy + 72, 18, 6, SET_ACCENT);

    /* Onizleme yaninda durum bilgisi + Uygula butonu */
    graphics_draw_string(cx + 204, cy + 6,
                         set_dirty ? "Pending (not applied):" : "Active background:",
                         SET_DIM, 0, 1);
    if (set_pending_solid)
        graphics_draw_string(cx + 204, cy + 22, "Solid color", SET_TEXT, 0, 1);
    else if (set_pending_px != NULL && set_pending_file[0] != '\0')
        graphics_draw_string(cx + 204, cy + 22, set_pending_file, SET_TEXT, 0, 1);
    else
        graphics_draw_string(cx + 204, cy + 22, "Default GOROS wallpaper", SET_TEXT, 0, 1);

    if (set_global_status[0] != '\0')
        graphics_draw_string(cx + 204, cy + 44, set_global_status, SET_ACCENT, 0, 1);

    /* Belirgin Uygula butonu */
    int32_t ax = cx + 204;
    int32_t ay = cy + 70;
    graphics_fill_rect(ax, ay, 130, 30, set_dirty ? 0xFF7B4CCCU : 0xFF4A3C63U);
    graphics_draw_rect(ax, ay, 130, 30, set_dirty ? SET_ACCENT : 0xFF6B5B85U);
    graphics_draw_string(ax + 40, ay + 10, "Apply", 0xFFFFFFFFU, 0, 1);

    cy += ph + 16;

    /* Kart 1: Arka planinizi kisisellestirin + 5 kucuk resim veya 6 duz renk */
    set_draw_card(cx, cy, cw, 118);
    graphics_draw_string(cx + 16, cy + 12, "Personalize your background", SET_TEXT, 0, 1);
    graphics_draw_string(cx + 16, cy + 26,
                         set_pending_solid ? "Pick a solid color and click Apply." : "Choose an image and click Apply.",
                         SET_DIM, 0, 1);

    widgets_draw_button(cx + (int32_t)cw - 122, cy + 12, 106, 26,
                        set_pending_solid ? "Solid color" : "Picture", WIDGET_STATE_NORMAL);

    if (set_pending_solid)
    {
        graphics_draw_string(cx + 16, cy + 46, "Background colors", SET_DIM, 0, 1);
        for (int i = 0; i < 6; i++)
        {
            int32_t sx = cx + 16 + i * 54;
            graphics_fill_rect(sx, cy + 64, 44, 38, set_solid_palette[i]);
            graphics_draw_rect(sx, cy + 64, 44, 38,
                               set_pending_color == set_solid_palette[i] ? SET_ACCENT : 0xFF4A4540U);
            if (set_pending_color == set_solid_palette[i])
                graphics_draw_rect(sx - 1, cy + 63, 46, 40, SET_ACCENT);
        }
    }
    else
    {
        graphics_draw_string(cx + 16, cy + 46, "Recent images", SET_DIM, 0, 1);
        for (int i = 0; i < 5; i++)
            set_draw_thumb(cx + 16 + i * 74, cy + 62, 64, 44, i, (set_pending_px == NULL && set_pending_preset == i));
    }
    cy += 126;

    /* Kart 2: Fotograf secin -> Dosya Gezgini Acici */
    set_draw_card(cx, cy, cw, 44);
    graphics_draw_string(cx + 16, cy + 16, "Choose a photo (PNG / BMP / JPG)", SET_TEXT, 0, 1);
    widgets_draw_button(cx + (int32_t)cw - 146, cy + 9, 130, 26, "Browse photos", WIDGET_STATE_NORMAL);
    cy += 50;

    /* Kart 3: Ekran sigdirma durumu */
    int fit = set_pending_fit;
    if (fit < 0 || fit > 4) fit = 0;
    set_draw_card(cx, cy, cw, 44);
    graphics_draw_string(cx + 16, cy + 16, "Choose a fit for your desktop image", SET_TEXT, 0, 1);
    widgets_draw_button(cx + (int32_t)cw - 122, cy + 9, 106, 26, set_fit_labels[fit], WIDGET_STATE_NORMAL);
    cy += 56;

    /* Alt sag Uygula butonu (ikinci hizli erisim) */
    int32_t bax = cx + (int32_t)cw - 122;
    graphics_fill_rect(bax, cy, 122, 30, set_dirty ? 0xFF7B4CCCU : 0xFF4A3C63U);
    graphics_draw_rect(bax, cy, 122, 30, set_dirty ? SET_ACCENT : 0xFF6B5B85U);
    graphics_draw_string(bax + 36, cy + 10, "Apply", 0xFFFFFFFFU, 0, 1);
}

static void set_draw_other_page(int32_t cx, int32_t cy, uint32_t cw, int page)
{
    graphics_draw_string(cx, cy, set_nav_labels[page], SET_TEXT, 0, 2);
    cy += 34;
    set_draw_card(cx, cy, cw, 110);
    if (page == 1) /* Sistem */
    {
        char buf[96];
        snprintf(buf, sizeof(buf), "GOROS 2.4 x86_64  |  RAM: %llu MB",
                 (unsigned long long)((pmm_get_total_pages() * 4096ULL) / (1024ULL * 1024ULL)));
        graphics_draw_string(cx + 16, cy + 18, buf, SET_TEXT, 0, 1);
        graphics_draw_string(cx + 16, cy + 40, "Audio: Sound Blaster 16 / AC'97  |  Storage: ATA FAT (/C)", SET_DIM, 0, 1);
        widgets_draw_button(cx + 16, cy + 68, 140, 28, "Restart", WIDGET_STATE_NORMAL);
        widgets_draw_button(cx + 168, cy + 68, 120, 28, "Shut Down", WIDGET_STATE_NORMAL);
    }
    else if (page == 2) /* Ag */
    {
        graphics_draw_string(cx + 16, cy + 20, "Ethernet Connection (RTL8139 / E1000)", SET_TEXT, 0, 1);
        graphics_draw_string(cx + 16, cy + 44, "Status: Managed from system tray", SET_DIM, 0, 1);
    }
    else
    {
        graphics_draw_string(cx + 16, cy + 22, "This category is ready. Open Personalization", SET_TEXT, 0, 1);
        graphics_draw_string(cx + 16, cy + 44, "to choose a desktop background and click Apply.", SET_DIM, 0, 1);
    }
}

static void settings_draw(gui_window_t* window)
{
    set_state_t* st = (set_state_t*)window->user_data;
    if (st == NULL) return;
    if (!set_pending_init) set_sync_pending_from_desktop();

    int32_t ox = window->x;
    int32_t oy = window->y + GUI_TITLEBAR_HEIGHT;
    uint32_t w = window->width;
    uint32_t h = window->height - GUI_TITLEBAR_HEIGHT;

    graphics_fill_rect(ox, oy, w, h, SET_BG);

    /* Sol koyu kenar cubugu */
    graphics_fill_rect(ox, oy, SET_SIDEBAR_W, h, SET_SIDEBAR_BG);
    graphics_draw_line(ox + SET_SIDEBAR_W, oy, ox + SET_SIDEBAR_W, oy + (int32_t)h, 0xFF2D2926U);

    /* Kullanici profili */
    graphics_fill_rect(ox + 16, oy + 16, 30, 30, 0xFF3E3A36U);
    graphics_draw_rect(ox + 16, oy + 16, 30, 30, 0xFF6B655FU);
    graphics_draw_string(ox + 26, oy + 25, "G", SET_TEXT, 0, 1);
    graphics_draw_string(ox + 54, oy + 18, "GOROS USER", SET_TEXT, 0, 1);
    graphics_draw_string(ox + 54, oy + 32, "Local Account", SET_DIM, 0, 1);

    /* Ust orta arama kutusu */
    if (w > 480)
    {
        int32_t sx = ox + SET_SIDEBAR_W + (int32_t)((w - SET_SIDEBAR_W) / 2) - 100;
        graphics_fill_rect(sx, oy + 10, 200, 24, 0xFF2C2825U);
        graphics_draw_rect(sx, oy + 10, 200, 24, 0xFF423D39U);
        graphics_draw_string(sx + 10, oy + 18,
                             st->search[0] ? st->search : "Find a setting",
                             st->search[0] ? SET_TEXT : SET_DIM, 0, 1);
    }

    /* Sol kategori listesi */
    int32_t ny = oy + 62;
    for (int i = 0; i < SET_NAV_COUNT; i++)
    {
        int active = (st->page == i);
        if (active)
        {
            graphics_fill_rect(ox + 8, ny, SET_SIDEBAR_W - 16, 30, 0xFF2E2A27U);
            graphics_fill_rect(ox + 8, ny + 7, 3, 16, SET_ACCENT);
        }
        graphics_draw_string(ox + 20, ny + 10, set_nav_labels[i],
                             active ? SET_TEXT : SET_DIM, 0, 1);
        ny += 34;
    }

    /* Sag icerik */
    int32_t cx = ox + SET_SIDEBAR_W + 24;
    int32_t cy = oy + 46;
    uint32_t cw = (w > SET_SIDEBAR_W + 48) ? (w - SET_SIDEBAR_W - 48) : 340;
    if (st->page == 3)
        set_draw_personalize_page(cx, cy, cw);
    else
        set_draw_other_page(cx, cy, cw, st->page);
}

static void settings_mouse(gui_window_t* window, int32_t x, int32_t y, uint8_t buttons)
{
    if ((buttons & MOUSE_BUTTON_LEFT) == 0) return;
    set_state_t* st = (set_state_t*)window->user_data;
    if (st == NULL) return;
    if (!set_pending_init) set_sync_pending_from_desktop();

    /* Sol menu tiklamasi */
    if (x < SET_SIDEBAR_W && y >= 62)
    {
        int idx = (y - 62) / 34;
        if (idx >= 0 && idx < SET_NAV_COUNT)
        {
            st->page = idx;
            compositor_invalidate();
        }
        return;
    }

    int32_t cx = SET_SIDEBAR_W + 24;
    uint32_t cw = (window->width > SET_SIDEBAR_W + 48) ? (window->width - SET_SIDEBAR_W - 48) : 340;
    int32_t cy = 46;

    if (st->page == 3)
    {
        int32_t py = cy + 30;
        /* Ust Uygula butonu */
        if (widgets_point_in_rect(x, y, cx + 204, py + 70, 130, 30))
        {
            settings_apply_pending();
            return;
        }

        int32_t c1y = py + 104 + 16; /* Kart 1 Y */
        /* Resim / Duz renk degistir */
        if (widgets_point_in_rect(x, y, cx + (int32_t)cw - 122, c1y + 12, 106, 26))
        {
            set_pending_solid = !set_pending_solid;
            set_dirty = 1;
            set_global_status[0] = '\0';
            compositor_invalidate();
            return;
        }
        if (set_pending_solid)
        {
            for (int i = 0; i < 6; i++)
            {
                if (widgets_point_in_rect(x, y, cx + 16 + i * 54, c1y + 64, 44, 38))
                {
                    set_pending_color = set_solid_palette[i];
                    set_dirty = 1;
                    strncpy(set_global_status, "Color selected - Click Apply", sizeof(set_global_status) - 1);
                    compositor_invalidate();
                    return;
                }
            }
        }
        else
        {
            /* 5 kucuk duvar kagidi */
            for (int i = 0; i < 5; i++)
            {
                if (widgets_point_in_rect(x, y, cx + 16 + i * 74, c1y + 62, 64, 44))
                {
                    set_clear_pending_px();
                    set_pending_preset = i;
                    set_pending_file[0] = '\0';
                    set_dirty = 1;
                    strncpy(set_global_status, "Theme selected - Click Apply", sizeof(set_global_status) - 1);
                    compositor_invalidate();
                    return;
                }
            }
        }
        int32_t c2y = c1y + 126;
        /* Fotograflara gozat -> Dosya Gezgini secici (sag altta Ac) */
        if (widgets_point_in_rect(x, y, cx + (int32_t)cw - 146, c2y + 9, 130, 26))
        {
            explorer_open_file_picker("Choose Background Photo", "/C", settings_on_wallpaper_picked);
            return;
        }
        int32_t c3y = c2y + 50;
        /* Ekran sigdirma */
        if (widgets_point_in_rect(x, y, cx + (int32_t)cw - 122, c3y + 9, 106, 26))
        {
            set_pending_fit = (set_pending_fit + 1) % 5;
            set_dirty = 1;
            compositor_invalidate();
            return;
        }
        /* Alt sag Uygula butonu */
        int32_t bay = c3y + 56;
        if (widgets_point_in_rect(x, y, cx + (int32_t)cw - 122, bay, 122, 30))
        {
            settings_apply_pending();
            return;
        }
    }
    else if (st->page == 1)
    {
        if (widgets_point_in_rect(x, y, cx + 16, cy + 34 + 68, 140, 28))
            power_reboot();
        else if (widgets_point_in_rect(x, y, cx + 168, cy + 34 + 68, 120, 28))
            power_shutdown();
    }
}

static void settings_close(gui_window_t* window)
{
    kfree(window->user_data);
    window->user_data = NULL;
}

gui_window_t* settings_open(void)
{
    set_state_t* st = (set_state_t*)kcalloc(1, sizeof(*st));
    if (st == NULL) return NULL;
    st->page = 3; /* Kisisellestirme > Arka Plan */
    set_sync_pending_from_desktop();

    gui_window_t* window = window_create("Settings", 100, 60, 780, 490, settings_draw);
    if (window == NULL)
    {
        kfree(st);
        return NULL;
    }
    window->background = SET_BG;
    window->user_data = st;
    window->on_mouse = settings_mouse;
    window->on_close = settings_close;
    return window;
}
