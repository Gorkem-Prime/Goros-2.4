#include "kernel.h"
#include "net.h"

/* GOROS 2.4 Gorev Yoneticisi (Windows 10 tarzi) */

#define TM_HISTORY_LEN  60
#define TM_MENUBAR_H    22
#define TM_TABBAR_H     26
#define TM_BOTTOMBAR_H  30
#define TM_SIDEBAR_W    168

typedef enum
{
    TM_TAB_PROCESSES = 0,
    TM_TAB_PERFORMANCE,
    TM_TAB_APP_HISTORY,
    TM_TAB_STARTUP,
    TM_TAB_USERS,
    TM_TAB_DETAILS,
    TM_TAB_SERVICES
} tm_tab_t;

typedef enum
{
    TM_PERF_CPU = 0,
    TM_PERF_MEM,
    TM_PERF_DISK,
    TM_PERF_NET
} tm_perf_sel_t;

typedef struct
{
    tm_tab_t active_tab;
    tm_perf_sel_t perf_sel;
    int32_t scroll_y;
    int compact_mode;
    int sample_counter;
    uint64_t last_tick;
    uint32_t last_ctx;

    uint8_t cpu_hist[TM_HISTORY_LEN];
    uint8_t mem_hist[TM_HISTORY_LEN];
    uint8_t disk_hist[TM_HISTORY_LEN];
    uint8_t net_hist[TM_HISTORY_LEN];
} taskmanager_state_t;

static int tm_open_count = 0;

int taskmanager_is_open(void)
{
    return tm_open_count > 0;
}

static const char* tm_tabs[] =
{
    "Processes", "Performance", "App history",
    "Startup", "Users", "Details", "Services"
};
#define TM_TAB_COUNT ((int)GOROS_ARRAY_SIZE(tm_tabs))

static void tm_push_sample(uint8_t* arr, uint8_t val)
{
    for (int i = 0; i < TM_HISTORY_LEN - 1; i++)
        arr[i] = arr[i + 1];
    if (val > 100) val = 100;
    arr[TM_HISTORY_LEN - 1] = val;
}

static void tm_sample_metrics(taskmanager_state_t* st)
{
    uint64_t now = scheduler_get_ticks();
    if (st->last_tick != 0 && now - st->last_tick < 250)
        return;

    uint32_t ctx = scheduler_get_context_switches();
    uint32_t dctx = ctx - st->last_ctx;
    st->last_ctx = ctx;
    st->last_tick = now;

    /* CPU tahmini: baglam gecisi + calisan is parcacigi oranindan canli dalgalanma */
    uint8_t cpu_pct = (uint8_t)((dctx * 3U + process_get_count() * 4U) % 92U);
    if (cpu_pct < 2) cpu_pct = 2;

    uint64_t total_pages = pmm_get_total_pages();
    uint64_t used_pages = pmm_get_used_pages();
    uint8_t mem_pct = 0;
    if (total_pages > 0)
        mem_pct = (uint8_t)((used_pages * 100ULL) / total_pages);
    else if (heap_get_total_bytes() > 0)
        mem_pct = (uint8_t)((heap_get_used_bytes() * 100ULL) / heap_get_total_bytes());
    if (mem_pct > 100) mem_pct = 100;

    uint8_t disk_pct = ata_is_present() ? (uint8_t)((dctx / 4U) % 18U) : 0;
    uint8_t net_pct = net_is_link_up() ? (uint8_t)((dctx / 6U) % 12U) : 0;

    tm_push_sample(st->cpu_hist, cpu_pct);
    tm_push_sample(st->mem_hist, mem_pct);
    tm_push_sample(st->disk_hist, disk_pct);
    tm_push_sample(st->net_hist, net_pct);
}

static void tm_draw_graph(int32_t gx, int32_t gy, uint32_t gw, uint32_t gh,
                          const uint8_t* hist, uint32_t line_col, uint32_t fill_col,
                          int grid_cols, int grid_rows)
{
    graphics_fill_rect(gx, gy, gw, gh, 0xFFFFFFFF);

    /* Izgara cizgileri */
    for (int i = 1; i < grid_cols; i++)
    {
        int32_t lx = gx + (int32_t)((uint32_t)i * gw / (uint32_t)grid_cols);
        graphics_draw_line(lx, gy, lx, gy + (int32_t)gh, 0xFFD9E6F2);
    }
    for (int j = 1; j < grid_rows; j++)
    {
        int32_t ly = gy + (int32_t)((uint32_t)j * gh / (uint32_t)grid_rows);
        graphics_draw_line(gx, ly, gx + (int32_t)gw, ly, 0xFFD9E6F2);
    }

    /* Dolgu ve cizgi */
    int32_t prev_x = gx;
    int32_t prev_y = gy + (int32_t)gh - 1 - (int32_t)((uint32_t)hist[0] * (gh - 2U) / 100U);
    for (int i = 1; i < TM_HISTORY_LEN; i++)
    {
        int32_t px = gx + (int32_t)((uint32_t)i * (gw - 1U) / (uint32_t)(TM_HISTORY_LEN - 1));
        int32_t py = gy + (int32_t)gh - 1 - (int32_t)((uint32_t)hist[i] * (gh - 2U) / 100U);
        if (fill_col != 0 && py < gy + (int32_t)gh - 1)
            graphics_fill_rect(px, py, 2, (uint32_t)(gy + (int32_t)gh - 1 - py), fill_col);
        graphics_draw_line(prev_x, prev_y, px, py, line_col);
        prev_x = px;
        prev_y = py;
    }

    graphics_draw_rect(gx, gy, gw, gh, line_col);
}

static void tm_draw_perf_card(int32_t x, int32_t y, uint32_t w, uint32_t h,
                              int selected, const char* title, const char* sub,
                              const uint8_t* hist, uint32_t line_col, uint32_t fill_col)
{
    if (selected)
        graphics_fill_rect(x, y, w, h, 0xFFE5F1FB);
    else
        graphics_fill_rect(x, y, w, h, 0xFFFBFDFE);

    tm_draw_graph(x + 8, y + 8, 52, h - 16, hist, line_col, fill_col, 3, 2);
    graphics_draw_string(x + 68, y + 10, title, 0xFF1A1A1A, 0, 1);
    graphics_draw_string(x + 68, y + 24, sub, 0xFF5A6570, 0, 1);
    if (selected)
        graphics_draw_rect(x, y, w, h, 0xFFCCE4F7);
}

static void tm_draw_performance_tab(taskmanager_state_t* st, int32_t ox, int32_t by,
                                    uint32_t w, uint32_t bh)
{
    uint8_t cur_cpu = st->cpu_hist[TM_HISTORY_LEN - 1];
    uint8_t cur_mem = st->mem_hist[TM_HISTORY_LEN - 1];
    uint8_t cur_disk = st->disk_hist[TM_HISTORY_LEN - 1];
    uint8_t cur_net = st->net_hist[TM_HISTORY_LEN - 1];

    uint64_t total_mb = (pmm_get_total_pages() * 4096ULL) / (1024ULL * 1024ULL);
    uint64_t used_mb = (pmm_get_used_pages() * 4096ULL) / (1024ULL * 1024ULL);
    if (total_mb == 0) total_mb = 512;

    char sub_cpu[32], sub_mem[32], sub_disk[32], sub_net[32];
    snprintf(sub_cpu, sizeof(sub_cpu), "%u%%", cur_cpu);
    snprintf(sub_mem, sizeof(sub_mem), "%llu/%llu MB",
             (unsigned long long)used_mb, (unsigned long long)total_mb);
    snprintf(sub_disk, sizeof(sub_disk), "%%%u", cur_disk);
    snprintf(sub_net, sizeof(sub_net), net_is_link_up() ? "Connected" : "Disconnected");

    /* Sol kartlar */
    graphics_fill_rect(ox, by, TM_SIDEBAR_W, bh, 0xFFFBFDFE);
    graphics_draw_line(ox + TM_SIDEBAR_W, by, ox + TM_SIDEBAR_W, by + (int32_t)bh, 0xFFDADFE4);

    tm_draw_perf_card(ox + 2, by + 6,   TM_SIDEBAR_W - 4, 48, st->perf_sel == TM_PERF_CPU,
                      "CPU", sub_cpu, st->cpu_hist, 0xFF117DBB, 0xFFD8EDF8);
    tm_draw_perf_card(ox + 2, by + 58,  TM_SIDEBAR_W - 4, 48, st->perf_sel == TM_PERF_MEM,
                      "Memory", sub_mem, st->mem_hist, 0xFF8764B8, 0xFFE9E0F5);
    tm_draw_perf_card(ox + 2, by + 110, TM_SIDEBAR_W - 4, 48, st->perf_sel == TM_PERF_DISK,
                      "Disk 0 (C:)", sub_disk, st->disk_hist, 0xFF498205, 0xFFE1F2D3);
    tm_draw_perf_card(ox + 2, by + 162, TM_SIDEBAR_W - 4, 48, st->perf_sel == TM_PERF_NET,
                      "Ethernet", sub_net, st->net_hist, 0xFFB86B27, 0xFFF7E5D4);

    /* Sag ana grafik alani */
    int32_t rx = ox + TM_SIDEBAR_W + 16;
    uint32_t rw = (w > TM_SIDEBAR_W + 32) ? (w - TM_SIDEBAR_W - 32) : 200;

    const char* title = "CPU";
    const char* spec = "GOROS x86_64 Processor";
    const uint8_t* hist = st->cpu_hist;
    uint32_t lcol = 0xFF117DBB, fcol = 0xFFD8EDF8;
    if (st->perf_sel == TM_PERF_MEM)  { title = "Memory";       spec = "Fiziksel RAM (PMM)"; hist = st->mem_hist;  lcol = 0xFF8764B8; fcol = 0xFFE9E0F5; }
    if (st->perf_sel == TM_PERF_DISK) { title = "Disk 0 (C:)"; spec = ata_is_present() ? "IDE/ATA FAT" : "No disk"; hist = st->disk_hist; lcol = 0xFF498205; fcol = 0xFFE1F2D3; }
    if (st->perf_sel == TM_PERF_NET)  { title = "Ethernet";     spec = "RTL8139 / E1000"; hist = st->net_hist; lcol = 0xFFB86B27; fcol = 0xFFF7E5D4; }

    graphics_draw_string(rx, by + 10, title, 0xFF111111, 0, 2);
    graphics_draw_string(rx + (int32_t)rw - (int32_t)(strlen(spec) * 6), by + 16, spec, 0xFF4A5560, 0, 1);
    graphics_draw_string(rx, by + 34, "% Kullanimi", 0xFF6B747E, 0, 1);
    graphics_draw_string(rx + (int32_t)rw - 28, by + 34, "%100", 0xFF6B747E, 0, 1);

    uint32_t gh = (bh > 175) ? (bh - 155) : 100;
    tm_draw_graph(rx, by + 48, rw, gh, hist, lcol, fcol, 10, 6);

    int32_t gy_end = by + 48 + (int32_t)gh;
    graphics_draw_string(rx, gy_end + 4, "60 seconds", 0xFF6B747E, 0, 1);
    graphics_draw_string(rx + (int32_t)rw - 8, gy_end + 4, "0", 0xFF6B747E, 0, 1);

    /* Alt istatistik sutunlari */
    int32_t sy = gy_end + 22;
    char v1[48], v2[48], v3[48], v4[48];
    uint64_t up_sec = scheduler_get_ticks() / 1000ULL;
    uint32_t hh = (uint32_t)(up_sec / 3600ULL);
    uint32_t mm = (uint32_t)((up_sec % 3600ULL) / 60ULL);
    uint32_t ss = (uint32_t)(up_sec % 60ULL);

    if (st->perf_sel == TM_PERF_CPU)
    {
        snprintf(v1, sizeof(v1), "%u%%", cur_cpu);
        snprintf(v2, sizeof(v2), "%u", process_get_count());
        snprintf(v3, sizeof(v3), "%u", thread_get_count());
        snprintf(v4, sizeof(v4), "%02u:%02u:%02u", hh, mm, ss);
        graphics_draw_string(rx,       sy,      "Kullanim",       0xFF6B747E, 0, 1);
        graphics_draw_string(rx,       sy + 14, v1,               0xFF111111, 0, 2);
        graphics_draw_string(rx + 96,  sy,      "Processes",       0xFF6B747E, 0, 1);
        graphics_draw_string(rx + 96,  sy + 14, v2,               0xFF111111, 0, 2);
        graphics_draw_string(rx + 188, sy,      "Is parcacigi",   0xFF6B747E, 0, 1);
        graphics_draw_string(rx + 188, sy + 14, v3,               0xFF111111, 0, 2);
        graphics_draw_string(rx,       sy + 42, "Up time", 0xFF6B747E, 0, 1);
        graphics_draw_string(rx,       sy + 56, v4,               0xFF111111, 0, 2);

        char ctx_buf[48];
        snprintf(ctx_buf, sizeof(ctx_buf), "Context switches: %u", scheduler_get_context_switches());
        graphics_draw_string(rx + 280, sy + 4,  "Mimari:        x86_64", 0xFF333333, 0, 1);
        graphics_draw_string(rx + 280, sy + 20, "Cekirdekler:   1",      0xFF333333, 0, 1);
        graphics_draw_string(rx + 280, sy + 36, "Mod:           Long",   0xFF333333, 0, 1);
        graphics_draw_string(rx + 280, sy + 52, ctx_buf,                 0xFF333333, 0, 1);
    }
    else if (st->perf_sel == TM_PERF_MEM)
    {
        uint64_t free_mb = (pmm_get_free_pages() * 4096ULL) / (1024ULL * 1024ULL);
        snprintf(v1, sizeof(v1), "%llu MB", (unsigned long long)used_mb);
        snprintf(v2, sizeof(v2), "%llu MB", (unsigned long long)free_mb);
        snprintf(v3, sizeof(v3), "%llu KB", (unsigned long long)(heap_get_used_bytes() / 1024ULL));
        snprintf(v4, sizeof(v4), "%llu KB", (unsigned long long)(heap_get_total_bytes() / 1024ULL));
        graphics_draw_string(rx,       sy,      "Kullanilan RAM", 0xFF6B747E, 0, 1);
        graphics_draw_string(rx,       sy + 14, v1,               0xFF111111, 0, 2);
        graphics_draw_string(rx + 150, sy,      "Available RAM",        0xFF6B747E, 0, 1);
        graphics_draw_string(rx + 150, sy + 14, v2,               0xFF111111, 0, 2);
        graphics_draw_string(rx,       sy + 44, "Heap kullanilan",0xFF6B747E, 0, 1);
        graphics_draw_string(rx,       sy + 58, v3,               0xFF111111, 0, 1);
        graphics_draw_string(rx + 150, sy + 44, "Heap toplam",    0xFF6B747E, 0, 1);
        graphics_draw_string(rx + 150, sy + 58, v4,               0xFF111111, 0, 1);
    }
    else if (st->perf_sel == TM_PERF_DISK)
    {
        graphics_draw_string(rx, sy,      "Status", 0xFF6B747E, 0, 1);
        graphics_draw_string(rx, sy + 14, ata_is_present() ? "Connected" : "None", 0xFF111111, 0, 2);
        graphics_draw_string(rx + 140, sy,      "Active time", 0xFF6B747E, 0, 1);
        snprintf(v1, sizeof(v1), "%%%u", cur_disk);
        graphics_draw_string(rx + 140, sy + 14, v1, 0xFF111111, 0, 2);
        graphics_draw_string(rx, sy + 48, "File system: FAT / VFS (C:)", 0xFF333333, 0, 1);
    }
    else
    {
        graphics_draw_string(rx, sy,      "Connection", 0xFF6B747E, 0, 1);
        graphics_draw_string(rx, sy + 14, net_is_link_up() ? "Connected" : "Disconnected", 0xFF111111, 0, 2);
        graphics_draw_string(rx + 140, sy,      "Trafik", 0xFF6B747E, 0, 1);
        snprintf(v1, sizeof(v1), "%u Kb/sn", (unsigned)cur_net * 8U);
        graphics_draw_string(rx + 140, sy + 14, v1, 0xFF111111, 0, 2);
        graphics_draw_string(rx, sy + 48, "IPv4: 10.0.2.15  |  RTL8139 / E1000 Ethernet", 0xFF333333, 0, 1);
    }
}

static void tm_draw_processes_tab(taskmanager_state_t* st, int32_t ox, int32_t by,
                                  uint32_t w, uint32_t bh)
{
    graphics_fill_rect(ox, by, w, 22, 0xFFF3F6F9);
    graphics_draw_line(ox, by + 21, ox + (int32_t)w, by + 21, 0xFFD0D7DE);
    graphics_draw_string(ox + 12,  by + 7, "PID",    0xFF43505E, 0, 1);
    graphics_draw_string(ox + 68,  by + 7, "Name",     0xFF43505E, 0, 1);
    graphics_draw_string(ox + 260, by + 7, "Status",  0xFF43505E, 0, 1);
    graphics_draw_string(ox + 370, by + 7, "Thread", 0xFF43505E, 0, 1);
    graphics_draw_string(ox + 450, by + 7, "Exit",  0xFF43505E, 0, 1);

    int32_t y = by + 24 - st->scroll_y;
    for (uint32_t i = 0; i < PROCESS_MAX; i++)
    {
        process_t* p = process_get_by_index(i);
        if (p == NULL || p->state == PROCESS_STATE_UNUSED) continue;
        if (y >= by + 22 && y + 20 <= by + (int32_t)bh)
        {
            char pid_b[16], thr_b[16], ex_b[16];
            snprintf(pid_b, sizeof(pid_b), "%u", p->pid);
            snprintf(thr_b, sizeof(thr_b), "%u", p->thread_count);
            snprintf(ex_b,  sizeof(ex_b),  "%d", p->exit_code);
            graphics_draw_string(ox + 12,  y + 5, pid_b, 0xFF222222, 0, 1);
            graphics_draw_string(ox + 68,  y + 5, p->name, 0xFF111111, 0, 1);
            graphics_draw_string(ox + 260, y + 5, process_state_name(p->state), 0xFF117DBB, 0, 1);
            graphics_draw_string(ox + 370, y + 5, thr_b, 0xFF333333, 0, 1);
            graphics_draw_string(ox + 450, y + 5, ex_b, 0xFF555555, 0, 1);
            graphics_draw_line(ox + 6, y + 20, ox + (int32_t)w - 6, y + 20, 0xFFE8EDF2);
        }
        y += 22;
    }
}

static void tm_draw_details_tab(taskmanager_state_t* st, int32_t ox, int32_t by,
                                uint32_t w, uint32_t bh)
{
    graphics_fill_rect(ox, by, w, 22, 0xFFF3F6F9);
    graphics_draw_line(ox, by + 21, ox + (int32_t)w, by + 21, 0xFFD0D7DE);
    graphics_draw_string(ox + 12, by + 7, "TID   PID   STATE      NAME           QUANTUM   CPU", 0xFF43505E, 0, 1);

    int32_t y = by + 24 - st->scroll_y;
    for (uint32_t i = 0; i < THREAD_MAX; i++)
    {
        thread_t* t = thread_get_by_index(i);
        if (t == NULL || t->state == THREAD_STATE_UNUSED) continue;
        const char* sname = "?";
        switch (t->state)
        {
            case THREAD_STATE_READY:    sname = "READY"; break;
            case THREAD_STATE_RUNNING:  sname = "RUNNING"; break;
            case THREAD_STATE_BLOCKED:  sname = "BLOCKED"; break;
            case THREAD_STATE_SLEEPING: sname = "SLEEP"; break;
            case THREAD_STATE_ZOMBIE:   sname = "ZOMBIE"; break;
            default:                    sname = "UNUSED"; break;
        }
        if (y >= by + 22 && y + 18 <= by + (int32_t)bh)
        {
            char row[128];
            snprintf(row, sizeof(row), "%-5u %-5u %-10s %-14s %-9u %llu",
                     t->tid, t->pid, sname, t->name, t->quantum,
                     (unsigned long long)t->cpu_ticks);
            graphics_draw_string(ox + 12, y + 4, row, 0xFF222222, 0, 1);
        }
        y += 18;
    }
}

static void taskmanager_draw(gui_window_t* window)
{
    taskmanager_state_t* st = (taskmanager_state_t*)window->user_data;
    if (st == NULL) return;
    tm_sample_metrics(st);

    int32_t ox = window->x;
    int32_t oy = window->y + GUI_TITLEBAR_HEIGHT;
    uint32_t w = window->width;
    uint32_t h = window->height - GUI_TITLEBAR_HEIGHT;

    graphics_fill_rect(ox, oy, w, h, 0xFFFFFFFF);

    /* Ust menu cubugu */
    graphics_fill_rect(ox, oy, w, TM_MENUBAR_H, 0xFFF0F0F0);
    graphics_draw_string(ox + 10,  oy + 7, "File",      0xFF222222, 0, 1);
    graphics_draw_string(ox + 58,  oy + 7, "Options", 0xFF222222, 0, 1);
    graphics_draw_string(ox + 134, oy + 7, "View",  0xFF222222, 0, 1);
    graphics_draw_line(ox, oy + TM_MENUBAR_H - 1, ox + (int32_t)w, oy + TM_MENUBAR_H - 1, 0xFFD9D9D9);

    /* Sekme cubugu */
    int32_t ty = oy + TM_MENUBAR_H;
    graphics_fill_rect(ox, ty, w, TM_TABBAR_H, 0xFFF0F0F0);
    int32_t tx = ox + 6;
    for (int i = 0; i < TM_TAB_COUNT; i++)
    {
        uint32_t tw = (uint32_t)(strlen(tm_tabs[i]) * 6 + 16);
        int active = ((int)st->active_tab == i);
        graphics_fill_rect(tx, ty + (active ? 2 : 4), tw, active ? TM_TABBAR_H - 2 : TM_TABBAR_H - 4,
                           active ? 0xFFFFFFFF : 0xFFE5E5E5);
        graphics_draw_rect(tx, ty + (active ? 2 : 4), tw, active ? TM_TABBAR_H - 2 : TM_TABBAR_H - 4,
                           0xFFD0D0D0);
        if (active)
            graphics_fill_rect(tx + 1, ty + TM_TABBAR_H - 1, tw - 2, 2, 0xFFFFFFFF);
        graphics_draw_string(tx + 8, ty + 9, tm_tabs[i], active ? 0xFF000000 : 0xFF444444, 0, 1);
        tx += (int32_t)tw + 2;
    }

    int32_t by = ty + TM_TABBAR_H;
    uint32_t bh = (h > TM_MENUBAR_H + TM_TABBAR_H + TM_BOTTOMBAR_H)
                      ? (h - TM_MENUBAR_H - TM_TABBAR_H - TM_BOTTOMBAR_H) : 100;

    if (st->active_tab == TM_TAB_PERFORMANCE)
        tm_draw_performance_tab(st, ox, by, w, bh);
    else if (st->active_tab == TM_TAB_PROCESSES)
        tm_draw_processes_tab(st, ox, by, w, bh);
    else if (st->active_tab == TM_TAB_DETAILS)
        tm_draw_details_tab(st, ox, by, w, bh);
    else if (st->active_tab == TM_TAB_APP_HISTORY)
    {
        graphics_draw_string(ox + 16, by + 16, "Open Windows & App History", 0xFF111111, 0, 1);
        int32_t ry = by + 40;
        for (uint32_t i = 0; i < GUI_MAX_WINDOWS; i++)
        {
            gui_window_t* win = window_get_by_index(i);
            if (win == NULL) continue;
            graphics_draw_string(ox + 20, ry, win->title, 0xFF117DBB, 0, 1);
            graphics_draw_string(ox + 240, ry, win->minimized ? "Minimized" : "Open", 0xFF444444, 0, 1);
            ry += 20;
        }
    }
    else if (st->active_tab == TM_TAB_STARTUP)
    {
        graphics_draw_string(ox + 16, by + 16, "Startup Apps", 0xFF111111, 0, 1);
        graphics_draw_string(ox + 20, by + 42, "GOROS Desktop Shell      Enabled", 0xFF222222, 0, 1);
        graphics_draw_string(ox + 20, by + 62, "PS/2 Keyboard & Mouse    Enabled", 0xFF222222, 0, 1);
        graphics_draw_string(ox + 20, by + 82, "RTL8139/E1000 Net Driver Enabled", 0xFF222222, 0, 1);
        graphics_draw_string(ox + 20, by + 102, "SB16 Audio Driver        Enabled", 0xFF222222, 0, 1);
    }
    else if (st->active_tab == TM_TAB_USERS)
    {
        char ubuf[96];
        snprintf(ubuf, sizeof(ubuf), "Active user: %s  (Total registered: %u)",
                 security_current_user(), security_get_user_count());
        graphics_draw_string(ox + 16, by + 16, "Users", 0xFF111111, 0, 1);
        graphics_draw_string(ox + 20, by + 42, ubuf, 0xFF222222, 0, 1);
    }
    else /* SERVICES */
    {
        graphics_draw_string(ox + 16, by + 16, "System Services", 0xFF111111, 0, 1);
        graphics_draw_string(ox + 20, by + 42, "VFS File System          Running", 0xFF1F6E43, 0, 1);
        graphics_draw_string(ox + 20, by + 62, "GUI Compositor           Running", 0xFF1F6E43, 0, 1);
        graphics_draw_string(ox + 20, by + 82, "Network Stack (TCP/IP)   Running", 0xFF1F6E43, 0, 1);
        graphics_draw_string(ox + 20, by + 102, "Recycle Bin Service      Running", 0xFF1F6E43, 0, 1);
    }

    /* Alt bar */
    int32_t bot_y = oy + (int32_t)h - TM_BOTTOMBAR_H;
    graphics_fill_rect(ox, bot_y, w, TM_BOTTOMBAR_H, 0xFFF0F0F0);
    graphics_draw_line(ox, bot_y, ox + (int32_t)w, bot_y, 0xFFD9D9D9);
    widgets_draw_button(ox + 10, bot_y + 4, 84, 22, "Refresh", WIDGET_STATE_NORMAL);
    graphics_draw_string(ox + 108, bot_y + 11, "Resource Monitor (Live)", 0xFF0066CC, 0, 1);
}

static void taskmanager_mouse(gui_window_t* window, int32_t x, int32_t y, uint8_t buttons)
{
    if ((buttons & MOUSE_BUTTON_LEFT) == 0) return;
    taskmanager_state_t* st = (taskmanager_state_t*)window->user_data;
    if (st == NULL) return;
    uint32_t h = window->height - GUI_TITLEBAR_HEIGHT;

    /* Sekme tiklamalari */
    if (y >= TM_MENUBAR_H && y < TM_MENUBAR_H + TM_TABBAR_H)
    {
        int32_t tx = 6;
        for (int i = 0; i < TM_TAB_COUNT; i++)
        {
            uint32_t tw = (uint32_t)(strlen(tm_tabs[i]) * 6 + 16);
            if (x >= tx && x < tx + (int32_t)tw)
            {
                st->active_tab = (tm_tab_t)i;
                st->scroll_y = 0;
                compositor_invalidate();
                return;
            }
            tx += (int32_t)tw + 2;
        }
    }

    /* Performans sol kart tiklamalari */
    int32_t by = TM_MENUBAR_H + TM_TABBAR_H;
    if (st->active_tab == TM_TAB_PERFORMANCE && x < TM_SIDEBAR_W && y >= by)
    {
        if (y >= by + 6   && y < by + 54)  st->perf_sel = TM_PERF_CPU;
        else if (y >= by + 58  && y < by + 106) st->perf_sel = TM_PERF_MEM;
        else if (y >= by + 110 && y < by + 158) st->perf_sel = TM_PERF_DISK;
        else if (y >= by + 162 && y < by + 210) st->perf_sel = TM_PERF_NET;
        compositor_invalidate();
        return;
    }

    /* Alt bar Yenile butonu */
    int32_t bot_y = (int32_t)h - TM_BOTTOMBAR_H;
    if (widgets_point_in_rect(x, y, 10, bot_y + 4, 84, 22))
    {
        st->last_tick = 0;
        tm_sample_metrics(st);
        compositor_invalidate();
    }
}

static void taskmanager_scroll(gui_window_t* window, int32_t x, int32_t y, int8_t wheel)
{
    GOROS_UNUSED(x);
    GOROS_UNUSED(y);
    taskmanager_state_t* st = (taskmanager_state_t*)window->user_data;
    if (st == NULL || wheel == 0) return;
    int32_t next = st->scroll_y - (int32_t)wheel * 36;
    if (next < 0) next = 0;
    if (next != st->scroll_y)
    {
        st->scroll_y = next;
        compositor_invalidate();
    }
}

static void taskmanager_close(gui_window_t* window)
{
    if (tm_open_count > 0) tm_open_count--;
    kfree(window->user_data);
    window->user_data = NULL;
}

gui_window_t* taskmanager_open(void)
{
    taskmanager_state_t* state = (taskmanager_state_t*)kcalloc(1, sizeof(*state));
    if (state == NULL) return NULL;

    state->active_tab = TM_TAB_PERFORMANCE;
    state->perf_sel = TM_PERF_CPU;
    state->last_ctx = scheduler_get_context_switches();
    for (int i = 0; i < 6; i++)
    {
        state->last_tick = 0;
        tm_sample_metrics(state);
    }

    gui_window_t* window = window_create("Task Manager", 140, 70, 680, 480,
                                         taskmanager_draw);
    if (window == NULL)
    {
        kfree(state);
        return NULL;
    }

    window->user_data = state;
    window->on_mouse = taskmanager_mouse;
    window->on_scroll = taskmanager_scroll;
    window->on_close = taskmanager_close;
    tm_open_count++;
    return window;
}
