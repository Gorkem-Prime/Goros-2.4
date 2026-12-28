#include "kernel.h"
#include "net.h"
#include "wifi.h"
#include "pe64.h"

/* Windows 7 esintili baslat dugmesi, acik uygulamalar ve sistem tepsisi. */

#define TASKBAR_START_WIDTH  64
#define TASKBAR_BUTTON_WIDTH 132
#define TASKBAR_BUTTON_GAP   5
#define START_MENU_WIDTH     392
#define START_MENU_HEIGHT    324
#define NET_POPUP_W          280
#define NET_POPUP_H          250

static int start_menu_open = 0;
static char start_search[32] = "";
static int start_search_selected = 0;
static int volume_popup_open = 0;
static int hidden_popup_open = 0;
static int clock_popup_open = 0;
static int network_popup_open = 0;
static int net_connected = 0;
static char net_status_msg[48] = "";
static uint8_t volume_last_nonzero = 75;
static uint64_t last_clock_poll = 0;
static char taskbar_clock_text[6] = "--:--";
static char taskbar_date_text[12] = "--.--.----";

static void taskbar_network_connect_selected(void)
{
    const net_device_t* dev = net_get_device();
    if (dev == NULL || !dev->present)
    {
        net_connected = 0;
        strncpy(net_status_msg, "No Ethernet adapter.", sizeof(net_status_msg) - 1);
        return;
    }
    net_set_link_up(1);
    net_connected = net_is_link_up();
    strncpy(net_status_msg, net_connected ? "Ethernet connected." : "Connection failed.", sizeof(net_status_msg) - 1);
}

typedef struct
{
    uint8_t hour, minute, second, day, month;
    uint16_t year;
} taskbar_rtc_time_t;

static uint8_t taskbar_bcd_to_bin(uint8_t value)
{
    return (uint8_t)((value & 0x0FU) + ((value >> 4) * 10U));
}

static uint8_t taskbar_cmos_read(uint8_t reg)
{
    outb(0x70, (uint8_t)(reg & 0x7FU));
    io_wait();
    return inb(0x71);
}

static int taskbar_read_rtc(taskbar_rtc_time_t* out)
{
    if (out == NULL)
        return 0;

    uint8_t status_a = 0;
    for (uint32_t wait = 0; wait < 100000; wait++)
    {
        status_a = taskbar_cmos_read(0x0A);
        if ((status_a & 0x80U) == 0)
            break;
    }
    if (status_a & 0x80U)
        return 0;

    uint8_t status_b = taskbar_cmos_read(0x0B);
    uint8_t second = taskbar_cmos_read(0x00);
    uint8_t minute = taskbar_cmos_read(0x02);
    uint8_t hour = taskbar_cmos_read(0x04);
    uint8_t day = taskbar_cmos_read(0x07);
    uint8_t month = taskbar_cmos_read(0x08);
    uint8_t year = taskbar_cmos_read(0x09);
    uint8_t century = taskbar_cmos_read(0x32);
    uint8_t second_again = taskbar_cmos_read(0x00);
    if (second != second_again)
        return 0;

    int binary = (status_b & 0x04U) != 0;
    int hour_24 = (status_b & 0x02U) != 0;
    int pm = (hour & 0x80U) != 0;
    hour &= 0x7FU;

    if (!binary)
    {
        second = taskbar_bcd_to_bin(second);
        minute = taskbar_bcd_to_bin(minute);
        hour = taskbar_bcd_to_bin(hour);
        day = taskbar_bcd_to_bin(day);
        month = taskbar_bcd_to_bin(month);
        year = taskbar_bcd_to_bin(year);
        century = taskbar_bcd_to_bin(century);
    }

    if (!hour_24)
        hour = (uint8_t)((hour % 12U) + (pm ? 12U : 0U));

    uint16_t full_year = (century >= 19 && century <= 99)
                             ? (uint16_t)(century * 100U + year)
                             : (uint16_t)(2000U + year);
    if (hour > 23 || minute > 59 || second > 59 || day == 0 || day > 31 ||
        month == 0 || month > 12)
        return 0;

    out->hour = hour;
    out->minute = minute;
    out->second = second;
    out->day = day;
    out->month = month;
    out->year = full_year;
    return 1;
}

static void taskbar_update_clock_text(void)
{
    taskbar_rtc_time_t now;
    if (!taskbar_read_rtc(&now))
    {
        strcpy(taskbar_clock_text, "--:--");
        strcpy(taskbar_date_text, "--.--.----");
        return;
    }
    snprintf(taskbar_clock_text, sizeof(taskbar_clock_text), "%02u:%02u",
             now.hour, now.minute);
    snprintf(taskbar_date_text, sizeof(taskbar_date_text), "%02u.%02u.%04u",
             now.day, now.month, now.year);
}

static void taskbar_draw_start_orb(int32_t cx, int32_t cy)
{
    /* Windows dortlu logosu yerine GOROS'un kendi G amblemi. */
    for (int32_t y = -20; y <= 20; y++)
    {
        for (int32_t x = -20; x <= 20; x++)
        {
            int32_t d = x * x + y * y;
            if (d > 400)
                continue;

            uint32_t color;
            if (d > 17 * 17)
                color = 0xFFBDEBFF;
            else if (d > 13 * 13)
                color = 0xFF399BD6;
            else if (d > 8 * 8)
                color = 0xFF155E9A;
            else
                color = 0xFF0D4776;

            graphics_draw_pixel(cx + x, cy + y, color);
        }
    }

    graphics_draw_string(cx - 8, cy - 12, "G", 0xFFFFFFFF, 0, 3);
    graphics_draw_line(cx - 13, cy + 17, cx + 13, cy + 17, 0xFFBFEAFF);
}
static void taskbar_copy_label(char* out, size_t out_size,
                               const char* text, uint32_t width)
{
    if (out_size == 0)
        return;

    size_t max_chars = (width > 18) ? (width - 18) / 6 : 0;
    if (max_chars >= out_size)
        max_chars = out_size - 1;

    size_t i = 0;
    if (text != NULL)
    {
        for (; i < max_chars && text[i] != '\0'; i++)
            out[i] = text[i];
    }
    out[i] = '\0';
}

static void taskbar_draw_speaker(int32_t x, int32_t y, uint8_t volume)
{
    uint32_t color = 0xFFEAF6FF;
    graphics_fill_rect(x, y + 7, 4, 8, color);
    graphics_fill_rect(x + 4, y + 4, 5, 14, color);
    if (volume == 0)
    {
        graphics_draw_line(x + 12, y + 5, x + 20, y + 17, 0xFFFFB4A8);
        graphics_draw_line(x + 20, y + 5, x + 12, y + 17, 0xFFFFB4A8);
    }
    else
    {
        graphics_draw_line(x + 12, y + 6, x + 16, y + 9, color);
        graphics_draw_line(x + 16, y + 9, x + 16, y + 13, color);
        graphics_draw_line(x + 16, y + 13, x + 12, y + 16, color);
        if (volume > 45)
        {
            graphics_draw_line(x + 18, y + 3, x + 23, y + 11, color);
            graphics_draw_line(x + 23, y + 11, x + 18, y + 19, color);
        }
    }
}

static int32_t taskbar_volume_popup_x(void)
{
    return (int32_t)graphics_width() - 250;
}

static int32_t taskbar_volume_popup_y(void)
{
    return (int32_t)graphics_height() - GUI_TASKBAR_HEIGHT - 116;
}

#define TRAY_ITEM_MAX    24
#define TRAY_POPUP_W     268
#define TRAY_ROW_H       30
#define TRAY_HEADER_H    28

typedef enum
{
    TRAY_ITEM_WINDOW = 0,
    TRAY_ITEM_PROCESS,
    TRAY_ITEM_NET,
    TRAY_ITEM_AUDIO,
    TRAY_ITEM_USB
} taskbar_tray_kind_t;

typedef struct
{
    taskbar_tray_kind_t kind;
    char title[36];
    char detail[24];
    uint32_t accent;
    uint32_t ref_id;   /* window index or PID or USB count */
    int active;
} taskbar_tray_item_t;

static int taskbar_collect_running_items(taskbar_tray_item_t* out, int max_out)
{
    int count = 0;

    /* 1. Acik gercek GUI pencereleri */
    for (uint32_t i = 0; i < GUI_MAX_WINDOWS && count < max_out; i++)
    {
        gui_window_t* w = window_get_by_index(i);
        if (w == NULL || !w->visible)
            continue;
        taskbar_tray_item_t* it = &out[count++];
        memset(it, 0, sizeof(*it));
        it->kind = TRAY_ITEM_WINDOW;
        it->ref_id = i;
        it->active = (w->focused && !w->minimized) ? 1 : 0;
        it->accent = it->active ? 0xFF60CDFFU : 0xFF93C5FDU;
        strncpy(it->title, (w->title[0] != '\0') ? w->title : "Window", sizeof(it->title) - 1);
        if (w->minimized)
            strncpy(it->detail, "Minimized", sizeof(it->detail) - 1);
        else if (w->focused)
            strncpy(it->detail, "Active", sizeof(it->detail) - 1);
        else
            strncpy(it->detail, "Running", sizeof(it->detail) - 1);
    }

    /* 2. Gercek calisan cekirdek surecleri */
    for (uint32_t i = 0; i < PROCESS_MAX && count < max_out; i++)
    {
        process_t* p = process_get_by_index(i);
        if (p == NULL || p->state == PROCESS_STATE_UNUSED)
            continue;
        taskbar_tray_item_t* it = &out[count++];
        memset(it, 0, sizeof(*it));
        it->kind = TRAY_ITEM_PROCESS;
        it->ref_id = p->pid;
        it->active = (p->state == PROCESS_STATE_RUNNING) ? 1 : 0;
        it->accent = (p->state == PROCESS_STATE_ZOMBIE) ? 0xFFE57373U : 0xFF4ADE80U;
        strncpy(it->title, (p->name[0] != '\0') ? p->name : "process", sizeof(it->title) - 1);
        snprintf(it->detail, sizeof(it->detail), "PID %u", p->pid);
    }

    /* 3. Gercek donanim / sistem tepsi ogeleri */
    const net_device_t* nd = net_get_device();
    if (nd != NULL && nd->present && count < max_out)
    {
        int link_up = net_is_link_up();
        taskbar_tray_item_t* it = &out[count++];
        memset(it, 0, sizeof(*it));
        it->kind = TRAY_ITEM_NET;
        it->active = link_up;
        it->accent = link_up ? 0xFF34D399U : 0xFFFBBF24U;
        strncpy(it->title, nd->name ? nd->name : "Ethernet", sizeof(it->title) - 1);
        strncpy(it->detail, link_up ? "Connected" : "Offline", sizeof(it->detail) - 1);
    }

    if (count < max_out)
    {
        uint8_t vol = audio_get_volume();
        taskbar_tray_item_t* it = &out[count++];
        memset(it, 0, sizeof(*it));
        it->kind = TRAY_ITEM_AUDIO;
        it->active = (vol > 0) ? 1 : 0;
        it->accent = (vol > 0) ? 0xFFFF9F43U : 0xFF94A3B8U;
        strncpy(it->title, "Audio (SB16)", sizeof(it->title) - 1);
        if (vol == 0)
            strncpy(it->detail, "Muted", sizeof(it->detail) - 1);
        else
            snprintf(it->detail, sizeof(it->detail), "Vol %u%%", (unsigned)vol);
    }

    {
        extern const void* uhci_get_info(void);
        extern const void* xhci_get_info(void);
        typedef struct
        {
            int type;
            const char* name;
            int present;
            uint32_t base_addr;
            uint64_t mmio_base;
            uint8_t irq;
            uint8_t port_count;
            uint8_t connected_ports;
        } tb_usb_chk_t;
        const tb_usb_chk_t* u = (const tb_usb_chk_t*)uhci_get_info();
        const tb_usb_chk_t* x = (const tb_usb_chk_t*)xhci_get_info();
        uint32_t usb_cnt = 0;
        if (u != NULL && u->present) usb_cnt += u->connected_ports;
        if (x != NULL && x->present) usb_cnt += x->connected_ports;
        if (usb_cnt > 0 && count < max_out)
        {
            taskbar_tray_item_t* it = &out[count++];
            memset(it, 0, sizeof(*it));
            it->kind = TRAY_ITEM_USB;
            it->ref_id = usb_cnt;
            it->active = 1;
            it->accent = 0xFFA78BFAU;
            strncpy(it->title, "USB Devices", sizeof(it->title) - 1);
            snprintf(it->detail, sizeof(it->detail), "%u connected", usb_cnt);
        }
    }

    return count;
}

static int32_t taskbar_hidden_popup_h(int item_count)
{
    int visible = (item_count > 0) ? item_count : 1;
    if (visible > 10) visible = 10;
    return TRAY_HEADER_H + visible * TRAY_ROW_H + 10;
}

static int32_t taskbar_hidden_popup_x(void)
{
    int32_t x = (int32_t)graphics_width() - 216 - TRAY_POPUP_W / 2 + 14;
    if (x + TRAY_POPUP_W > (int32_t)graphics_width() - 8)
        x = (int32_t)graphics_width() - TRAY_POPUP_W - 8;
    if (x < 8) x = 8;
    return x;
}

static int32_t taskbar_hidden_popup_y(int item_count)
{
    int32_t h = taskbar_hidden_popup_h(item_count);
    int32_t y = (int32_t)graphics_height() - GUI_TASKBAR_HEIGHT - h - 6;
    if (y < 8) y = 8;
    return y;
}

static int32_t taskbar_clock_popup_x(void)
{
    return (int32_t)graphics_width() - 224;
}

static int32_t taskbar_clock_popup_y(void)
{
    return (int32_t)graphics_height() - GUI_TASKBAR_HEIGHT - 96;
}

static int32_t taskbar_network_popup_x(void)
{
    return (int32_t)graphics_width() - NET_POPUP_W - 14;
}

static int32_t taskbar_network_popup_y(void)
{
    return (int32_t)graphics_height() - GUI_TASKBAR_HEIGHT - NET_POPUP_H - 8;
}

static void taskbar_draw_ethernet_icon(int32_t x, int32_t y)
{
    uint32_t col = net_connected ? 0xFFFFFFFFU : 0xFFB8C4CEU;
    /* Monitor */
    graphics_draw_rect(x, y + 1, 13, 10, col);
    graphics_fill_rect(x + 5, y + 11, 3, 2, col);
    graphics_fill_rect(x + 3, y + 13, 7, 1, col);
    /* Kablo / jak */
    graphics_draw_rect(x + 14, y + 1, 4, 6, col);
    graphics_draw_line(x + 16, y + 7, x + 16, y + 14, col);
    if (!net_connected)
    {
        graphics_draw_line(x + 2, y + 3, x + 10, y + 9, 0xFFE57373U);
    }
}

static void taskbar_draw_battery_icon(int32_t x, int32_t y)
{
    /* Dis cerceve */
    graphics_draw_rect(x, y + 2, 20, 11, 0xFFEAF2F8U);
    graphics_fill_rect(x + 20, y + 5, 2, 5, 0xFFEAF2F8U);
    /* Yesil doluluk */
    graphics_fill_rect(x + 2, y + 4, 15, 7, 0xFF9BE7A8U);
    /* Beyaz simsek (sarj oluyor) */
    graphics_draw_line(x + 11, y + 1, x + 8, y + 7, 0xFFFFFFFFU);
    graphics_draw_line(x + 8, y + 7, x + 12, y + 7, 0xFFFFFFFFU);
    graphics_draw_line(x + 12, y + 7, x + 9, y + 13, 0xFFFFFFFFU);
}

static void taskbar_draw_tray(int32_t right, int32_t top)
{
    int32_t cy = top + GUI_TASKBAR_HEIGHT / 2;

    /* Gizli simgeler oku (^ / v) */
    int32_t chev_x = right - 216;
    if (hidden_popup_open)
    {
        graphics_fill_rect(chev_x + 1, top + 6, 26, GUI_TASKBAR_HEIGHT - 12, 0xFF3A3632U);
        graphics_draw_rect(chev_x + 1, top + 6, 26, GUI_TASKBAR_HEIGHT - 12, 0xFF524D47U);
        graphics_draw_line(chev_x + 9, cy - 2, chev_x + 14, cy + 3, 0xFFFFFFFFU);
        graphics_draw_line(chev_x + 14, cy + 3, chev_x + 19, cy - 2, 0xFFFFFFFFU);
    }
    else
    {
        graphics_draw_line(chev_x + 9, cy + 2, chev_x + 14, cy - 3, 0xFFEAF6FFU);
        graphics_draw_line(chev_x + 14, cy - 3, chev_x + 19, cy + 2, 0xFFEAF6FFU);
    }

    /* Ag / Ethernet simgesi */
    taskbar_draw_ethernet_icon(right - 182, cy - 7);

    /* Ses simgesi */
    taskbar_draw_speaker(right - 154, cy - 11, audio_get_volume());

    /* Pil / sarj simgesi */
    taskbar_draw_battery_icon(right - 124, cy - 7);

    /* Iki satirli saat + tarih (Windows 11 gibi: 22:58 / 25.12.2026) */
    graphics_draw_string(right - 52, top + 10, taskbar_clock_text, 0xFFFFFFFFU, 0, 1);
    graphics_draw_string(right - 82, top + 26, taskbar_date_text,  0xFFEAEAEAU, 0, 1);
}

static void taskbar_draw_hidden_icon_tile(int32_t x, int32_t y, int idx)
{
    graphics_fill_rect(x, y, 38, 34, 0xFF2E2E2EU);
    graphics_draw_rect(x, y, 38, 34, 0xFF3E3E3EU);
    int32_t ix = x + 11;
    int32_t iy = y + 9;
    switch (idx)
    {
        case 0: /* C: Diski / USB */
            graphics_draw_rect(ix + 3, iy + 4, 10, 11, 0xFFFFFFFFU);
            graphics_draw_rect(ix + 5, iy, 6, 4, 0xFFFFFFFFU);
            graphics_draw_line(ix + 10, iy + 11, ix + 13, iy + 14, 0xFF4ADE80U);
            graphics_draw_line(ix + 13, iy + 14, ix + 16, iy + 9, 0xFF4ADE80U);
            break;
        case 1: /* Ses */
            graphics_fill_rect(ix + 2, iy + 5, 4, 6, 0xFFD9643AU);
            graphics_fill_rect(ix + 6, iy + 2, 4, 12, 0xFFFF9F43U);
            graphics_draw_line(ix + 12, iy + 4, ix + 14, iy + 8, 0xFFFFFFFFU);
            graphics_draw_line(ix + 14, iy + 8, ix + 12, iy + 12, 0xFFFFFFFFU);
            break;
        case 2: /* Guvenlik Kalkani + Uyari */
            graphics_fill_rect(ix + 2, iy + 2, 11, 10, 0xFF2EA8F2U);
            graphics_fill_rect(ix + 4, iy + 12, 7, 3, 0xFF1F78B4U);
            graphics_fill_rect(ix + 10, iy + 8, 7, 7, 0xFFF5B014U);
            graphics_fill_rect(ix + 13, iy + 10, 1, 3, 0xFF000000U);
            break;
        case 3: /* Ag / Globe */
            graphics_draw_rect(ix + 1, iy + 1, 14, 14, 0xFF60CDFFU);
            graphics_draw_line(ix + 1, iy + 8, ix + 15, iy + 8, 0xFF60CDFFU);
            graphics_draw_line(ix + 8, iy + 1, ix + 8, iy + 15, 0xFF60CDFFU);
            break;
        case 4: /* Gorev Yoneticisi */
            graphics_fill_rect(ix, iy + 1, 16, 13, 0xFF132A2EU);
            graphics_draw_rect(ix, iy + 1, 16, 13, 0xFF4ADE80U);
            graphics_draw_line(ix + 2, iy + 8, ix + 5, iy + 8, 0xFF4ADE80U);
            graphics_draw_line(ix + 5, iy + 8, ix + 7, iy + 3, 0xFF4ADE80U);
            graphics_draw_line(ix + 7, iy + 3, ix + 10, iy + 11, 0xFF4ADE80U);
            graphics_draw_line(ix + 10, iy + 11, ix + 14, iy + 7, 0xFF4ADE80U);
            break;
        case 5: /* Denetim Masasi */
            graphics_fill_rect(ix + 1, iy + 2, 14, 12, 0xFF2B6594U);
            graphics_fill_rect(ix + 3, iy + 5, 10, 2, 0xFFFFFFFFU);
            graphics_fill_rect(ix + 3, iy + 10, 10, 2, 0xFFFFFFFFU);
            graphics_fill_rect(ix + 5, iy + 4, 3, 4, 0xFFFFD166U);
            graphics_fill_rect(ix + 9, iy + 9, 3, 4, 0xFFFFD166U);
            break;
        case 6: /* Not Defteri */
            graphics_fill_rect(ix + 2, iy, 12, 15, 0xFF3DA5D9U);
            graphics_draw_rect(ix + 2, iy, 12, 15, 0xFFA6E1FFU);
            graphics_fill_rect(ix + 4, iy + 4, 8, 1, 0xFFFFFFFFU);
            graphics_fill_rect(ix + 4, iy + 8, 8, 1, 0xFFFFFFFFU);
            graphics_fill_rect(ix + 4, iy + 12, 5, 1, 0xFFFFFFFFU);
            break;
        case 7: /* Terminal */
            graphics_fill_rect(ix, iy + 1, 16, 13, 0xFF000000U);
            graphics_draw_rect(ix, iy + 1, 16, 13, 0xFF707070U);
            graphics_draw_line(ix + 3, iy + 5, ix + 6, iy + 7, 0xFFFFFFFFU);
            graphics_draw_line(ix + 6, iy + 7, ix + 3, iy + 9, 0xFFFFFFFFU);
            graphics_fill_rect(ix + 8, iy + 10, 5, 1, 0xFFFFFFFFU);
            break;
        default: break;
    }
}

static void taskbar_draw_popups(void)
{
    const goros_theme_t* theme = theme_get();
    int32_t screen_w = (int32_t)graphics_width();
    int32_t bar_y = (int32_t)graphics_height() - GUI_TASKBAR_HEIGHT;

    if (volume_popup_open)
    {
        int32_t x = taskbar_volume_popup_x();
        int32_t y = taskbar_volume_popup_y();
        graphics_fill_rect(x + 5, y + 5, 236, 104, theme->shadow);
        graphics_fill_rect(x, y, 236, 104, 0xFF242424U);
        graphics_draw_rect(x, y, 236, 104, 0xFF424242U);
        graphics_draw_string(x + 14, y + 12, "Speaker / Volume", 0xFFF0F0F0U, 0, 1);
        graphics_draw_string(x + 14, y + 34, audio_get_volume() == 0 ? "Mute" : "Sound",
                             0xFFBFBFBFU, 0, 1);
        graphics_fill_rect(x + 18, y + 60, 194, 5, 0xFF555555U);
        uint32_t filled = (uint32_t)audio_get_volume() * 194U / 100U;
        graphics_fill_rect(x + 18, y + 60, filled, 5, 0xFF60CDFFU);
        int32_t knob = x + 18 + (int32_t)filled;
        graphics_fill_rect(knob - 4, y + 55, 8, 15, 0xFF60CDFFU);
        graphics_draw_rect(knob - 4, y + 55, 8, 15, 0xFFFFFFFFU);
        graphics_draw_string(x + 18, y + 80, "0", 0xFFA0A0A0U, 0, 1);
        graphics_draw_string(x + 186, y + 80, "100", 0xFFA0A0A0U, 0, 1);
        graphics_draw_string(x + 70, y + 80, "Click: mute / unmute", 0xFFA0A0A0U, 0, 1);
    }
    else if (hidden_popup_open)
    {
        taskbar_tray_item_t items[TRAY_ITEM_MAX];
        int count = taskbar_collect_running_items(items, TRAY_ITEM_MAX);
        int visible = (count > 10) ? 10 : count;
        int32_t pw = TRAY_POPUP_W;
        int32_t ph = taskbar_hidden_popup_h(count);
        int32_t x = taskbar_hidden_popup_x();
        int32_t y = taskbar_hidden_popup_y(count);

        graphics_fill_rect(x + 4, y + 4, (uint32_t)pw, (uint32_t)ph, 0x66000000U);
        graphics_fill_rect(x, y, (uint32_t)pw, (uint32_t)ph, 0xFF202020U);
        graphics_draw_rect(x, y, (uint32_t)pw, (uint32_t)ph, 0xFF454545U);

        char hdr[48];
        snprintf(hdr, sizeof(hdr), "Running (%d)", count);
        graphics_fill_rect(x + 1, y + 1, (uint32_t)(pw - 2), TRAY_HEADER_H - 2, 0xFF2A2A2AU);
        graphics_draw_line(x + 1, y + TRAY_HEADER_H - 1, x + pw - 2, y + TRAY_HEADER_H - 1, 0xFF3E3E3EU);
        graphics_draw_string(x + 12, y + 9, hdr, 0xFFF3F4F6U, 0, 1);
        graphics_draw_string(x + pw - 62, y + 9, "TaskMgr", 0xFF60CDFFU, 0, 1);

        if (count == 0)
        {
            graphics_draw_string(x + 14, y + TRAY_HEADER_H + 12, "No active items.", 0xFF9CA3AFU, 0, 1);
        }
        else
        {
            for (int i = 0; i < visible; i++)
            {
                int32_t ry = y + TRAY_HEADER_H + 4 + i * TRAY_ROW_H;
                uint32_t row_bg = items[i].active ? 0xFF2D333BU : 0xFF252525U;
                graphics_fill_rect(x + 6, ry, (uint32_t)(pw - 12), TRAY_ROW_H - 3, row_bg);
                graphics_draw_rect(x + 6, ry, (uint32_t)(pw - 12), TRAY_ROW_H - 3, 0xFF383838U);

                graphics_fill_rect(x + 13, ry + 9, 10, 10, items[i].accent);

                char label[24];
                taskbar_copy_label(label, sizeof(label), items[i].title, 132);
                graphics_draw_string(x + 30, ry + 9, label, 0xFFF9FAFBU, 0, 1);

                int32_t dx = x + pw - (items[i].kind == TRAY_ITEM_WINDOW ? 98 : 74);
                graphics_draw_string(dx, ry + 9, items[i].detail,
                                     items[i].active ? 0xFF86EFACU : 0xFF9CA3AFU, 0, 1);

                if (items[i].kind == TRAY_ITEM_WINDOW)
                {
                    graphics_fill_rect(x + pw - 26, ry + 5, 16, 16, 0xFF3F2A2AU);
                    graphics_draw_rect(x + pw - 26, ry + 5, 16, 16, 0xFF6B3F3FU);
                    graphics_draw_string(x + pw - 21, ry + 9, "x", 0xFFFCA5A5U, 0, 1);
                }
            }
        }
    }
    else if (clock_popup_open)
    {
        int32_t x = taskbar_clock_popup_x();
        int32_t y = taskbar_clock_popup_y();
        graphics_fill_rect(x + 5, y + 5, 210, 82, theme->shadow);
        graphics_fill_rect(x, y, 210, 82, 0xFFF1F6FB);
        graphics_draw_rect(x, y, 210, 82, 0xFF6D91AE);
        graphics_draw_string(x + 14, y + 14, taskbar_clock_text, 0xFF284A66, 0, 2);
        graphics_draw_string(x + 14, y + 48, taskbar_date_text, 0xFF4A667D, 0, 1);
        graphics_draw_string(x + 14, y + 65, "RTC system clock", 0xFF8294A4, 0, 1);
    }
    else if (network_popup_open)
    {
        int32_t x = taskbar_network_popup_x();
        int32_t y = taskbar_network_popup_y();
        const net_device_t* dev = net_get_device();
        int has_nic = (dev != NULL && dev->present);
        int link_up = (has_nic && net_is_link_up());
        net_connected = link_up;

        graphics_fill_rect(x + 5, y + 5, NET_POPUP_W, NET_POPUP_H, theme->shadow);
        graphics_fill_rect(x, y, NET_POPUP_W, NET_POPUP_H, 0xFFF1F6FB);
        graphics_draw_rect(x, y, NET_POPUP_W, NET_POPUP_H, 0xFF6D91AE);

        /* Baslik ve gercek baglanti durumu */
        if (link_up)
        {
            char ip_label[40];
            snprintf(ip_label, sizeof(ip_label), "Connected (%u.%u.%u.%u)",
                     dev->ip & 0xFFU, (dev->ip >> 8) & 0xFFU,
                     (dev->ip >> 16) & 0xFFU, (dev->ip >> 24) & 0xFFU);
            graphics_draw_string(x + 12, y + 13, ip_label, 0xFF1F6E43, 0, 1);
            widgets_draw_button(x + 168, y + 10, 98, 22, "Disconnect", WIDGET_STATE_NORMAL);
        }
        else
        {
            graphics_draw_string(x + 12, y + 13, "No internet connection", 0xFF8B3A3A, 0, 1);
        }

        graphics_draw_line(x + 10, y + 38, x + NET_POPUP_W - 10, y + 38, 0xFFCAD8E3);
        graphics_draw_string(x + 12, y + 46, "Network Connections", 0xFF4A667D, 0, 1);

        if (has_nic)
        {
            uint32_t row_bg = link_up ? 0xFFDFF4E8 : 0xFFFFFFFF;
            graphics_fill_rect(x + 10, y + 64, NET_POPUP_W - 20, 44, row_bg);
            graphics_draw_rect(x + 10, y + 64, NET_POPUP_W - 20, 44,
                               link_up ? 0xFF3A8F5E : 0xFFCBD9E4);
            graphics_draw_string(x + 16, y + 74, "Ethernet", 0xFF1F384C, 0, 1);
            graphics_draw_string(x + 16, y + 90,
                                 dev->name ? dev->name : "Network Adapter",
                                 0xFF5D768A, 0, 1);
            graphics_draw_string(x + NET_POPUP_W - 86, y + 80,
                                 link_up ? "Connected" : "Disconnected",
                                 link_up ? 0xFF1F6E43 : 0xFF8B3A3A, 0, 1);
        }
        else
        {
            graphics_fill_rect(x + 10, y + 64, NET_POPUP_W - 20, 44, 0xFFFFFFFF);
            graphics_draw_rect(x + 10, y + 64, NET_POPUP_W - 20, 44, 0xFFCBD9E4);
            graphics_draw_string(x + 16, y + 74, "No Ethernet adapter", 0xFF8B3A3A, 0, 1);
            graphics_draw_string(x + 16, y + 90, "Check VM/PC network card", 0xFF5D768A, 0, 1);
        }

        const wifi_driver_t* wf = wifi_get_info();
        graphics_fill_rect(x + 10, y + 120, NET_POPUP_W - 20, 82, 0xFFF7FAFD);
        graphics_draw_rect(x + 10, y + 120, NET_POPUP_W - 20, 82, 0xFFD5E1EB);
        graphics_draw_string(x + 16, y + 128, "Wi-Fi (802.11)", 0xFF334E65, 0, 1);

        if (wf == NULL || wf->state == WIFI_STATE_ABSENT)
        {
            graphics_draw_string(x + 16, y + 146, "No Wi-Fi hardware detected", 0xFF7B8E9E, 0, 1);
            graphics_draw_string(x + 16, y + 162, "Supported: RTL8180/85, Intel,", 0xFF7B8E9E, 0, 1);
            graphics_draw_string(x + 16, y + 176, "RT5370/3070, RTL8852BE", 0xFF7B8E9E, 0, 1);
        }
        else if (wf->state == WIFI_STATE_NO_FIRMWARE || wf->state == WIFI_STATE_UNSUPPORTED_BUS)
        {
            graphics_draw_string(x + 16, y + 146, wf->name ? wf->name : "Wi-Fi Adapter", 0xFF1F384C, 0, 1);
            graphics_draw_string(x + 16, y + 162, wf->status_text, 0xFF8B3A3A, 0, 1);
        }
        else
        {
            uint32_t apc = wifi_get_ap_count();
            graphics_draw_string(x + 16, y + 146, wf->name ? wf->name : "Wi-Fi Adapter", 0xFF1F384C, 0, 1);
            if (apc > 0)
            {
                const wifi_ap_t* ap = wifi_get_ap(0);
                graphics_draw_string(x + 16, y + 162, ap ? ap->ssid : "", 0xFF1F6E43, 0, 1);
            }
            else
            {
                graphics_draw_string(x + 16, y + 162, wf->status_text, 0xFF5D768A, 0, 1);
            }
            widgets_draw_button(x + NET_POPUP_W - 76, y + 126, 58, 20, "Scan", WIDGET_STATE_NORMAL);
        }

        if (net_status_msg[0] != '\0')
            graphics_draw_string(x + 12, y + 218, net_status_msg, 0xFF284A66, 0, 1);

        widgets_draw_button(x + 186, y + 212, 82, 26,
                            link_up ? "Reconnect" : "Connect", WIDGET_STATE_NORMAL);
    }

    GOROS_UNUSED(screen_w);
    GOROS_UNUSED(bar_y);
}

static int32_t start_menu_x(void)
{
    return 10;
}

static int32_t start_menu_y(void)
{
    return (int32_t)graphics_height() - GUI_TASKBAR_HEIGHT - START_MENU_HEIGHT;
}

typedef struct
{
    const char* name;
    const char* desc;
    const char* keywords;
    char icon_id;
    uint32_t color;
} start_app_item_t;

static const start_app_item_t start_apps[] =
{
    { "Terminal",           "Command line / shell",      "terminal cmd konsol shell",        'T', 0xFF293D55 },
    { "File Explorer",      "Files and folders",        "file explorer folder",    'D', 0xFFDAAD4B },
    { "Settings",            "Theme and system settings",   "settings theme display",    'A', 0xFF5D95C0 },
    { "Task Manager",   "Processes and system",        "task manager cpu ram",    'G', 0xFF4E9B76 },
    { "Calculator",     "Quick calculation",           "calculator math",    'H', 0xFF6488C0 },
    { "Browser",           "Web (HTTP / TCP)",          "browser web internet",    'W', 0xFF2B6CB0 },
    { "This PC",         "Disks and system",         "this pc computer disk c:",      'P', 0xFF55A9D8 },
    { "Documents",           "My Documents folder",        "documents folder",               'B', 0xFFE6B84C },
    { "Recycle Bin",       "Deleted files",          "recycle bin trash deleted",   'R', 0xFF7B8FA1 },
    { "Control Panel",     "All system tools",       "control panel settings",     'A', 0xFF2B6594 },
    { "Disk Management",      "ATA C:, bolumler ve RAM",   "disk management storage ata fat",   'P', 0xFF546E7A },
    { "Device Manager",   "Hardware and drivers",      "device manager hardware driver",  'P', 0xFF4A7C59 },
    { "Services",          "Cekirdek ve GUI servisler", "services background",        'G', 0xFF3F6A8A },
    { "Event Viewer", "System logs / ticks",    "event viewer log system",    'G', 0xFF8E5B3E },
    { "Task Scheduler",  "Threads and scheduling", "task scheduler threads",      'G', 0xFF3B7A57 },
    { "Network and Sharing",     "Ethernet connection status",  "network sharing ethernet ip",  'W', 0xFF2B79B5 },
    { "Sound",                "SB16 volume control",  "sound audio speaker volume sb16",   'A', 0xFFD9643A },
    { "Power Options",    "Restart and shut down",   "power shutdown restart",   'A', 0xFF498205 },
    { "System",             "GOROS 2.4 hardware info", "system ram info x64",       'P', 0xFF2B8EC2 },
    { "Notepad",        "Text and code editor",  "notepad text editor txt", 'N', 0xFF2D7DB5 }
};
#define START_APP_COUNT ((int)GOROS_ARRAY_SIZE(start_apps))

static int taskbar_str_ci_contains(const char* haystack, const char* needle)
{
    if (needle == NULL || needle[0] == '\0') return 1;
    if (haystack == NULL) return 0;
    size_t nlen = strlen(needle);
    for (size_t i = 0; haystack[i] != '\0'; i++)
    {
        size_t j = 0;
        while (j < nlen && haystack[i + j] != '\0')
        {
            char a = haystack[i + j];
            char b = needle[j];
            if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
            if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
            if (a != b) break;
            j++;
        }
        if (j == nlen) return 1;
    }
    return 0;
}

static void taskbar_draw_app_icon_sm(int32_t x, int32_t y, char id, uint32_t bg, int small16)
{
    if (!small16)
    {
        graphics_fill_rect(x, y, 28, 28, bg);
        graphics_draw_rect(x, y, 28, 28, 0xFFB7C9D8);
        x += 6;
        y += 6;
    }

    switch (id)
    {
        case 'T': /* Terminal */
            graphics_fill_rect(x, y + 1, 16, 14, 0xFF0F1924);
            graphics_draw_rect(x, y + 1, 16, 14, 0xFF6CA8D4);
            graphics_fill_rect(x + 1, y + 2, 14, 3, 0xFF2B4154);
            graphics_draw_line(x + 3, y + 7, x + 6, y + 9, 0xFF4ADE80);
            graphics_draw_line(x + 6, y + 9, x + 3, y + 11, 0xFF4ADE80);
            graphics_fill_rect(x + 8, y + 11, 5, 1, 0xFFFFFFFF);
            break;
        case 'D': /* Dosya Gezgini */
        case 'B': /* Belgeler */
            graphics_fill_rect(x + 1, y + 3, 6, 3, 0xFFFFD36A);
            graphics_fill_rect(x + 1, y + 5, 14, 9, 0xFFF2C96B);
            graphics_draw_rect(x + 1, y + 5, 14, 9, 0xFF9E7B42);
            if (id == 'B')
                graphics_fill_rect(x + 5, y + 3, 7, 5, 0xFFFFFFFF);
            else
                graphics_fill_rect(x + 2, y + 6, 12, 2, 0xFFFFEAB6);
            break;
        case 'A': /* Ayarlar */
            graphics_fill_rect(x + 4, y + 4, 8, 8, 0xFFEAF2F8);
            graphics_fill_rect(x + 6, y + 1, 4, 14, 0xFFEAF2F8);
            graphics_fill_rect(x + 1, y + 6, 14, 4, 0xFFEAF2F8);
            graphics_fill_rect(x + 6, y + 6, 4, 4, 0xFF3E6C90);
            break;
        case 'G': /* Gorev Yoneticisi */
            graphics_fill_rect(x + 1, y + 2, 14, 12, 0xFF132A2E);
            graphics_draw_rect(x + 1, y + 2, 14, 12, 0xFF8BE2B0);
            graphics_draw_line(x + 2, y + 9, x + 5, y + 9, 0xFF4ADE80);
            graphics_draw_line(x + 5, y + 9, x + 7, y + 4, 0xFF4ADE80);
            graphics_draw_line(x + 7, y + 4, x + 9, y + 11, 0xFF4ADE80);
            graphics_draw_line(x + 9, y + 11, x + 13, y + 8, 0xFF4ADE80);
            break;
        case 'H': /* Hesap Makinesi */
            graphics_fill_rect(x + 3, y + 1, 10, 14, 0xFFEAF2F8);
            graphics_draw_rect(x + 3, y + 1, 10, 14, 0xFF2E4963);
            graphics_fill_rect(x + 5, y + 3, 6, 3, 0xFF86C99E);
            graphics_fill_rect(x + 5, y + 8, 2, 2, 0xFF5D83C3);
            graphics_fill_rect(x + 9, y + 8, 2, 2, 0xFFD9643A);
            graphics_fill_rect(x + 5, y + 11, 2, 2, 0xFF5D83C3);
            graphics_fill_rect(x + 9, y + 11, 2, 2, 0xFF2ECC71);
            break;
        case 'W': /* Tarayici */
            graphics_fill_rect(x + 2, y + 2, 12, 12, 0xFF55B6E8);
            graphics_draw_rect(x + 2, y + 2, 12, 12, 0xFFEAF7FF);
            graphics_draw_line(x + 2, y + 8, x + 14, y + 8, 0xFFFFFFFF);
            graphics_draw_line(x + 8, y + 2, x + 8, y + 14, 0xFFFFFFFF);
            graphics_fill_rect(x + 4, y + 4, 3, 3, 0xFF66C97E);
            break;
        case 'P': /* Bilgisayar */
            graphics_fill_rect(x + 1, y + 2, 14, 10, 0xFF2B4154);
            graphics_fill_rect(x + 2, y + 3, 12, 8, 0xFF3DA5D9);
            graphics_fill_rect(x + 6, y + 12, 4, 2, 0xFF5A6D7E);
            graphics_fill_rect(x + 4, y + 14, 8, 1, 0xFF3E4F5E);
            break;
        case 'R': /* Geri Donusum */
            graphics_fill_rect(x + 5, y + 1, 6, 1, 0xFF5A6B78);
            graphics_fill_rect(x + 2, y + 2, 12, 2, 0xFF7D90A0);
            graphics_fill_rect(x + 3, y + 4, 10, 10, 0xFFB8C7D4);
            graphics_draw_rect(x + 3, y + 4, 10, 10, 0xFF5A6B78);
            graphics_fill_rect(x + 6, y + 6, 1, 6, 0xFF5E7385);
            graphics_fill_rect(x + 9, y + 6, 1, 6, 0xFF5E7385);
            break;
        case 'N': /* Not Defteri */
            graphics_fill_rect(x + 2, y + 1, 12, 14, 0xFF3DA5D9U);
            graphics_draw_rect(x + 2, y + 1, 12, 14, 0xFFA6E1FFU);
            graphics_fill_rect(x + 4, y + 5, 8, 1, 0xFFFFFFFF);
            graphics_fill_rect(x + 4, y + 8, 8, 1, 0xFFFFFFFF);
            graphics_fill_rect(x + 4, y + 11, 5, 1, 0xFFFFFFFF);
            break;
        default:
            break;
    }
}

static int taskbar_collect_search_matches(int* out_indices, int max_out)
{
    int count = 0;
    for (int i = 0; i < START_APP_COUNT && count < max_out; i++)
    {
        if (start_search[0] == '\0' ||
            taskbar_str_ci_contains(start_apps[i].name, start_search) ||
            taskbar_str_ci_contains(start_apps[i].desc, start_search) ||
            taskbar_str_ci_contains(start_apps[i].keywords, start_search))
        {
            out_indices[count++] = i;
        }
    }
    return count;
}

static void taskbar_launch_application(uint32_t index)
{
    switch (index)
    {
        case 0:  terminal_open(); break;
        case 1:  explorer_open(); break;
        case 2:  settings_open(); break;
        case 3:  taskmanager_open(); break;
        case 4:  calculator_open(); break;
        case 5:  browser_open(); break;
        case 6:  explorer_open_path("computer://"); break;
        case 7:
            if (vfs_lookup("/C/Users/GOROS/Documents") != NULL)
                explorer_open_path("/C/Users/GOROS/Documents");
            else
                explorer_open_path("/Home/Documents");
            break;
        case 8:  explorer_open_path("trash://"); break;
        case 9:  controlpanel_open(); break;
        case 10: controlpanel_open_item("Disk Management"); break;
        case 11: controlpanel_open_item("Device Manager"); break;
        case 12: controlpanel_open_item("Services"); break;
        case 13: controlpanel_open_item("Event Viewer"); break;
        case 14: controlpanel_open_item("Task Scheduler"); break;
        case 15: controlpanel_open_item("Network and Sharing"); break;
        case 16: controlpanel_open_item("Sound"); break;
        case 17: controlpanel_open_item("Power Options"); break;
        case 18: controlpanel_open_item("System"); break;
        case 19: notepad_open(); break;
        default: break;
    }
}

static void taskbar_draw_start_menu(void)
{
    const goros_theme_t* theme = theme_get();
    int32_t x = start_menu_x();
    int32_t y = start_menu_y();
    int32_t left_width = 242;
    int32_t right_width = START_MENU_WIDTH - left_width;

    /* Golge ve cam cerceve. */
    graphics_fill_rect(x + 7, y + 7, START_MENU_WIDTH, START_MENU_HEIGHT,
                       theme->shadow);
    graphics_fill_rect(x, y, START_MENU_WIDTH, START_MENU_HEIGHT, 0xFFEAF2F8);
    graphics_draw_rect(x, y, START_MENU_WIDTH, START_MENU_HEIGHT, 0xFF5A85A8);
    graphics_fill_rect(x + 1, y + 1, START_MENU_WIDTH - 2, 42, 0xFF2B6594);
    graphics_fill_rect(x + 1, y + 43, left_width, START_MENU_HEIGHT - 88,
                       0xFFFDFEFF);
    graphics_fill_rect(x + left_width + 1, y + 43,
                       right_width - 2, START_MENU_HEIGHT - 88, 0xFFD8E5F0);

    /* Kullanici bolumu. */
    graphics_fill_rect(x + 13, y + 8, 26, 26, 0xFFB9D9EE);
    graphics_draw_rect(x + 13, y + 8, 26, 26, 0xFFE8F5FF);
    graphics_draw_string(x + 20, y + 17, "G", 0xFF164C78, 0, 2);
    graphics_draw_string(x + 50, y + 18, "GOROS USER", 0xFFFFFFFF, 0, 1);

    int matches[START_APP_COUNT];
    int match_count = taskbar_collect_search_matches(matches, START_APP_COUNT);
    if (start_search_selected >= match_count) start_search_selected = match_count > 0 ? 0 : -1;
    if (match_count > 0 && start_search_selected < 0) start_search_selected = 0;

    int show_count = (start_search[0] != '\0') ? match_count : 6;
    if (show_count > 6) show_count = 6;

    if (start_search[0] != '\0' && match_count == 0)
    {
        graphics_draw_string(x + 20, y + 78, "No matching programs.", 0xFF6B8194, 0, 1);
    }
    else
    {
        for (int row = 0; row < show_count; row++)
        {
            int app_idx = (start_search[0] != '\0') ? matches[row] : row;
            int32_t row_y = y + 50 + row * 38;
            if (start_search[0] != '\0' && row == start_search_selected)
            {
                graphics_fill_rect(x + 6, row_y - 2, left_width - 12, 34, 0xFFD4E8F8);
                graphics_draw_rect(x + 6, row_y - 2, left_width - 12, 34, 0xFF5D99C9);
            }
            taskbar_draw_app_icon_sm(x + 12, row_y + 1,
                                     start_apps[app_idx].icon_id,
                                     start_apps[app_idx].color, 0);
            graphics_draw_string(x + 48, row_y + 5, start_apps[app_idx].name, 0xFF1F364A, 0, 1);
            graphics_draw_string(x + 48, row_y + 17, start_apps[app_idx].desc, 0xFF6A8296, 0, 1);
        }
    }

    /* Sag panel: arama aktifse secili program icin hizli menu, degilse sistem baglantilari. */
    if (start_search[0] != '\0' && match_count > 0 && start_search_selected >= 0)
    {
        int sel_app = matches[start_search_selected];
        int32_t rx = x + left_width + 12;
        taskbar_draw_app_icon_sm(rx + 46, y + 56,
                                 start_apps[sel_app].icon_id,
                                 start_apps[sel_app].color, 0);
        graphics_draw_string(rx + 8, y + 94, start_apps[sel_app].name, 0xFF16354E, 0, 1);
        graphics_draw_line(rx, y + 112, x + START_MENU_WIDTH - 12, y + 112, 0xFFB0C5D8);

        widgets_draw_button(rx + 4, y + 124, (uint32_t)(right_width - 32), 26,
                            "Open (Enter)", WIDGET_STATE_NORMAL);
        widgets_draw_button(rx + 4, y + 158, (uint32_t)(right_width - 32), 26,
                            "This PC", WIDGET_STATE_NORMAL);
        widgets_draw_button(rx + 4, y + 192, (uint32_t)(right_width - 32), 26,
                            "Clear", WIDGET_STATE_NORMAL);
    }
    else
    {
        static const struct { const char* label; char icon; } links[] =
        {
            { "This PC",     'P' },
            { "Documents",       'B' },
            { "Control Panel", 'A' },
            { "Tasks",       'G' },
            { "Recycle Bin",   'R' }
        };
        for (uint32_t i = 0; i < GOROS_ARRAY_SIZE(links); i++)
        {
            int32_t row_y = y + 54 + (int32_t)i * 42;
            taskbar_draw_app_icon_sm(x + left_width + 10, row_y + 2, links[i].icon, 0, 1);
            graphics_draw_string(x + left_width + 32, row_y + 6, links[i].label,
                                 0xFF294D6D, 0, 1);
            graphics_draw_line(x + left_width + 12, row_y + 26,
                               x + START_MENU_WIDTH - 12, row_y + 26,
                               0xFFBDCFDE);
        }
    }

    /* Alt kisim: canli arama kutusu ve guc secenegi. */
    graphics_fill_rect(x + 1, y + START_MENU_HEIGHT - 44,
                       START_MENU_WIDTH - 2, 43, 0xFFD5E3EF);
    graphics_draw_line(x + 1, y + START_MENU_HEIGHT - 44,
                       x + START_MENU_WIDTH - 1, y + START_MENU_HEIGHT - 44,
                       0xFFB0C5D8);

    /* Arama kutusu */
    graphics_fill_rect(x + 10, y + START_MENU_HEIGHT - 36, 224, 27, 0xFFFFFFFF);
    graphics_draw_rect(x + 10, y + START_MENU_HEIGHT - 36, 224, 27,
                       start_search[0] ? theme->accent : 0xFF7FA0BA);
    graphics_draw_string(x + 18, y + START_MENU_HEIGHT - 26,
                         start_search[0] ? start_search : "Search programs or files...",
                         start_search[0] ? 0xFF1A2E40 : 0xFF7A91A4, 0, 1);

    graphics_fill_rect(x + START_MENU_WIDTH - 104,
                       y + START_MENU_HEIGHT - 36, 88, 27, 0xFF477FA9);
    graphics_draw_rect(x + START_MENU_WIDTH - 104,
                       y + START_MENU_HEIGHT - 36, 88, 27, 0xFF2B5C83);
    graphics_draw_string(x + START_MENU_WIDTH - 82,
                         y + START_MENU_HEIGHT - 26, "Close", 0xFFFFFFFF, 0, 1);
}

void taskbar_initialize(void)
{
    start_menu_open = 0;
    start_search[0] = '\0';
    start_search_selected = 0;
    volume_popup_open = 0;
    hidden_popup_open = 0;
    clock_popup_open = 0;
    network_popup_open = 0;
    net_status_msg[0] = '\0';
    const net_device_t* dev = net_get_device();
    net_connected = (dev != NULL && dev->present && dev->link_up) ? 1 : 0;
    volume_last_nonzero = audio_get_volume() ? audio_get_volume() : 75;
    last_clock_poll = scheduler_get_ticks();
    taskbar_update_clock_text();
}

void taskbar_render(void)
{
    const goros_theme_t* theme = theme_get();
    int32_t screen_width = (int32_t)graphics_width();
    int32_t screen_height = (int32_t)graphics_height();

    if (screen_width == 0 || screen_height == 0)
        return;

    int32_t bar_y = screen_height - GUI_TASKBAR_HEIGHT;

    graphics_fill_rect(0, bar_y, (uint32_t)screen_width, GUI_TASKBAR_HEIGHT,
                       theme->taskbar_background);
    graphics_fill_rect(0, bar_y, (uint32_t)screen_width, 2, 0xFFB8DDF3);
    graphics_fill_rect(0, bar_y + 2, (uint32_t)screen_width, 1, 0xFF4B7FA5);
    graphics_fill_rect(0, screen_height - 2, (uint32_t)screen_width, 2,
                       0xFF183A59);

    taskbar_draw_start_orb(32, bar_y + GUI_TASKBAR_HEIGHT / 2);

    /* Acik pencereler Windows 7 superbar dugmeleri gibi listelenir. */
    int32_t x = TASKBAR_START_WIDTH + 8;
    for (uint32_t i = 0; i < GUI_MAX_WINDOWS; i++)
    {
        gui_window_t* window = window_get_by_index(i);
        if (window == NULL || !window->visible)
            continue;

        if (x + TASKBAR_BUTTON_WIDTH > screen_width - 224)
            break;

        uint32_t background = window->focused
                                  ? theme->taskbar_active
                                  : theme->button_background;
        graphics_fill_rect(x, bar_y + 5, TASKBAR_BUTTON_WIDTH, GUI_TASKBAR_HEIGHT - 10,
                           background);
        graphics_draw_rect(x, bar_y + 5, TASKBAR_BUTTON_WIDTH, GUI_TASKBAR_HEIGHT - 10,
                           window->focused ? 0xFFBCE7FF : 0xFF6B96B7);
        graphics_fill_rect(x + 1, bar_y + 6, TASKBAR_BUTTON_WIDTH - 2, 2,
                           0xFFBCE7FF);

        char label[24];
        taskbar_copy_label(label, sizeof(label), window->title, TASKBAR_BUTTON_WIDTH);
        graphics_draw_string(x + 10, bar_y + 20, label,
                             window->focused ? 0xFFFFFFFF : theme->taskbar_text, 0, 1);

        if (window->focused)
            graphics_fill_rect(x + 8, screen_height - 4,
                               TASKBAR_BUTTON_WIDTH - 16, 2, 0xFF9BD9FF);

        x += TASKBAR_BUTTON_WIDTH + TASKBAR_BUTTON_GAP;
    }

    /* Sistem tepsisi */
    taskbar_draw_tray(screen_width, bar_y);

    taskbar_draw_popups();

    if (start_menu_open)
        taskbar_draw_start_menu();
}

int taskbar_handle_click(int32_t x, int32_t y)
{
    int32_t screen_width = (int32_t)graphics_width();
    int32_t screen_height = (int32_t)graphics_height();
    if (screen_width == 0 || screen_height == 0)
        return 0;

    int32_t bar_y = screen_height - GUI_TASKBAR_HEIGHT;
    int32_t menu_x = start_menu_x();
    int32_t menu_y = start_menu_y();

    int dismissed_menu = 0;
    if (start_menu_open)
    {
        if (widgets_point_in_rect(x, y, menu_x, menu_y,
                                  START_MENU_WIDTH, START_MENU_HEIGHT))
        {
            int32_t rel_x = x - menu_x;
            int32_t rel_y = y - menu_y;
            int matches[START_APP_COUNT];
            int match_count = taskbar_collect_search_matches(matches, START_APP_COUNT);
            int show_count = (start_search[0] != '\0') ? match_count : 6;
            if (show_count > 6) show_count = 6;

            if (rel_y >= 48 && rel_y < 50 + show_count * 38 && rel_x < 242)
            {
                int row = (rel_y - 48) / 38;
                if (row >= 0 && row < show_count)
                {
                    int app_idx = (start_search[0] != '\0') ? matches[row] : row;
                    taskbar_launch_application((uint32_t)app_idx);
                    start_menu_open = 0;
                    start_search[0] = '\0';
                    start_search_selected = 0;
                    compositor_invalidate();
                }
                return 1;
            }

            if (rel_x >= 242 && rel_y >= 44 && rel_y < START_MENU_HEIGHT - 44)
            {
                if (start_search[0] != '\0' && match_count > 0 && start_search_selected >= 0)
                {
                    int sel_app = matches[start_search_selected];
                    if (rel_y >= 124 && rel_y < 150)
                    {
                        taskbar_launch_application((uint32_t)sel_app);
                        start_menu_open = 0;
                        start_search[0] = '\0';
                        start_search_selected = 0;
                    }
                    else if (rel_y >= 158 && rel_y < 184)
                    {
                        explorer_open_path("computer://");
                        start_menu_open = 0;
                        start_search[0] = '\0';
                        start_search_selected = 0;
                    }
                    else if (rel_y >= 192 && rel_y < 218)
                    {
                        start_search[0] = '\0';
                        start_search_selected = 0;
                    }
                }
                else if (rel_y >= 54 && rel_y < 54 + 5 * 42)
                {
                    int link_idx = (rel_y - 54) / 42;
                    if (link_idx == 0) taskbar_launch_application(6);      /* Bilgisayar */
                    else if (link_idx == 1) taskbar_launch_application(7); /* Belgeler */
                    else if (link_idx == 2) taskbar_launch_application(9); /* Denetim Masasi */
                    else if (link_idx == 3) taskbar_launch_application(3); /* Gorevler */
                    else if (link_idx == 4) taskbar_launch_application(8); /* Geri Donusum */
                    start_menu_open = 0;
                    start_search[0] = '\0';
                    start_search_selected = 0;
                }
                compositor_invalidate();
                return 1;
            }

            if (rel_y >= START_MENU_HEIGHT - 44)
            {
                if (rel_x >= START_MENU_WIDTH - 112)
                {
                    power_shutdown();
                    start_menu_open = 0;
                    start_search[0] = '\0';
                    start_search_selected = 0;
                    compositor_invalidate();
                }
                return 1;
            }

            return 1;
        }

        start_menu_open = 0;
        start_search[0] = '\0';
        start_search_selected = 0;
        dismissed_menu = 1;
        compositor_invalidate();
    }

    /* Tepsi acilir panelleri: ses, gizli simgeler ve saat. */
    if (volume_popup_open)
    {
        int32_t px = taskbar_volume_popup_x();
        int32_t py = taskbar_volume_popup_y();
        if (widgets_point_in_rect(x, y, px, py, 236, 104))
        {
            if (y >= py + 50 && y <= py + 76)
            {
                int32_t slider_x = x - (px + 18);
                if (slider_x < 0) slider_x = 0;
                if (slider_x > 194) slider_x = 194;
                uint8_t prev = audio_get_volume();
                uint8_t volume = (uint8_t)((slider_x * 100) / 194);
                audio_set_volume(volume);
                if (volume != 0) volume_last_nonzero = volume;
                if (volume != prev && volume > 0)
                    audio_play_notification();
            }
            else if (y >= py + 76)
            {
                uint8_t volume = audio_get_volume();
                if (volume == 0)
                {
                    audio_set_volume(volume_last_nonzero ? volume_last_nonzero : 75);
                    audio_play_notification();
                }
                else
                {
                    volume_last_nonzero = volume;
                    audio_set_volume(0);
                }
            }
            compositor_invalidate();
            return 1;
        }
        volume_popup_open = 0;
    }

    if (hidden_popup_open)
    {
        taskbar_tray_item_t items[TRAY_ITEM_MAX];
        int count = taskbar_collect_running_items(items, TRAY_ITEM_MAX);
        int visible = (count > 10) ? 10 : count;
        int32_t pw = TRAY_POPUP_W;
        int32_t ph = taskbar_hidden_popup_h(count);
        int32_t px = taskbar_hidden_popup_x();
        int32_t py = taskbar_hidden_popup_y(count);
        if (widgets_point_in_rect(x, y, px, py, (uint32_t)pw, (uint32_t)ph))
        {
            if (y < py + TRAY_HEADER_H && x >= px + pw - 72)
            {
                taskmanager_open();
                hidden_popup_open = 0;
                compositor_invalidate();
                return 1;
            }
            int32_t ry = y - (py + TRAY_HEADER_H + 4);
            if (ry >= 0)
            {
                int idx = ry / TRAY_ROW_H;
                if (idx >= 0 && idx < visible)
                {
                    taskbar_tray_item_t* it = &items[idx];
                    if (it->kind == TRAY_ITEM_WINDOW)
                    {
                        gui_window_t* w = window_get_by_index(it->ref_id);
                        if (w != NULL && w->visible)
                        {
                            if (x >= px + pw - 28)
                            {
                                if (w->on_close != NULL)
                                    w->on_close(w);
                                window_destroy(w);
                            }
                            else if (w->focused && !w->minimized)
                            {
                                window_minimize(w);
                            }
                            else
                            {
                                window_restore(w);
                            }
                        }
                    }
                    else if (it->kind == TRAY_ITEM_PROCESS)
                    {
                        taskmanager_open();
                    }
                    else if (it->kind == TRAY_ITEM_NET)
                    {
                        network_popup_open = 1;
                    }
                    else if (it->kind == TRAY_ITEM_AUDIO)
                    {
                        volume_popup_open = 1;
                    }
                    else if (it->kind == TRAY_ITEM_USB)
                    {
                        controlpanel_open_item("Device Manager");
                    }
                }
            }
            hidden_popup_open = 0;
            compositor_invalidate();
            return 1;
        }
        hidden_popup_open = 0;
    }

    if (clock_popup_open)
    {
        int32_t px = taskbar_clock_popup_x();
        int32_t py = taskbar_clock_popup_y();
        if (widgets_point_in_rect(x, y, px, py, 210, 82))
            return 1;
        clock_popup_open = 0;
    }

    if (network_popup_open)
    {
        int32_t px = taskbar_network_popup_x();
        int32_t py = taskbar_network_popup_y();
        if (widgets_point_in_rect(x, y, px, py, NET_POPUP_W, NET_POPUP_H))
        {
            /* Baglantiyi Kes butonu */
            if (net_is_link_up() && widgets_point_in_rect(x, y, px + 168, py + 10, 98, 22))
            {
                net_set_link_up(0);
                net_connected = 0;
                strncpy(net_status_msg, "Disconnected.", sizeof(net_status_msg) - 1);
                compositor_invalidate();
                return 1;
            }
            /* Wi-Fi Tara butonu */
            if (wifi_is_present() &&
                widgets_point_in_rect(x, y, px + NET_POPUP_W - 76, py + 126, 58, 20))
            {
                int rc = wifi_scan();
                strncpy(net_status_msg,
                        (rc == GOROS_OK) ? "Wi-Fi scan started." : "Wi-Fi scan unavailable.",
                        sizeof(net_status_msg) - 1);
                compositor_invalidate();
                return 1;
            }
            /* Baglan / Yeniden Baglan butonu */
            if (widgets_point_in_rect(x, y, px + 186, py + 212, 82, 26))
            {
                taskbar_network_connect_selected();
                compositor_invalidate();
                return 1;
            }
            return 1;
        }
        network_popup_open = 0;
    }

    if (y >= bar_y && x >= screen_width - 216 && x < screen_width - 188)
    {
        hidden_popup_open = !hidden_popup_open;
        volume_popup_open = 0;
        clock_popup_open = 0;
        network_popup_open = 0;
        compositor_invalidate();
        return 1;
    }
    if (y >= bar_y && x >= screen_width - 188 && x < screen_width - 158)
    {
        network_popup_open = !network_popup_open;
        volume_popup_open = 0;
        hidden_popup_open = 0;
        clock_popup_open = 0;
        compositor_invalidate();
        return 1;
    }
    if (y >= bar_y && x >= screen_width - 158 && x < screen_width - 128)
    {
        volume_popup_open = !volume_popup_open;
        hidden_popup_open = 0;
        clock_popup_open = 0;
        network_popup_open = 0;
        compositor_invalidate();
        return 1;
    }
    if (y >= bar_y && x >= screen_width - 128 && x < screen_width - 96)
    {
        controlpanel_open_item("Power Options");
        hidden_popup_open = 0;
        volume_popup_open = 0;
        clock_popup_open = 0;
        network_popup_open = 0;
        compositor_invalidate();
        return 1;
    }
    if (y >= bar_y && x >= screen_width - 96 && x < screen_width - 8)
    {
        clock_popup_open = !clock_popup_open;
        volume_popup_open = 0;
        hidden_popup_open = 0;
        network_popup_open = 0;
        compositor_invalidate();
        return 1;
    }

    if (volume_popup_open || hidden_popup_open || clock_popup_open || network_popup_open)
    {
        volume_popup_open = hidden_popup_open = clock_popup_open = network_popup_open = 0;
        compositor_invalidate();
    }

    if (y >= bar_y && x >= 4 && x < 60)
    {
        if (!dismissed_menu)
        {
            start_menu_open = !start_menu_open;
            start_search[0] = '\0';
            start_search_selected = 0;
        }
        compositor_invalidate();
        return 1;
    }

    if (dismissed_menu)
        return 0;

    if (y < bar_y)
        return 0;

    int32_t button_x = TASKBAR_START_WIDTH + 8;
    for (uint32_t i = 0; i < GUI_MAX_WINDOWS; i++)
    {
        gui_window_t* window = window_get_by_index(i);
        if (window == NULL || !window->visible)
            continue;

        if (button_x + TASKBAR_BUTTON_WIDTH > screen_width - 224)
            break;

        if (widgets_point_in_rect(x, y, button_x, bar_y + 5,
                                  TASKBAR_BUTTON_WIDTH, GUI_TASKBAR_HEIGHT - 10))
        {
            if (window->focused && !window->minimized)
                window_minimize(window);
            else
                window_restore(window);
            return 1;
        }

        button_x += TASKBAR_BUTTON_WIDTH + TASKBAR_BUTTON_GAP;
    }

    return 1;
}

void taskbar_refresh(void)
{
    compositor_invalidate();
}

void taskbar_toggle_start_menu(void)
{
    start_menu_open = !start_menu_open;
    start_search[0] = '\0';
    start_search_selected = 0;
    volume_popup_open = 0;
    hidden_popup_open = 0;
    clock_popup_open = 0;
    compositor_invalidate();
}


int taskbar_handle_mouse_move(int32_t x, int32_t y, uint8_t buttons)
{
    if (!volume_popup_open || (buttons & MOUSE_BUTTON_LEFT) == 0)
        return 0;

    int32_t px = taskbar_volume_popup_x();
    int32_t py = taskbar_volume_popup_y();
    if (!widgets_point_in_rect(x, y, px + 12, py + 48, 208, 30))
        return 0;

    int32_t slider_x = x - (px + 18);
    if (slider_x < 0) slider_x = 0;
    if (slider_x > 194) slider_x = 194;
    uint8_t prev = audio_get_volume();
    uint8_t volume = (uint8_t)((slider_x * 100) / 194);
    audio_set_volume(volume);
    if (volume != 0) volume_last_nonzero = volume;

    static uint64_t last_vol_chime = 0;
    uint64_t now = scheduler_get_ticks();
    if (volume != prev && volume > 0 && (now - last_vol_chime >= 180))
    {
        last_vol_chime = now;
        audio_play_notification();
    }
    compositor_invalidate();
    return 1;
}

int taskbar_handle_key(char key)
{
    if (start_menu_open)
    {
        if (key == 27) /* ESC */
        {
            if (start_search[0] != '\0')
            {
                start_search[0] = '\0';
                start_search_selected = 0;
            }
            else
            {
                start_menu_open = 0;
            }
            compositor_invalidate();
            return 1;
        }
        if (key == '\b' || key == 127)
        {
            size_t len = strlen(start_search);
            if (len > 0)
                start_search[len - 1] = '\0';
            start_search_selected = 0;
            compositor_invalidate();
            return 1;
        }
        if (key == '\n' || key == '\r')
        {
            int matches[START_APP_COUNT];
            int match_count = taskbar_collect_search_matches(matches, START_APP_COUNT);
            if (match_count > 0)
            {
                int sel = (start_search_selected >= 0 && start_search_selected < match_count)
                              ? start_search_selected : 0;
                taskbar_launch_application((uint32_t)matches[sel]);
                start_menu_open = 0;
                start_search[0] = '\0';
                start_search_selected = 0;
                compositor_invalidate();
            }
            return 1;
        }
        if (key >= 32 && key <= 126)
        {
            size_t len = strlen(start_search);
            if (len + 1 < sizeof(start_search))
            {
                start_search[len] = key;
                start_search[len + 1] = '\0';
                start_search_selected = 0;
                compositor_invalidate();
            }
            return 1;
        }
        return 1;
    }

    if (!network_popup_open)
        return 0;

    if (key == 27) /* ESC */
    {
        network_popup_open = 0;
        compositor_invalidate();
        return 1;
    }

    return 1;
}

int taskbar_handle_right_click(int32_t x, int32_t y)
{
    int32_t screen_height = (int32_t)graphics_height();
    int32_t bar_y = screen_height - GUI_TASKBAR_HEIGHT;
    if (y < bar_y)
        return 0;

    start_menu_open = 0;
    network_popup_open = 0;
    if (x >= (int32_t)graphics_width() - 222 &&
        x < (int32_t)graphics_width() - 180)
    {
        volume_popup_open = 1;
        hidden_popup_open = 0;
        clock_popup_open = 0;
    }
    else
    {
        volume_popup_open = 0;
        hidden_popup_open = 1;
        clock_popup_open = 0;
    }
    compositor_invalidate();
    return 1;
}

void taskbar_tick(void)
{
    audio_tick();
    uint64_t now = scheduler_get_ticks();

    /* USB hotplug detection (connect / disconnect sounds) */
    static uint64_t last_usb_poll = 0;
    static int usb_hotplug_init = 0;
    static uint32_t last_usb_connected = 0;
    if (now - last_usb_poll >= 750)
    {
        last_usb_poll = now;
        extern void uhci_poll(void);
        extern void xhci_poll(void);
        extern const void* uhci_get_info(void);
        extern const void* xhci_get_info(void);

        uhci_poll();
        xhci_poll();

        typedef struct
        {
            int type;
            const char* name;
            int present;
            uint32_t base_addr;
            uint64_t mmio_base;
            uint8_t irq;
            uint8_t port_count;
            uint8_t connected_ports;
        } tb_usb_info_t;

        const tb_usb_info_t* u = (const tb_usb_info_t*)uhci_get_info();
        const tb_usb_info_t* x = (const tb_usb_info_t*)xhci_get_info();
        uint32_t total = 0;
        if (u != NULL && u->present) total += u->connected_ports;
        if (x != NULL && x->present) total += x->connected_ports;

        if (!usb_hotplug_init)
        {
            last_usb_connected = total;
            usb_hotplug_init = 1;
        }
        else if (total > last_usb_connected)
        {
            last_usb_connected = total;
            audio_play_usb_connect();
            compositor_invalidate();
        }
        else if (total < last_usb_connected)
        {
            last_usb_connected = total;
            audio_play_usb_disconnect();
            compositor_invalidate();
        }
    }

    static uint64_t last_tm_poll = 0;
    if (taskmanager_is_open() && (now - last_tm_poll >= 250))
    {
        last_tm_poll = now;
        compositor_invalidate();
    }
    if (now - last_clock_poll < 1000)
        return;
    last_clock_poll = now;

    char old_time[sizeof(taskbar_clock_text)];
    char old_date[sizeof(taskbar_date_text)];
    memcpy(old_time, taskbar_clock_text, sizeof(old_time));
    memcpy(old_date, taskbar_date_text, sizeof(taskbar_date_text));
    taskbar_update_clock_text();

    if (strcmp(old_time, taskbar_clock_text) != 0 ||
        strcmp(old_date, taskbar_date_text) != 0)
        compositor_invalidate();
}
