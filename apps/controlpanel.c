#include "kernel.h"
#include "net.h"
#include "recycle_bin.h"

/* GOROS 2.4 Denetim Masasi (Tum Denetim Masasi Ogeleri) - Ayarlar uygulamasindan bagimsiz */

#define CP_COLS      4
#define CP_TOPBAR_H  34
#define CP_SUBHDR_H  30
#define CP_ROW_H     48

typedef enum
{
    CP_ACT_PAGE = 0,
    CP_ACT_SETTINGS,
    CP_ACT_EXPLORER,
    CP_ACT_TASKMGR,
    CP_ACT_BROWSER,
    CP_ACT_COMPUTER,
    CP_ACT_TRASH,
    CP_ACT_TERMINAL
} cp_action_t;

typedef enum
{
    CP_PAGE_INFO = 0,
    CP_PAGE_DISK,
    CP_PAGE_SOUND,
    CP_PAGE_POWER,
    CP_PAGE_NETWORK,
    CP_PAGE_DEVICES,
    CP_PAGE_SERVICES,
    CP_PAGE_EVENTS,
    CP_PAGE_SCHEDULER,
    CP_PAGE_SYSTEM,
    CP_PAGE_USERS
} cp_page_t;

typedef struct
{
    const char* title;
    const char* detail;
    uint32_t color;
    char emblem;
    cp_action_t action;
    cp_page_t page;
} cp_item_t;

static const cp_item_t cp_items[] =
{
    { "Network and Sharing",       "Ethernet status and network control", 0xFF2B79B5, 'N', CP_ACT_PAGE,     CP_PAGE_NETWORK },
    { "Device Manager",     "Hardware, storage and driver list",     0xFF4A7C59, 'D', CP_ACT_PAGE,     CP_PAGE_DEVICES },
    { "Devices & Printers",    "Connected peripherals and PS/2 devices", 0xFF4E6E8E, 'D', CP_ACT_PAGE,     CP_PAGE_DEVICES },
    { "Bolge",                "Time zone: Europe/Istanbul (UTC+3)",    0xFF3E8EBF, 'R', CP_ACT_PAGE,     CP_PAGE_INFO },

    { "Depolama Alanlari",    "C: drive and VFS storage volumes",      0xFF6B7F90, 'S', CP_ACT_PAGE,     CP_PAGE_DISK },
    { "Disk Management",        "ATA C: status, partitions and RAM/Heap",     0xFF546E7A, 'S', CP_ACT_PAGE,     CP_PAGE_DISK },
    { "Explorer Options",   "Folder, view and bookmark settings",     0xFFDAAD4B, 'F', CP_ACT_EXPLORER, CP_PAGE_INFO },
    { "Ease of Access",     "Display and input options",              0xFF3B82B8, 'E', CP_ACT_SETTINGS, CP_PAGE_INFO },

    { "Fare",                 "PS/2 pointer and wheel settings",      0xFF5A6D7E, 'M', CP_ACT_PAGE,     CP_PAGE_INFO },
    { "Taskbar",         "Start menu and system tray",         0xFF2E6E9E, 'T', CP_ACT_SETTINGS, CP_PAGE_INFO },
    { "Task Scheduler",    "Scheduled tasks and threads", 0xFF3B7A57, 'W', CP_ACT_PAGE,     CP_PAGE_SCHEDULER },
    { "Power Options",      "Restart and shut down options",     0xFF498205, 'P', CP_ACT_PAGE,     CP_PAGE_POWER },

    { "Security and Maintenance",    "System security and service status",        0xFF2B6CB0, 'G', CP_ACT_PAGE,     CP_PAGE_SERVICES },
    { "Services",            "Running kernel and system services",   0xFF3F6A8A, 'W', CP_ACT_PAGE,     CP_PAGE_SERVICES },
    { "Internet Options", "GOROS browser and HTTP settings",         0xFF3DA5D9, 'I', CP_ACT_BROWSER,  CP_PAGE_INFO },
    { "Registry",        "System configuration and kernel summary",   0xFF2E86AB, 'W', CP_ACT_PAGE,     CP_PAGE_SYSTEM },

    { "Klavye",               "Keyboard layout (TR) and repeat rate",             0xFF526270, 'K', CP_ACT_PAGE,     CP_PAGE_INFO },
    { "Komut Istemi",         "GOROS siyah/beyaz terminal kabugu",       0xFF1A1A1A, 'K', CP_ACT_TERMINAL, CP_PAGE_INFO },
    { "User Accounts",  "Active session and user info",     0xFF8764B8, 'U', CP_ACT_PAGE,     CP_PAGE_USERS },
    { "Recovery",             "Recycle Bin and system recovery",  0xFF607D8B, 'B', CP_ACT_TRASH,    CP_PAGE_INFO },

    { "Event Viewer",   "System logs and runtime metrics", 0xFF8E5B3E, 'W', CP_ACT_PAGE,     CP_PAGE_EVENTS },
    { "Programlar ve Oz.",    "Running apps and process list",    0xFF4E9B76, 'A', CP_ACT_TASKMGR,  CP_PAGE_INFO },
    { "Sound",                  "Speaker / SB16 live audio control",      0xFFD9643A, 'V', CP_ACT_PAGE,     CP_PAGE_SOUND },
    { "System",               "GOROS 2.4 x86_64 hardware and RAM info", 0xFF2B8EC2, 'Y', CP_ACT_PAGE,     CP_PAGE_SYSTEM },

    { "Date and Time",        "RTC system clock and calendar info",      0xFF3D6F9A, 'C', CP_ACT_PAGE,     CP_PAGE_INFO },
    { "Theme & Display",      "Light/Dark theme and wallpaper",          0xFF6C9FC4, 'O', CP_ACT_SETTINGS, CP_PAGE_INFO },
    { "Backup & Restore",  "Recycle Bin and file recovery",   0xFF7B8FA1, 'B', CP_ACT_TRASH,    CP_PAGE_INFO },
    { "Administrative Tools",   "Performance, CPU and memory monitor",        0xFF5D6D7E, 'W', CP_ACT_TASKMGR,  CP_PAGE_INFO }
};
#define CP_ITEM_COUNT ((int)GOROS_ARRAY_SIZE(cp_items))

typedef struct
{
    char search[40];
    int detail_index; /* -1 = ana izgara gorunumu */
    int scroll;
} cp_state_t;

static vfs_node_t* cp_vfs_entries[16];

static int cp_str_ci_contains(const char* h, const char* n)
{
    if (n == NULL || n[0] == '\0') return 1;
    if (h == NULL) return 0;
    size_t nlen = strlen(n);
    for (size_t i = 0; h[i] != '\0'; i++)
    {
        size_t j = 0;
        while (j < nlen && h[i + j] != '\0')
        {
            char a = h[i + j];
            char b = n[j];
            if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
            if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
            if (a != b) break;
            j++;
        }
        if (j == nlen) return 1;
    }
    return 0;
}

static void cp_draw_item_icon(int32_t x, int32_t y, const cp_item_t* it)
{
    graphics_fill_rect(x, y, 22, 22, it->color);
    graphics_draw_rect(x, y, 22, 22, 0xFFCFD8E0);
    switch (it->emblem)
    {
        case 'N':
        case 'I':
        case 'R':
            graphics_draw_rect(x + 4, y + 4, 14, 14, 0xFFFFFFFF);
            graphics_draw_line(x + 4, y + 11, x + 18, y + 11, 0xFFFFFFFF);
            graphics_draw_line(x + 11, y + 4, x + 11, y + 18, 0xFFFFFFFF);
            break;
        case 'F':
            graphics_fill_rect(x + 3, y + 6, 8, 3, 0xFFFFE6A6);
            graphics_fill_rect(x + 3, y + 8, 16, 10, 0xFFFFF3CC);
            break;
        case 'S':
            graphics_fill_rect(x + 4, y + 7, 14, 9, 0xFFEAF2F8);
            graphics_fill_rect(x + 6, y + 12, 3, 2, 0xFF2ECC71);
            graphics_fill_rect(x + 11, y + 12, 4, 2, 0xFF3DA5D9);
            break;
        case 'U':
            graphics_fill_rect(x + 8, y + 4, 6, 6, 0xFFFFFFFF);
            graphics_fill_rect(x + 5, y + 12, 12, 6, 0xFFFFFFFF);
            break;
        case 'V':
            graphics_fill_rect(x + 5, y + 8, 4, 6, 0xFFFFFFFF);
            graphics_fill_rect(x + 9, y + 5, 4, 12, 0xFFFFFFFF);
            graphics_draw_line(x + 15, y + 7, x + 17, y + 11, 0xFFFFFFFF);
            graphics_draw_line(x + 17, y + 11, x + 15, y + 15, 0xFFFFFFFF);
            break;
        case 'C':
            graphics_draw_rect(x + 4, y + 4, 14, 14, 0xFFFFFFFF);
            graphics_fill_rect(x + 10, y + 6, 2, 6, 0xFFFFFFFF);
            graphics_fill_rect(x + 10, y + 10, 5, 2, 0xFFFFFFFF);
            break;
        case 'Y':
        case 'T':
            graphics_fill_rect(x + 4, y + 4, 14, 10, 0xFFFFFFFF);
            graphics_fill_rect(x + 6, y + 6, 10, 6, it->color);
            graphics_fill_rect(x + 8, y + 15, 6, 3, 0xFFFFFFFF);
            break;
        case 'P':
            graphics_draw_rect(x + 5, y + 5, 12, 12, 0xFFFFFFFF);
            graphics_fill_rect(x + 10, y + 3, 2, 8, 0xFFFFE6A6);
            break;
        case 'K':
            graphics_draw_rect(x + 3, y + 6, 16, 10, 0xFFFFFFFF);
            graphics_draw_line(x + 6, y + 10, x + 9, y + 11, 0xFF4ADE80);
            graphics_fill_rect(x + 11, y + 12, 5, 1, 0xFFFFFFFF);
            break;
        case 'B':
            graphics_fill_rect(x + 6, y + 4, 10, 2, 0xFFFFFFFF);
            graphics_fill_rect(x + 6, y + 7, 10, 11, 0xFFEAF2F8);
            break;
        default:
            graphics_fill_rect(x + 5, y + 6, 12, 3, 0xFFFFFFFF);
            graphics_fill_rect(x + 5, y + 12, 12, 3, 0xFFEAF2F8);
            graphics_fill_rect(x + 7, y + 5, 3, 5, 0xFFFFD166);
            graphics_fill_rect(x + 12, y + 11, 3, 5, 0xFFFFD166);
            break;
    }
}

static int cp_collect_filtered(const cp_state_t* st, int* out, int max)
{
    int count = 0;
    for (int i = 0; i < CP_ITEM_COUNT && count < max; i++)
    {
        if (cp_str_ci_contains(cp_items[i].title, st->search) ||
            cp_str_ci_contains(cp_items[i].detail, st->search))
            out[count++] = i;
    }
    return count;
}

static void cp_draw_detail_row(int32_t x, int32_t y, uint32_t w, const char* key, const char* val, uint32_t val_col)
{
    graphics_fill_rect(x, y, w, 22, 0xFFF5F8FB);
    graphics_draw_rect(x, y, w, 22, 0xFFD9E2EC);
    graphics_draw_string(x + 10, y + 7, key, 0xFF334E68, 0, 1);
    graphics_draw_string(x + 190, y + 7, val, val_col, 0, 1);
}

static void cp_draw_detail_page(int32_t ox, int32_t by, uint32_t w, const cp_item_t* it)
{
    uint32_t rw = (w > 44) ? (w - 44) : 300;
    char buf[96];

    cp_draw_item_icon(ox + 22, by + 18, it);
    graphics_draw_string(ox + 54, by + 22, it->title, 0xFF003399, 0, 2);
    graphics_draw_string(ox + 22, by + 50, it->detail, 0xFF333333, 0, 1);
    graphics_draw_line(ox + 20, by + 68, ox + (int32_t)w - 20, by + 68, 0xFFD9E2EC);

    int32_t y = by + 80;

    switch (it->page)
    {
        case CP_PAGE_DISK:
        {
            uint64_t total_mb = (pmm_get_total_pages() * 4096ULL) / (1024ULL * 1024ULL);
            uint64_t free_mb = (pmm_get_free_pages() * 4096ULL) / (1024ULL * 1024ULL);
            uint64_t used_mb = total_mb > free_mb ? (total_mb - free_mb) : 0;
            uint64_t heap_used_kb = heap_get_used_bytes() / 1024ULL;
            uint64_t heap_tot_kb = heap_get_total_bytes() / 1024ULL;

            cp_draw_detail_row(ox + 22, y, rw, "ATA Disk (C:)",
                               ata_is_present() ? "Online (Mounted / FAT)" : "Algilanmadi",
                               ata_is_present() ? 0xFF1F6E43 : 0xFF9B2C2C);
            y += 26;
            snprintf(buf, sizeof(buf), "%llu MB used / %llu MB total (%llu MB free)",
                     (unsigned long long)used_mb, (unsigned long long)total_mb, (unsigned long long)free_mb);
            cp_draw_detail_row(ox + 22, y, rw, "Physical Memory", buf, 0xFF102A43);
            y += 26;
            snprintf(buf, sizeof(buf), "%llu KB / %llu KB",
                     (unsigned long long)heap_used_kb, (unsigned long long)heap_tot_kb);
            cp_draw_detail_row(ox + 22, y, rw, "Cekirdek Heap", buf, 0xFF102A43);
            y += 30;

            graphics_draw_string(ox + 22, y, "Root Directory (/) Entries:", 0xFF003399, 0, 1);
            y += 16;
            int cnt_i = vfs_list("/", cp_vfs_entries, 8);
            size_t cnt = (cnt_i > 0) ? (size_t)cnt_i : 0;
            if (cnt == 0)
            {
                graphics_draw_string(ox + 28, y, "(Directory empty or unreadable)", 0xFF627D98, 0, 1);
                y += 18;
            }
            else
            {
                for (size_t i = 0; i < cnt && i < 6; i++)
                {
                    if (cp_vfs_entries[i] == NULL) continue;
                    snprintf(buf, sizeof(buf), "[%s] %s",
                             (cp_vfs_entries[i]->type == VFS_TYPE_DIRECTORY) ? "FOLDER" : "FILE",
                             cp_vfs_entries[i]->name);
                    graphics_draw_string(ox + 28, y, buf, 0xFF243B53, 0, 1);
                    y += 16;
                }
            }

            widgets_draw_button(ox + 22, by + 308, 120, 28, "<- Back", WIDGET_STATE_NORMAL);
            widgets_draw_button(ox + 152, by + 308, 140, 28, "Open C: Drive", WIDGET_STATE_NORMAL);
            widgets_draw_button(ox + 302, by + 308, 140, 28, "This PC", WIDGET_STATE_NORMAL);
            return;
        }
        case CP_PAGE_SOUND:
        {
            uint8_t vol = audio_get_volume();
            cp_draw_detail_row(ox + 22, y, rw, "Audio Driver (SB16)",
                               audio_is_initialized() ? "Ready and Enabled" : "Not found",
                               audio_is_initialized() ? 0xFF1F6E43 : 0xFF9B2C2C);
            y += 28;
            snprintf(buf, sizeof(buf), "%%%u %s", vol, vol == 0 ? "(Muted)" : "");
            cp_draw_detail_row(ox + 22, y, rw, "Master Volume", buf, 0xFF102A43);
            y += 32;

            graphics_fill_rect(ox + 22, y, 280, 16, 0xFFE2E8F0);
            graphics_draw_rect(ox + 22, y, 280, 16, 0xFF94A3B8);
            graphics_fill_rect(ox + 24, y + 2, (uint32_t)vol * 276U / 100U, 12, 0xFF2B79B5);
            y += 30;

            widgets_draw_button(ox + 22, y, 80, 28, "-10%", WIDGET_STATE_NORMAL);
            widgets_draw_button(ox + 112, y, 80, 28, "+10%", WIDGET_STATE_NORMAL);
            widgets_draw_button(ox + 202, y, 100, 28, vol == 0 ? "Unmute" : "Mute", WIDGET_STATE_NORMAL);

            widgets_draw_button(ox + 22, by + 308, 120, 28, "<- Back", WIDGET_STATE_NORMAL);
            return;
        }
        case CP_PAGE_POWER:
        {
            cp_draw_detail_row(ox + 22, y, rw, "Power Plan", "Dengeli (ACPI / QEMU)", 0xFF1F6E43);
            y += 28;
            cp_draw_detail_row(ox + 22, y, rw, "Action", "Safe restart or shut down", 0xFF334E68);
            y += 38;
            widgets_draw_button(ox + 22, y, 148, 30, "Restart", WIDGET_STATE_NORMAL);
            widgets_draw_button(ox + 182, y, 148, 30, "Shut Down", WIDGET_STATE_NORMAL);
            widgets_draw_button(ox + 22, by + 308, 120, 28, "<- Back", WIDGET_STATE_NORMAL);
            return;
        }
        case CP_PAGE_NETWORK:
        {
            const net_device_t* dev = net_get_device();
            int up = net_is_link_up();
            cp_draw_detail_row(ox + 22, y, rw, "Network Adapter",
                               (dev != NULL && dev->present) ? "Ethernet (RTL8139 / E1000)" : "None",
                               0xFF102A43);
            y += 26;
            cp_draw_detail_row(ox + 22, y, rw, "Connection Status",
                               up ? "Connected" : "Disconnected",
                               up ? 0xFF1F6E43 : 0xFF9B2C2C);
            y += 26;
            cp_draw_detail_row(ox + 22, y, rw, "IPv4 Adresi", up ? "10.0.2.15 (QEMU NAT)" : "-", 0xFF102A43);
            y += 36;
            widgets_draw_button(ox + 22, y, 130, 28, "Connect", WIDGET_STATE_NORMAL);
            widgets_draw_button(ox + 162, y, 150, 28, "Disconnect", WIDGET_STATE_NORMAL);
            widgets_draw_button(ox + 22, by + 308, 120, 28, "<- Back", WIDGET_STATE_NORMAL);
            return;
        }
        case CP_PAGE_DEVICES:
        {
            cp_draw_detail_row(ox + 22, y, rw, "Processor", "x86_64 Uzun Mod (64-bit)", 0xFF102A43); y += 26;
            cp_draw_detail_row(ox + 22, y, rw, "Depolama", ata_is_present() ? "ATA IDE (C: Mounted)" : "No ATA", 0xFF102A43); y += 26;
            cp_draw_detail_row(ox + 22, y, rw, "Audio Device", audio_is_initialized() ? "Sound Blaster 16" : "None", 0xFF102A43); y += 26;
            cp_draw_detail_row(ox + 22, y, rw, "Network Card", net_is_link_up() ? "Ethernet (Aktif)" : "Ethernet (Pasif)", 0xFF102A43); y += 26;
            cp_draw_detail_row(ox + 22, y, rw, "Input Devices", "PS/2 Klavye & Fare", 0xFF102A43); y += 26;
            cp_draw_detail_row(ox + 22, y, rw, "Display", "Framebuffer GUI Kompozitor", 0xFF102A43);
            widgets_draw_button(ox + 22, by + 308, 120, 28, "<- Back", WIDGET_STATE_NORMAL);
            widgets_draw_button(ox + 152, by + 308, 150, 28, "Task Manager", WIDGET_STATE_NORMAL);
            return;
        }
        case CP_PAGE_SERVICES:
        {
            cp_draw_detail_row(ox + 22, y, rw, "Scheduler", "Running", 0xFF1F6E43); y += 26;
            cp_draw_detail_row(ox + 22, y, rw, "Memory Manager (PMM/Heap)", "Running", 0xFF1F6E43); y += 26;
            cp_draw_detail_row(ox + 22, y, rw, "Virtual File System (VFS)", "Running", 0xFF1F6E43); y += 26;
            cp_draw_detail_row(ox + 22, y, rw, "GUI Kompozitor", "Running", 0xFF1F6E43); y += 26;
            cp_draw_detail_row(ox + 22, y, rw, "Recycle Bin Service", "Running", 0xFF1F6E43); y += 26;
            cp_draw_detail_row(ox + 22, y, rw, "Audio / SB16 Service",
                               audio_is_initialized() ? "Running" : "Beklemede",
                               audio_is_initialized() ? 0xFF1F6E43 : 0xFF9B5A00);
            widgets_draw_button(ox + 22, by + 308, 120, 28, "<- Back", WIDGET_STATE_NORMAL);
            widgets_draw_button(ox + 152, by + 308, 150, 28, "Task Manager", WIDGET_STATE_NORMAL);
            return;
        }
        case CP_PAGE_EVENTS:
        case CP_PAGE_SCHEDULER:
        {
            snprintf(buf, sizeof(buf), "%llu tick", (unsigned long long)scheduler_get_ticks());
            cp_draw_detail_row(ox + 22, y, rw, "Scheduler Ticks", buf, 0xFF102A43); y += 26;
            snprintf(buf, sizeof(buf), "%llu", (unsigned long long)scheduler_get_context_switches());
            cp_draw_detail_row(ox + 22, y, rw, "Context Switches", buf, 0xFF102A43); y += 26;
            snprintf(buf, sizeof(buf), "%u surec", process_get_count());
            cp_draw_detail_row(ox + 22, y, rw, "Aktif Surecler", buf, 0xFF102A43); y += 26;
            snprintf(buf, sizeof(buf), "%u is parcacigi", thread_get_count());
            cp_draw_detail_row(ox + 22, y, rw, "Threads", buf, 0xFF102A43); y += 26;
            snprintf(buf, sizeof(buf), "%u items", recycle_bin_get_count());
            cp_draw_detail_row(ox + 22, y, rw, "Recycle Bin", buf, 0xFF102A43);
            widgets_draw_button(ox + 22, by + 308, 120, 28, "<- Back", WIDGET_STATE_NORMAL);
            widgets_draw_button(ox + 152, by + 308, 150, 28, "Task Manager", WIDGET_STATE_NORMAL);
            return;
        }
        case CP_PAGE_SYSTEM:
        {
            uint64_t total_mb = (pmm_get_total_pages() * 4096ULL) / (1024ULL * 1024ULL);
            uint64_t free_mb = (pmm_get_free_pages() * 4096ULL) / (1024ULL * 1024ULL);
            cp_draw_detail_row(ox + 22, y, rw, "Operating System", "GOROS 2.4 (x86_64)", 0xFF102A43); y += 26;
            snprintf(buf, sizeof(buf), "%llu MB total / %llu MB free",
                     (unsigned long long)total_mb, (unsigned long long)free_mb);
            cp_draw_detail_row(ox + 22, y, rw, "Yuklu RAM", buf, 0xFF102A43); y += 26;
            snprintf(buf, sizeof(buf), "%u processes / %u threads", process_get_count(), thread_get_count());
            cp_draw_detail_row(ox + 22, y, rw, "Running Tasks", buf, 0xFF102A43); y += 26;
            cp_draw_detail_row(ox + 22, y, rw, "Session User", security_current_user(), 0xFF102A43);
            widgets_draw_button(ox + 22, by + 308, 120, 28, "<- Back", WIDGET_STATE_NORMAL);
            widgets_draw_button(ox + 152, by + 308, 150, 28, "Task Manager", WIDGET_STATE_NORMAL);
            widgets_draw_button(ox + 312, by + 308, 120, 28, "Settings", WIDGET_STATE_NORMAL);
            return;
        }
        case CP_PAGE_USERS:
        {
            cp_draw_detail_row(ox + 22, y, rw, "Active User", security_current_user(), 0xFF102A43); y += 26;
            snprintf(buf, sizeof(buf), "%u", security_get_user_count());
            cp_draw_detail_row(ox + 22, y, rw, "Registered Users", buf, 0xFF102A43);
            widgets_draw_button(ox + 22, by + 308, 120, 28, "<- Back", WIDGET_STATE_NORMAL);
            return;
        }
        default:
        {
            cp_draw_detail_row(ox + 22, y, rw, "Kategori", it->title, 0xFF102A43); y += 26;
            cp_draw_detail_row(ox + 22, y, rw, "Description", it->detail, 0xFF334E68); y += 26;
            cp_draw_detail_row(ox + 22, y, rw, "Status", "Enabled", 0xFF1F6E43);
            widgets_draw_button(ox + 22, by + 308, 120, 28, "<- Back", WIDGET_STATE_NORMAL);
            widgets_draw_button(ox + 152, by + 308, 130, 28, "Open Settings", WIDGET_STATE_NORMAL);
            return;
        }
    }
}

static void cp_draw(gui_window_t* window)
{
    cp_state_t* st = (cp_state_t*)window->user_data;
    if (st == NULL) return;

    int32_t ox = window->x;
    int32_t oy = window->y + GUI_TITLEBAR_HEIGHT;
    uint32_t w = window->width;
    uint32_t h = window->height - GUI_TITLEBAR_HEIGHT;

    /* Ust koyu Windows Denetim Masasi adres cubugu */
    graphics_fill_rect(ox, oy, w, CP_TOPBAR_H, 0xFF1F1F1F);
    widgets_draw_button(ox + 8, oy + 6, 26, 22, "<", WIDGET_STATE_NORMAL);

    uint32_t crumb_w = (w > 240) ? (w - 236) : 120;
    graphics_fill_rect(ox + 40, oy + 6, crumb_w, 22, 0xFF2B2B2B);
    graphics_draw_rect(ox + 40, oy + 6, crumb_w, 22, 0xFF4A4A4A);
    const char* crumb = (st->detail_index >= 0 && st->detail_index < CP_ITEM_COUNT)
                            ? cp_items[st->detail_index].title
                            : "Control Panel > All Control Panel Items";
    graphics_draw_string(ox + 48, oy + 13, crumb, 0xFFEAEAEA, 0, 1);

    /* Sag ust arama kutusu */
    int32_t sx = ox + (int32_t)w - 188;
    graphics_fill_rect(sx, oy + 6, 178, 22, 0xFF2B2B2B);
    graphics_draw_rect(sx, oy + 6, 178, 22, st->search[0] ? 0xFF4CA8E0 : 0xFF4A4A4A);
    graphics_draw_string(sx + 8, oy + 13,
                         st->search[0] ? st->search : "Search Control Panel",
                         st->search[0] ? 0xFFFFFFFF : 0xFF9A9A9A, 0, 1);

    /* Beyaz ana govde */
    int32_t by = oy + CP_TOPBAR_H;
    uint32_t bh = (h > CP_TOPBAR_H) ? (h - CP_TOPBAR_H) : 100;
    graphics_fill_rect(ox, by, w, bh, 0xFFFFFFFF);

    if (st->detail_index >= 0 && st->detail_index < CP_ITEM_COUNT)
    {
        cp_draw_detail_page(ox, by, w, &cp_items[st->detail_index]);
        return;
    }

    graphics_draw_string(ox + 18, by + 12, "Adjust your computer's settings", 0xFF003399, 0, 1);
    graphics_draw_string(ox + (int32_t)w - 190, by + 12, "View by: Large icons", 0xFF5A6570, 0, 1);

    int filtered[CP_ITEM_COUNT];
    int count = cp_collect_filtered(st, filtered, CP_ITEM_COUNT);

    uint32_t col_w = (w > 40) ? ((w - 32) / CP_COLS) : 160;
    int32_t gy0 = by + CP_SUBHDR_H + 14;
    for (int i = 0; i < count; i++)
    {
        int row = i / CP_COLS;
        int col = i % CP_COLS;
        int32_t ix = ox + 16 + col * (int32_t)col_w;
        int32_t iy = gy0 + row * CP_ROW_H - st->scroll;
        if (iy < by + CP_SUBHDR_H || iy + 26 > by + (int32_t)bh) continue;

        const cp_item_t* it = &cp_items[filtered[i]];
        cp_draw_item_icon(ix, iy, it);
        graphics_draw_string(ix + 28, iy + 6, it->title, 0xFF0066CC, 0, 1);
    }

    /* Alt durum cubugu */
    char foot[64];
    snprintf(foot, sizeof(foot), "%d items  |  Scroll with wheel", count);
    graphics_draw_string(ox + 18, by + (int32_t)bh - 16, foot, 0xFF627D98, 0, 1);
}

static void cp_scroll(gui_window_t* window, int32_t x, int32_t y, int8_t wheel)
{
    GOROS_UNUSED(x);
    GOROS_UNUSED(y);
    cp_state_t* st = (cp_state_t*)window->user_data;
    if (st == NULL || st->detail_index >= 0) return;

    int filtered[CP_ITEM_COUNT];
    int count = cp_collect_filtered(st, filtered, CP_ITEM_COUNT);
    int rows = (count + CP_COLS - 1) / CP_COLS;
    int32_t max_scroll = rows * CP_ROW_H - 280;
    if (max_scroll < 0) max_scroll = 0;

    st->scroll -= (int)wheel * 36;
    if (st->scroll < 0) st->scroll = 0;
    if (st->scroll > max_scroll) st->scroll = max_scroll;
    compositor_invalidate();
}

static void cp_mouse(gui_window_t* window, int32_t x, int32_t y, uint8_t buttons)
{
    if ((buttons & MOUSE_BUTTON_LEFT) == 0) return;
    cp_state_t* st = (cp_state_t*)window->user_data;
    if (st == NULL) return;
    uint32_t w = window->width;

    /* Geri ok */
    if (widgets_point_in_rect(x, y, 8, 6, 26, 22))
    {
        st->detail_index = -1;
        compositor_invalidate();
        return;
    }

    int32_t by = CP_TOPBAR_H;
    if (st->detail_index >= 0 && st->detail_index < CP_ITEM_COUNT)
    {
        const cp_item_t* it = &cp_items[st->detail_index];

        /* Ortak Geri Don butonu */
        if (widgets_point_in_rect(x, y, 22, by + 308, 120, 28))
        {
            st->detail_index = -1;
            compositor_invalidate();
            return;
        }

        switch (it->page)
        {
            case CP_PAGE_DISK:
                if (widgets_point_in_rect(x, y, 152, by + 308, 140, 28))
                    explorer_open_path("/C");
                else if (widgets_point_in_rect(x, y, 302, by + 308, 140, 28))
                    explorer_open_path("computer://");
                break;
            case CP_PAGE_SOUND:
            {
                int32_t sy = by + 170;
                uint8_t vol = audio_get_volume();
                if (widgets_point_in_rect(x, y, 22, sy, 80, 28))
                {
                    uint8_t nv = vol >= 10 ? (uint8_t)(vol - 10) : 0;
                    audio_set_volume(nv);
                    if (nv > 0) audio_play_notification();
                }
                else if (widgets_point_in_rect(x, y, 112, sy, 80, 28))
                {
                    uint8_t nv = vol <= 90 ? (uint8_t)(vol + 10) : 100;
                    audio_set_volume(nv);
                    if (nv > 0) audio_play_notification();
                }
                else if (widgets_point_in_rect(x, y, 202, sy, 100, 28))
                {
                    uint8_t nv = (vol == 0) ? 75 : 0;
                    audio_set_volume(nv);
                    if (nv > 0) audio_play_notification();
                }
                break;
            }
            case CP_PAGE_POWER:
            {
                int32_t py = by + 146;
                if (widgets_point_in_rect(x, y, 22, py, 148, 30))
                    power_reboot();
                else if (widgets_point_in_rect(x, y, 182, py, 148, 30))
                    power_shutdown();
                break;
            }
            case CP_PAGE_NETWORK:
            {
                int32_t ny = by + 168;
                if (widgets_point_in_rect(x, y, 22, ny, 130, 28))
                    net_set_link_up(1);
                else if (widgets_point_in_rect(x, y, 162, ny, 150, 28))
                    net_set_link_up(0);
                break;
            }
            case CP_PAGE_DEVICES:
            case CP_PAGE_SERVICES:
            case CP_PAGE_EVENTS:
            case CP_PAGE_SCHEDULER:
                if (widgets_point_in_rect(x, y, 152, by + 308, 150, 28))
                    taskmanager_open();
                break;
            case CP_PAGE_SYSTEM:
                if (widgets_point_in_rect(x, y, 152, by + 308, 150, 28))
                    taskmanager_open();
                else if (widgets_point_in_rect(x, y, 312, by + 308, 120, 28))
                    settings_open();
                break;
            case CP_PAGE_INFO:
                if (widgets_point_in_rect(x, y, 152, by + 308, 130, 28))
                    settings_open();
                break;
            default:
                break;
        }
        compositor_invalidate();
        return;
    }

    int filtered[CP_ITEM_COUNT];
    int count = cp_collect_filtered(st, filtered, CP_ITEM_COUNT);
    uint32_t col_w = (w > 40) ? ((w - 32) / CP_COLS) : 160;
    int32_t gy0 = by + CP_SUBHDR_H + 14;

    if (y >= gy0 && x >= 16)
    {
        int col = (x - 16) / (int32_t)col_w;
        int row = (y - gy0 + st->scroll) / CP_ROW_H;
        int idx = row * CP_COLS + col;
        if (col >= 0 && col < CP_COLS && row >= 0 && idx >= 0 && idx < count)
        {
            int item_idx = filtered[idx];
            switch (cp_items[item_idx].action)
            {
                case CP_ACT_SETTINGS: settings_open(); break;
                case CP_ACT_EXPLORER: explorer_open(); break;
                case CP_ACT_TASKMGR:  taskmanager_open(); break;
                case CP_ACT_BROWSER:  browser_open(); break;
                case CP_ACT_COMPUTER: explorer_open_path("computer://"); break;
                case CP_ACT_TRASH:    explorer_open_path("trash://"); break;
                case CP_ACT_TERMINAL: terminal_open(); break;
                default:              st->detail_index = item_idx; break;
            }
            compositor_invalidate();
        }
    }
}

static void cp_key(gui_window_t* window, char key)
{
    cp_state_t* st = (cp_state_t*)window->user_data;
    if (st == NULL) return;
    if (key == 27)
    {
        if (st->detail_index >= 0) st->detail_index = -1;
        else st->search[0] = '\0';
    }
    else if (key == '\b' || key == 127)
    {
        size_t len = strlen(st->search);
        if (len > 0) st->search[len - 1] = '\0';
        st->scroll = 0;
    }
    else if (key >= 32 && key <= 126)
    {
        size_t len = strlen(st->search);
        if (len + 1 < sizeof(st->search))
        {
            st->search[len] = key;
            st->search[len + 1] = '\0';
            st->detail_index = -1;
            st->scroll = 0;
        }
    }
    compositor_invalidate();
}

static void cp_close(gui_window_t* window)
{
    kfree(window->user_data);
    window->user_data = NULL;
}

gui_window_t* controlpanel_open_item(const char* title)
{
    gui_window_t* window = controlpanel_open();
    if (window == NULL || title == NULL || window->user_data == NULL)
        return window;

    cp_state_t* st = (cp_state_t*)window->user_data;
    for (int i = 0; i < CP_ITEM_COUNT; i++)
    {
        if (cp_str_ci_contains(cp_items[i].title, title))
        {
            st->detail_index = i;
            break;
        }
    }
    compositor_invalidate();
    return window;
}

gui_window_t* controlpanel_open(void)
{
    cp_state_t* st = (cp_state_t*)kcalloc(1, sizeof(*st));
    if (st == NULL) return NULL;
    st->detail_index = -1;

    gui_window_t* window = window_create("Control Panel", 110, 68, 800, 440, cp_draw);
    if (window == NULL)
    {
        kfree(st);
        return NULL;
    }
    window->user_data = st;
    window->on_mouse = cp_mouse;
    window->on_key = cp_key;
    window->on_scroll = cp_scroll;
    window->on_close = cp_close;
    return window;
}
