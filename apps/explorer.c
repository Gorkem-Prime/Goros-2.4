#include "kernel.h"
#include "elf64.h"
#include "pe64.h"
#include "clr.h"
#include "recycle_bin.h"
#include "usb.h"
#include "zip_extract.h"

/* GOROS 2.4 Dosya Gezgini (Thunar tarzi gelismis surum):
 *  - Ust menu cubugu (Dosya, Duzen, Gorunum, Git, Yer Imi, Yardim)
 *  - Arac cubugu (Geri, Ileri, Yukari, Baslangic, Adres cubugu, Arama)
 *  - Sol yan panel (Yerler, Yer Imleri, Aygitlar, Ag)
 *  - Masaustu ogeleri (Bilgisayar, Belgeler, Masaustu, Geri Donusum) ozel piksel logolarla
 *  - Simge (Izgara) ve Liste gorunumleri, siralama, gizli dosya filtresi, pano (Kes/Kopyala/Yapistir)
 */

#define EXPLORER_MAX_ENTRIES     96
#define EXPLORER_ROW_HEIGHT      26
#define EXPLORER_GRID_CELL_W     100
#define EXPLORER_GRID_CELL_H     84
#define EXPLORER_MENUBAR_H       22
#define EXPLORER_TOOLBAR_H       34
#define EXPLORER_STATUSBAR_H     22
#define EXPLORER_SIDEBAR_W       156
#define EXPLORER_HISTORY_MAX     16
#define EXPLORER_BOOKMARKS_MAX   6
#define EXPLORER_RECENT_MAX      8
#define VIEWER_BUFFER_SIZE       4096

#define VPATH_COMPUTER           "computer://"
#define VPATH_TRASH              "trash://"
#define VPATH_RECENT             "recent://"
#define VPATH_NETWORK            "network://"

typedef enum
{
    EXP_VIEW_ICON = 0,
    EXP_VIEW_LIST = 1
} explorer_view_mode_t;

typedef enum
{
    EXP_SORT_NAME = 0,
    EXP_SORT_SIZE = 1
} explorer_sort_mode_t;

typedef enum
{
    EXP_ITEM_VFS_DIR = 0,
    EXP_ITEM_VFS_FILE,
    EXP_ITEM_VIRTUAL_COMPUTER,
    EXP_ITEM_VIRTUAL_DRIVE,
    EXP_ITEM_VIRTUAL_HOME,
    EXP_ITEM_VIRTUAL_DESKTOP,
    EXP_ITEM_VIRTUAL_DOCS,
    EXP_ITEM_VIRTUAL_TRASH,
    EXP_ITEM_VIRTUAL_NETWORK,
    EXP_ITEM_TRASH_ENTRY
} explorer_item_kind_t;

typedef struct
{
    char name[VFS_NAME_MAX];
    char target[VFS_PATH_MAX];
    uint64_t size;
    explorer_item_kind_t kind;
    int trash_index;
} explorer_item_t;

typedef struct
{
    char label[24];
    char path[VFS_PATH_MAX];
    int used;
} explorer_bookmark_t;

typedef struct
{
    char path[VFS_PATH_MAX];
    char address[VFS_PATH_MAX];
    char search[64];
    char status_msg[96];

    int address_editing;
    int search_active;
    int selected;
    int last_click_index;
    uint64_t last_click_tick;
    int scroll;

    explorer_view_mode_t view_mode;
    explorer_sort_mode_t sort_mode;
    int show_hidden;

    int active_menu;         /* -1 kapali, 0..5 ust menu */
    int context_menu_open;
    int32_t context_menu_x;
    int32_t context_menu_y;

    char history[EXPLORER_HISTORY_MAX][VFS_PATH_MAX];
    int history_count;
    int history_pos;

    explorer_bookmark_t bookmarks[EXPLORER_BOOKMARKS_MAX];
    char recent[EXPLORER_RECENT_MAX][VFS_PATH_MAX];
    int recent_count;

    char clip_path[VFS_PATH_MAX];
    int clip_is_cut;
    int clip_valid;

    int picker_mode;
    void (*picker_on_select)(const char* path);
    gui_window_t* self_window;
} explorer_state_t;

typedef struct
{
    char path[VFS_PATH_MAX];
    char content[VIEWER_BUFFER_SIZE + 1];
    uint32_t length;
    uint32_t scroll;
    int binary;
} file_viewer_state_t;

typedef struct
{
    const char* title;
    int32_t x;
    int32_t w;
} menu_header_t;

static const menu_header_t explorer_menus[] =
{
    { "File",   6,   46 },
    { "Edit",   52,  46 },
    { "View", 98,  58 },
    { "Go",     156, 36 },
    { "Yer Imi", 192, 58 },
    { "Help",  250, 52 }
};
#define EXPLORER_MENU_COUNT ((int)GOROS_ARRAY_SIZE(explorer_menus))

static explorer_item_t explorer_items_buf[EXPLORER_MAX_ENTRIES];

static void file_viewer_scroll(gui_window_t* window, int32_t x, int32_t y, int8_t wheel);
static void explorer_navigate(explorer_state_t* state, const char* path, int push_history);

/* ==================== Yardimci Metin/Yol Fonksiyonlari ==================== */

static int explorer_has_ext_ci(const char* path, const char* ext)
{
    if (path == NULL || ext == NULL) return 0;
    size_t plen = strlen(path);
    size_t elen = strlen(ext);
    if (plen < elen) return 0;
    const char* tail = path + plen - elen;
    for (size_t i = 0; i < elen; i++)
    {
        char a = tail[i];
        char b = ext[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
        if (a != b) return 0;
    }
    return 1;
}

static int explorer_is_elf_path(const char* path) { return explorer_has_ext_ci(path, ".elf"); }
static int explorer_is_exe_path(const char* path) { return explorer_has_ext_ci(path, ".exe"); }

static int explorer_str_ci_contains(const char* haystack, const char* needle)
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

static int explorer_str_ci_cmp(const char* a, const char* b)
{
    while (*a && *b)
    {
        char ca = *a++;
        char cb = *b++;
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca + 32);
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb + 32);
        if (ca != cb) return (int)(unsigned char)ca - (int)(unsigned char)cb;
    }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

static int explorer_is_virtual(const char* path)
{
    if (path == NULL) return 0;
    return strcmp(path, VPATH_COMPUTER) == 0 ||
           strcmp(path, VPATH_TRASH) == 0 ||
           strcmp(path, VPATH_RECENT) == 0 ||
           strcmp(path, VPATH_NETWORK) == 0;
}

static const char* explorer_base_name(const char* path)
{
    if (path == NULL || path[0] == '\0') return "Folder";
    if (strcmp(path, "/") == 0) return "/";
    if (strcmp(path, VPATH_COMPUTER) == 0) return "This PC";
    if (strcmp(path, VPATH_TRASH) == 0) return "Recycle Bin";
    if (strcmp(path, VPATH_RECENT) == 0) return "Recent";
    if (strcmp(path, VPATH_NETWORK) == 0) return "Network";
    const char* last = path;
    for (const char* p = path; *p; p++)
        if (*p == '/' && p[1] != '\0') last = p + 1;
    return last;
}

static const char* explorer_docs_path(void)
{
    if (vfs_lookup("/C/Users/GOROS/Documents") != NULL)
        return "/C/Users/GOROS/Documents";
    if (vfs_lookup("/Home/Documents") != NULL)
        return "/Home/Documents";
    return "/Home";
}

static void explorer_parent_path(const char* path, char* out, size_t out_size)
{
    if (out_size == 0) return;
    if (path == NULL || path[0] == '\0' || strcmp(path, "/") == 0 ||
        strcmp(path, VPATH_COMPUTER) == 0)
    {
        strncpy(out, VPATH_COMPUTER, out_size - 1);
        out[out_size - 1] = '\0';
        return;
    }
    if (explorer_is_virtual(path))
    {
        strncpy(out, VPATH_COMPUTER, out_size - 1);
        out[out_size - 1] = '\0';
        return;
    }

    strncpy(out, path, out_size - 1);
    out[out_size - 1] = '\0';
    size_t length = strlen(out);
    while (length > 1 && out[length - 1] != '/')
        length--;
    if (length > 1)
        length--;
    out[length] = '\0';
    if (out[0] == '\0')
        strcpy(out, "/");
}

static void explorer_join_path(const char* dir, const char* name, char* out, size_t out_size)
{
    if (out_size == 0) return;
    if (strcmp(dir, "/") == 0)
        snprintf(out, out_size, "/%s", name);
    else
        snprintf(out, out_size, "%s/%s", dir, name);
}

static void explorer_path_to_display(const char* internal, char* output, size_t output_size)
{
    if (output_size == 0) return;
    output[0] = '\0';
    if (internal == NULL || internal[0] == '\0') return;

    if (strcmp(internal, VPATH_COMPUTER) == 0) { snprintf(output, output_size, "This PC"); return; }
    if (strcmp(internal, VPATH_TRASH) == 0)    { snprintf(output, output_size, "Recycle Bin"); return; }
    if (strcmp(internal, VPATH_RECENT) == 0)   { snprintf(output, output_size, "Recent Files"); return; }
    if (strcmp(internal, VPATH_NETWORK) == 0)  { snprintf(output, output_size, "Network / Browse"); return; }

    const char* cursor = internal;
    if (strncmp(internal, "/C", 2) == 0 && (internal[2] == '\0' || internal[2] == '/'))
    {
        size_t used = (size_t)snprintf(output, output_size, "C:\\");
        cursor = internal + 2;
        while (*cursor == '/') cursor++;
        while (*cursor != '\0' && used + 1 < output_size)
        {
            output[used++] = (*cursor == '/') ? '\\' : *cursor;
            cursor++;
        }
        output[used] = '\0';
        return;
    }

    if (strncmp(internal, "/Home", 5) == 0 && (internal[5] == '\0' || internal[5] == '/'))
    {
        size_t used = (size_t)snprintf(output, output_size, "GOROS:\\");
        cursor = internal + 5;
        while (*cursor == '/') cursor++;
        while (*cursor != '\0' && used + 1 < output_size)
        {
            output[used++] = (*cursor == '/') ? '\\' : *cursor;
            cursor++;
        }
        output[used] = '\0';
        return;
    }

    size_t used = 0;
    while (*cursor != '\0' && used + 1 < output_size)
    {
        output[used++] = (*cursor == '/') ? '\\' : *cursor;
        cursor++;
    }
    output[used] = '\0';
}

static int explorer_display_to_path(const explorer_state_t* state,
                                    const char* display, char* output, size_t output_size)
{
    if (state == NULL || display == NULL || output == NULL || output_size < 2)
        return 0;

    char input[VFS_PATH_MAX];
    size_t length = 0;
    while (display[length] != '\0' && length + 1 < sizeof(input))
    {
        input[length] = display[length];
        length++;
    }
    input[length] = '\0';

    size_t first = 0;
    while (input[first] == ' ' || input[first] == '\t') first++;
    while (length > first && (input[length - 1] == ' ' || input[length - 1] == '\t'))
        input[--length] = '\0';

    const char* tail = input + first;
    if (explorer_str_ci_cmp(tail, "this pc") == 0 || explorer_str_ci_cmp(tail, "computer") == 0)
    {
        strncpy(output, VPATH_COMPUTER, output_size - 1);
        output[output_size - 1] = '\0';
        return 1;
    }
    if (explorer_str_ci_cmp(tail, "recycle bin") == 0 || explorer_str_ci_cmp(tail, "trash") == 0)
    {
        strncpy(output, VPATH_TRASH, output_size - 1);
        output[output_size - 1] = '\0';
        return 1;
    }
    if (explorer_str_ci_cmp(tail, "network") == 0 || explorer_str_ci_cmp(tail, "network") == 0)
    {
        strncpy(output, VPATH_NETWORK, output_size - 1);
        output[output_size - 1] = '\0';
        return 1;
    }
    if (explorer_str_ci_cmp(tail, "recent") == 0 || explorer_str_ci_cmp(tail, "recent") == 0)
    {
        strncpy(output, VPATH_RECENT, output_size - 1);
        output[output_size - 1] = '\0';
        return 1;
    }

    size_t used = 0;
    if ((tail[0] == 'C' || tail[0] == 'c') && tail[1] == ':')
    {
        if (output_size < 3) return 0;
        output[used++] = '/'; output[used++] = 'C';
        tail += 2;
    }
    else if ((tail[0] == 'G' || tail[0] == 'g') &&
             (tail[1] == 'O' || tail[1] == 'o') &&
             (tail[2] == 'R' || tail[2] == 'r') &&
             (tail[3] == 'O' || tail[3] == 'o') &&
             (tail[4] == 'S' || tail[4] == 's') && tail[5] == ':')
    {
        if (output_size < 6) return 0;
        memcpy(output, "/Home", 5); used = 5;
        tail += 6;
    }
    else if (*tail == '/')
    {
        output[used++] = '/';
        tail++;
    }
    else if (!explorer_is_virtual(state->path))
    {
        size_t base_len = strlen(state->path);
        if (base_len + 1 >= output_size) return 0;
        memcpy(output, state->path, base_len);
        used = base_len;
        if (used > 1) output[used++] = '/';
    }
    else
    {
        output[used++] = '/';
    }

    while (*tail == '/' || *tail == '\\') tail++;
    if (*tail != '\0' && used > 0 && output[used - 1] != '/')
        output[used++] = '/';
    while (*tail != '\0' && used + 1 < output_size)
    {
        char c = *tail++;
        if (c == '\\') c = '/';
        if (c == '/' && (used == 0 || output[used - 1] == '/')) continue;
        output[used++] = c;
    }
    output[used] = '\0';
    if (used == 0) strcpy(output, "/");
    return 1;
}

static void explorer_sync_address(explorer_state_t* state)
{
    explorer_path_to_display(state->path, state->address, sizeof(state->address));
}

static void explorer_set_status(explorer_state_t* state, const char* msg)
{
    if (state == NULL || msg == NULL) return;
    strncpy(state->status_msg, msg, sizeof(state->status_msg) - 1);
    state->status_msg[sizeof(state->status_msg) - 1] = '\0';
}

static void explorer_add_recent(explorer_state_t* state, const char* path)
{
    if (state == NULL || path == NULL || path[0] == '\0') return;
    if (strcmp(path, VPATH_RECENT) == 0 || strcmp(path, VPATH_NETWORK) == 0) return;

    for (int i = 0; i < state->recent_count; i++)
    {
        if (strcmp(state->recent[i], path) == 0)
        {
            for (int j = i; j > 0; j--)
                strcpy(state->recent[j], state->recent[j - 1]);
            strncpy(state->recent[0], path, VFS_PATH_MAX - 1);
            state->recent[0][VFS_PATH_MAX - 1] = '\0';
            return;
        }
    }

    int limit = (state->recent_count < EXPLORER_RECENT_MAX) ? state->recent_count : (EXPLORER_RECENT_MAX - 1);
    for (int j = limit; j > 0; j--)
        strcpy(state->recent[j], state->recent[j - 1]);
    strncpy(state->recent[0], path, VFS_PATH_MAX - 1);
    state->recent[0][VFS_PATH_MAX - 1] = '\0';
    if (state->recent_count < EXPLORER_RECENT_MAX)
        state->recent_count++;
}

static void explorer_format_size(uint64_t bytes, char* out, size_t out_size)
{
    if (bytes >= 1024ULL * 1024ULL)
        snprintf(out, out_size, "%llu MB", (unsigned long long)(bytes / (1024ULL * 1024ULL)));
    else if (bytes >= 1024ULL)
        snprintf(out, out_size, "%llu KB", (unsigned long long)(bytes / 1024ULL));
    else
        snprintf(out, out_size, "%llu B", (unsigned long long)bytes);
}

/* ==================== Piksel Logo Cizimleri (16x16 & 36x36) ==================== */

static void icon_draw_computer_sm(int32_t x, int32_t y)
{
    graphics_fill_rect(x + 1, y + 2, 14, 10, 0xFF2B4154);
    graphics_fill_rect(x + 2, y + 3, 12, 8,  0xFF3DA5D9);
    graphics_fill_rect(x + 3, y + 4, 5,  2,  0xFF9BE1FB);
    graphics_fill_rect(x + 6, y + 12, 4, 2,  0xFF5A6D7E);
    graphics_fill_rect(x + 4, y + 14, 8, 1,  0xFF3E4F5E);
}

static void icon_draw_home_sm(int32_t x, int32_t y)
{
    /* Cati */
    for (int i = 0; i < 6; i++)
        graphics_fill_rect(x + 7 - i, y + 2 + i, 2 + i * 2, 1, 0xFFD9643A);
    /* Duvar ve kapi */
    graphics_fill_rect(x + 3, y + 8, 10, 6, 0xFFF3E9D2);
    graphics_draw_rect(x + 3, y + 8, 10, 6, 0xFF9A7B56);
    graphics_fill_rect(x + 7, y + 10, 3, 4, 0xFF7B4F2C);
}

static void icon_draw_desktop_sm(int32_t x, int32_t y)
{
    graphics_fill_rect(x + 1, y + 2, 14, 11, 0xFF1E3A5F);
    graphics_fill_rect(x + 2, y + 3, 12, 7,  0xFF4CA8E0);
    graphics_fill_rect(x + 2, y + 10, 12, 2, 0xFF1F2F40);
    graphics_fill_rect(x + 3, y + 4, 2, 2,   0xFFFFD166);
    graphics_fill_rect(x + 3, y + 7, 2, 2,   0xFFEAF7FF);
    graphics_fill_rect(x + 6, y + 13, 4, 2,  0xFF5A6D7E);
}

static void icon_draw_recent_sm(int32_t x, int32_t y)
{
    graphics_fill_rect(x + 3, y + 2, 10, 12, 0xFFEAF2F8);
    graphics_fill_rect(x + 2, y + 3, 12, 10, 0xFFEAF2F8);
    graphics_draw_rect(x + 3, y + 2, 10, 12, 0xFF5A7A95);
    graphics_fill_rect(x + 7, y + 4, 2, 5, 0xFF2B5B84);
    graphics_fill_rect(x + 7, y + 8, 4, 2, 0xFFD9643A);
}

static void icon_draw_trash_sm(int32_t x, int32_t y, int full)
{
    graphics_fill_rect(x + 5, y + 1, 6, 1, 0xFF5A6B78);
    graphics_fill_rect(x + 2, y + 2, 12, 2, 0xFF7D90A0);
    if (full)
        graphics_fill_rect(x + 4, y + 1, 8, 2, 0xFFFFE6A6);
    graphics_fill_rect(x + 3, y + 4, 10, 10, 0xFFB8C7D4);
    graphics_draw_rect(x + 3, y + 4, 10, 10, 0xFF5A6B78);
    graphics_fill_rect(x + 5, y + 6, 1, 6, 0xFF6B7F90);
    graphics_fill_rect(x + 8, y + 6, 1, 6, 0xFF6B7F90);
    graphics_fill_rect(x + 10, y + 6, 1, 6, 0xFF6B7F90);
}

static void icon_draw_drive_sm(int32_t x, int32_t y)
{
    graphics_fill_rect(x + 2, y + 4, 12, 9, 0xFFB8C4CE);
    graphics_draw_rect(x + 2, y + 4, 12, 9, 0xFF526270);
    graphics_fill_rect(x + 3, y + 5, 10, 3, 0xFFDCE4EA);
    graphics_fill_rect(x + 4, y + 10, 2, 2, 0xFF2ECC71);
    graphics_fill_rect(x + 8, y + 10, 4, 1, 0xFF526270);
}

static void icon_draw_network_sm(int32_t x, int32_t y)
{
    graphics_fill_rect(x + 4, y + 5, 8, 7, 0xFF6CB4E8);
    graphics_fill_rect(x + 2, y + 7, 12, 5, 0xFF6CB4E8);
    graphics_fill_rect(x + 5, y + 3, 6, 4, 0xFF8CCBF4);
    graphics_draw_rect(x + 2, y + 7, 12, 5, 0xFF2E6E9E);
    graphics_fill_rect(x + 3, y + 13, 10, 1, 0xFF4F7A9C);
}

static void icon_draw_folder_sm(int32_t x, int32_t y, uint32_t color_main, uint32_t color_tab)
{
    graphics_fill_rect(x + 1, y + 3, 6, 3, color_tab);
    graphics_fill_rect(x + 1, y + 5, 14, 9, color_main);
    graphics_draw_rect(x + 1, y + 5, 14, 9, 0xFF9E7B42);
    graphics_fill_rect(x + 2, y + 6, 12, 2, 0xFFFFEAB6);
}

static void icon_draw_file_sm(int32_t x, int32_t y, const char* name)
{
    graphics_fill_rect(x + 3, y + 1, 10, 14, 0xFFF7FAFC);
    graphics_draw_rect(x + 3, y + 1, 10, 14, 0xFF6E8BA3);
    graphics_fill_rect(x + 10, y + 1, 3, 3, 0xFFC5D5E4);
    if (explorer_is_exe_path(name) || explorer_is_elf_path(name))
    {
        graphics_fill_rect(x + 5, y + 6, 6, 6, explorer_is_exe_path(name) ? 0xFF2B6CB0 : 0xFF2E8B57);
        graphics_fill_rect(x + 6, y + 7, 4, 4, 0xFFEAF7FF);
    }
    else
    {
        graphics_fill_rect(x + 5, y + 5, 6, 1, 0xFF6E92B0);
        graphics_fill_rect(x + 5, y + 8, 6, 1, 0xFF6E92B0);
        graphics_fill_rect(x + 5, y + 11, 4, 1, 0xFF6E92B0);
    }
}

static void icon_draw_search_sm(int32_t x, int32_t y)
{
    graphics_draw_rect(x + 2, y + 2, 8, 8, 0xFF2C4860);
    graphics_draw_rect(x + 3, y + 3, 6, 6, 0xFF7CB7E2);
    graphics_draw_line(x + 9, y + 9, x + 13, y + 13, 0xFF2C4860);
    graphics_draw_line(x + 10, y + 9, x + 14, y + 13, 0xFF2C4860);
}

/* Buyuk (Thunar Tarzi ~44x38) Logolar */
static void icon_draw_folder_lg(int32_t x, int32_t y, const char* name)
{
    /* Golge */
    graphics_fill_rect(x + 4, y + 12, 42, 26, 0x33000000);
    /* Arka sekme */
    graphics_fill_rect(x + 2, y + 5, 18, 8, 0xFFDAB06A);
    graphics_draw_rect(x + 2, y + 5, 18, 8, 0xFFA67C3D);
    /* Govde */
    graphics_fill_rect(x + 2, y + 10, 42, 26, 0xFFF2D49B);
    graphics_draw_rect(x + 2, y + 10, 42, 26, 0xFFA67C3D);
    /* Ust parlama */
    graphics_fill_rect(x + 3, y + 11, 40, 3, 0xFFFFEFC9);

    /* Thunar tarzi amblemler */
    if (name != NULL)
    {
        if (explorer_str_ci_cmp(name, "Desktop") == 0 || explorer_str_ci_cmp(name, "Desktop") == 0)
        {
            graphics_fill_rect(x + 12, y + 16, 22, 14, 0xFF2B4154);
            graphics_fill_rect(x + 14, y + 18, 18, 9,  0xFF56B4E9);
            graphics_fill_rect(x + 14, y + 27, 18, 2,  0xFF1F2F40);
        }
        else if (explorer_str_ci_cmp(name, "Documents") == 0 || explorer_str_ci_cmp(name, "Documents") == 0)
        {
            graphics_fill_rect(x + 16, y + 15, 14, 17, 0xFFFFF8E8);
            graphics_draw_rect(x + 16, y + 15, 14, 17, 0xFF9C7A40);
            graphics_fill_rect(x + 19, y + 19, 8, 2, 0xFF9C7A40);
            graphics_fill_rect(x + 19, y + 23, 8, 2, 0xFF9C7A40);
            graphics_fill_rect(x + 19, y + 27, 5, 2, 0xFF9C7A40);
        }
        else if (explorer_str_ci_cmp(name, "Downloads") == 0 || explorer_str_ci_cmp(name, "Downloads") == 0)
        {
            graphics_draw_rect(x + 15, y + 15, 16, 16, 0xFF9C7A40);
            graphics_fill_rect(x + 21, y + 18, 4, 6, 0xFF8A6530);
            graphics_fill_rect(x + 18, y + 23, 10, 2, 0xFF8A6530);
            graphics_fill_rect(x + 20, y + 25, 6, 2, 0xFF8A6530);
            graphics_fill_rect(x + 22, y + 27, 2, 2, 0xFF8A6530);
        }
        else if (explorer_str_ci_cmp(name, "Music") == 0 || explorer_str_ci_cmp(name, "Music") == 0)
        {
            graphics_fill_rect(x + 20, y + 16, 10, 3, 0xFF8A6530);
            graphics_fill_rect(x + 20, y + 16, 2, 12, 0xFF8A6530);
            graphics_fill_rect(x + 28, y + 16, 2, 10, 0xFF8A6530);
            graphics_fill_rect(x + 16, y + 26, 6, 4,  0xFF8A6530);
            graphics_fill_rect(x + 24, y + 24, 6, 4,  0xFF8A6530);
        }
        else if (explorer_str_ci_cmp(name, "Pictures") == 0 || explorer_str_ci_cmp(name, "Pictures") == 0)
        {
            graphics_draw_rect(x + 14, y + 16, 18, 14, 0xFF8A6530);
            graphics_fill_rect(x + 16, y + 18, 4, 4, 0xFF8A6530);
            graphics_draw_line(x + 16, y + 28, x + 22, y + 22, 0xFF8A6530);
            graphics_draw_line(x + 22, y + 22, x + 29, y + 28, 0xFF8A6530);
        }
        else if (explorer_str_ci_cmp(name, "Videos") == 0 || explorer_str_ci_cmp(name, "Videos") == 0)
        {
            graphics_draw_rect(x + 14, y + 16, 18, 14, 0xFF8A6530);
            graphics_fill_rect(x + 16, y + 18, 2, 2, 0xFF8A6530);
            graphics_fill_rect(x + 16, y + 22, 2, 2, 0xFF8A6530);
            graphics_fill_rect(x + 16, y + 26, 2, 2, 0xFF8A6530);
            graphics_fill_rect(x + 28, y + 18, 2, 2, 0xFF8A6530);
            graphics_fill_rect(x + 28, y + 22, 2, 2, 0xFF8A6530);
            graphics_fill_rect(x + 28, y + 26, 2, 2, 0xFF8A6530);
        }
    }
}

static void icon_draw_computer_lg(int32_t x, int32_t y)
{
    graphics_fill_rect(x + 5, y + 6, 38, 25, 0xFF2B3D4F);
    graphics_draw_rect(x + 5, y + 6, 38, 25, 0xFF1A2530);
    graphics_fill_rect(x + 8, y + 9, 32, 18, 0xFF2B8EC2);
    graphics_fill_rect(x + 9, y + 10, 14, 5, 0xFF82D4FA);
    graphics_fill_rect(x + 20, y + 31, 8, 4, 0xFF5D6D7E);
    graphics_fill_rect(x + 13, y + 35, 22, 3, 0xFF3E4F5E);
}

static void icon_draw_drive_lg(int32_t x, int32_t y)
{
    graphics_fill_rect(x + 6, y + 10, 36, 24, 0xFFC0CCD6);
    graphics_draw_rect(x + 6, y + 10, 36, 24, 0xFF526270);
    graphics_fill_rect(x + 8, y + 12, 32, 9,  0xFFE4EBF0);
    graphics_fill_rect(x + 8, y + 23, 32, 9,  0xFF9FB0BE);
    graphics_fill_rect(x + 12, y + 26, 6, 4,  0xFF2ECC71);
    graphics_fill_rect(x + 24, y + 27, 12, 2, 0xFF4F5D6B);
}

static void icon_draw_home_lg(int32_t x, int32_t y)
{
    for (int i = 0; i < 14; i++)
        graphics_fill_rect(x + 23 - i, y + 4 + i, 2 + i * 2, 1, 0xFFD9643A);
    graphics_fill_rect(x + 11, y + 18, 26, 18, 0xFFF5ECD8);
    graphics_draw_rect(x + 11, y + 18, 26, 18, 0xFF9B7D58);
    graphics_fill_rect(x + 20, y + 24, 8, 12, 0xFF7B4F2C);
    graphics_fill_rect(x + 14, y + 22, 4, 4, 0xFF6BB5E8);
    graphics_fill_rect(x + 30, y + 22, 4, 4, 0xFF6BB5E8);
}

static void icon_draw_trash_lg(int32_t x, int32_t y, int full)
{
    graphics_fill_rect(x + 18, y + 4, 12, 3, 0xFF5E6F7D);
    graphics_fill_rect(x + 9, y + 7, 30, 4, 0xFF8395A7);
    if (full)
    {
        graphics_fill_rect(x + 14, y + 4, 8, 4, 0xFFFFE082);
        graphics_fill_rect(x + 24, y + 3, 9, 5, 0xFFB3E5FC);
    }
    graphics_fill_rect(x + 11, y + 11, 26, 25, 0xFFCBD6DF);
    graphics_draw_rect(x + 11, y + 11, 26, 25, 0xFF5C6E7E);
    graphics_fill_rect(x + 16, y + 15, 3, 17, 0xFF7D90A0);
    graphics_fill_rect(x + 22, y + 15, 3, 17, 0xFF7D90A0);
    graphics_fill_rect(x + 28, y + 15, 3, 17, 0xFF7D90A0);
}

static void icon_draw_network_lg(int32_t x, int32_t y)
{
    graphics_fill_rect(x + 12, y + 12, 24, 18, 0xFF6CB4E8);
    graphics_fill_rect(x + 6, y + 17, 36, 13, 0xFF6CB4E8);
    graphics_fill_rect(x + 16, y + 7, 16, 10, 0xFF9ED4F8);
    graphics_draw_rect(x + 6, y + 17, 36, 13, 0xFF2E6E9E);
    graphics_fill_rect(x + 22, y + 30, 4, 5, 0xFF4B6B82);
    graphics_fill_rect(x + 11, y + 34, 26, 2, 0xFF4B6B82);
}

static void icon_draw_file_lg(int32_t x, int32_t y, const char* name)
{
    graphics_fill_rect(x + 10, y + 6, 28, 32, 0x33000000);
    graphics_fill_rect(x + 8, y + 4, 28, 32, 0xFFFFFFFF);
    graphics_draw_rect(x + 8, y + 4, 28, 32, 0xFF6A859C);
    /* Katlanmis kose */
    graphics_fill_rect(x + 28, y + 4, 8, 8, 0xFFCDE0EE);
    graphics_draw_rect(x + 28, y + 4, 8, 8, 0xFF6A859C);

    if (explorer_is_exe_path(name))
    {
        graphics_fill_rect(x + 12, y + 14, 20, 14, 0xFF2B6CB0);
        graphics_draw_string(x + 13, y + 17, "EXE", 0xFFFFFFFF, 0, 1);
    }
    else if (explorer_is_elf_path(name))
    {
        graphics_fill_rect(x + 12, y + 14, 20, 14, 0xFF2E8B57);
        graphics_draw_string(x + 13, y + 17, "ELF", 0xFFFFFFFF, 0, 1);
    }
    else
    {
        graphics_fill_rect(x + 13, y + 13, 18, 2, 0xFF6E92B0);
        graphics_fill_rect(x + 13, y + 19, 18, 2, 0xFF6E92B0);
        graphics_fill_rect(x + 13, y + 25, 13, 2, 0xFF6E92B0);
        graphics_fill_rect(x + 13, y + 30, 15, 2, 0xFFAABCCF);
    }
}

static void icon_draw_item_sm(int32_t x, int32_t y, const explorer_item_t* item)
{
    switch (item->kind)
    {
        case EXP_ITEM_VIRTUAL_COMPUTER: icon_draw_computer_sm(x, y); break;
        case EXP_ITEM_VIRTUAL_DRIVE:    icon_draw_drive_sm(x, y); break;
        case EXP_ITEM_VIRTUAL_HOME:     icon_draw_home_sm(x, y); break;
        case EXP_ITEM_VIRTUAL_DESKTOP:  icon_draw_desktop_sm(x, y); break;
        case EXP_ITEM_VIRTUAL_DOCS:     icon_draw_folder_sm(x, y, 0xFFF2D49B, 0xFFDAB06A); break;
        case EXP_ITEM_VIRTUAL_TRASH:    icon_draw_trash_sm(x, y, recycle_bin_get_count() > 0); break;
        case EXP_ITEM_VIRTUAL_NETWORK:  icon_draw_network_sm(x, y); break;
        case EXP_ITEM_VFS_DIR:          icon_draw_folder_sm(x, y, 0xFFF2D49B, 0xFFDAB06A); break;
        case EXP_ITEM_TRASH_ENTRY:      icon_draw_trash_sm(x, y, 1); break;
        default:                        icon_draw_file_sm(x, y, item->name); break;
    }
}

static void icon_draw_item_lg(int32_t x, int32_t y, const explorer_item_t* item)
{
    switch (item->kind)
    {
        case EXP_ITEM_VIRTUAL_COMPUTER: icon_draw_computer_lg(x, y); break;
        case EXP_ITEM_VIRTUAL_DRIVE:    icon_draw_drive_lg(x, y); break;
        case EXP_ITEM_VIRTUAL_HOME:     icon_draw_home_lg(x, y); break;
        case EXP_ITEM_VIRTUAL_DESKTOP:  icon_draw_folder_lg(x, y, "Desktop"); break;
        case EXP_ITEM_VIRTUAL_DOCS:     icon_draw_folder_lg(x, y, "Documents"); break;
        case EXP_ITEM_VIRTUAL_TRASH:    icon_draw_trash_lg(x, y, recycle_bin_get_count() > 0); break;
        case EXP_ITEM_VIRTUAL_NETWORK:  icon_draw_network_lg(x, y); break;
        case EXP_ITEM_VFS_DIR:          icon_draw_folder_lg(x, y, item->name); break;
        case EXP_ITEM_TRASH_ENTRY:      icon_draw_file_lg(x, y, item->name); break;
        default:                        icon_draw_file_lg(x, y, item->name); break;
    }
}

/* ==================== Oge Listeleme & Siralama ==================== */

static void explorer_add_item(explorer_item_t* out, int* count, int max,
                              const char* name, const char* target, uint64_t size,
                              explorer_item_kind_t kind, int trash_index)
{
    if (*count >= max) return;
    explorer_item_t* it = &out[*count];
    memset(it, 0, sizeof(*it));
    strncpy(it->name, name, sizeof(it->name) - 1);
    strncpy(it->target, target, sizeof(it->target) - 1);
    it->size = size;
    it->kind = kind;
    it->trash_index = trash_index;
    (*count)++;
}

static void explorer_sort_items(explorer_item_t* items, int count, explorer_sort_mode_t sort_mode)
{
    for (int i = 0; i < count - 1; i++)
    {
        for (int j = i + 1; j < count; j++)
        {
            int dir_i = (items[i].kind != EXP_ITEM_VFS_FILE && items[i].kind != EXP_ITEM_TRASH_ENTRY);
            int dir_j = (items[j].kind != EXP_ITEM_VFS_FILE && items[j].kind != EXP_ITEM_TRASH_ENTRY);
            int swap = 0;
            if (dir_i != dir_j)
                swap = (!dir_i && dir_j);
            else if (sort_mode == EXP_SORT_SIZE && !dir_i)
                swap = (items[j].size > items[i].size);
            else
                swap = (explorer_str_ci_cmp(items[i].name, items[j].name) > 0);
            if (swap)
            {
                explorer_item_t tmp = items[i];
                items[i] = items[j];
                items[j] = tmp;
            }
        }
    }
}

static int explorer_collect_items(const explorer_state_t* state, explorer_item_t* items, int max)
{
    int count = 0;
    if (strcmp(state->path, VPATH_COMPUTER) == 0)
    {
        explorer_add_item(items, &count, max, "Local Disk (C:)", "/C", 0, EXP_ITEM_VIRTUAL_DRIVE, -1);
        explorer_add_item(items, &count, max, "GOROS (/Home)", "/Home", 0, EXP_ITEM_VIRTUAL_HOME, -1);
        explorer_add_item(items, &count, max, "Desktop", "/Home/Desktop", 0, EXP_ITEM_VIRTUAL_DESKTOP, -1);
        explorer_add_item(items, &count, max, "Documents", explorer_docs_path(), 0, EXP_ITEM_VIRTUAL_DOCS, -1);
        explorer_add_item(items, &count, max, "Recycle Bin", VPATH_TRASH, recycle_bin_get_count(), EXP_ITEM_VIRTUAL_TRASH, -1);
        explorer_add_item(items, &count, max, "File System", "/", 0, EXP_ITEM_VFS_DIR, -1);
        explorer_add_item(items, &count, max, "Network (Ethernet)", VPATH_NETWORK, 0, EXP_ITEM_VIRTUAL_NETWORK, -1);

        /* Show connected USB controllers & devices in This PC */
        const usb_controller_info_t* uhci = uhci_get_info();
        const usb_controller_info_t* xhci = xhci_get_info();
        if (uhci != NULL && uhci->present)
        {
            char ulabel[48];
            snprintf(ulabel, sizeof(ulabel), "USB UHCI (%u device%s)",
                     uhci->connected_ports, uhci->connected_ports == 1 ? "" : "s");
            explorer_add_item(items, &count, max, ulabel, "/", uhci->connected_ports, EXP_ITEM_VIRTUAL_DRIVE, -1);
        }
        if (xhci != NULL && xhci->present)
        {
            char xlabel[48];
            snprintf(xlabel, sizeof(xlabel), "USB xHCI (%u device%s)",
                     xhci->connected_ports, xhci->connected_ports == 1 ? "" : "s");
            explorer_add_item(items, &count, max, xlabel, "/", xhci->connected_ports, EXP_ITEM_VIRTUAL_DRIVE, -1);
        }
        return count;
    }

    if (strcmp(state->path, VPATH_TRASH) == 0)
    {
        recycle_bin_initialize();
        uint32_t tcount = recycle_bin_get_count();
        for (uint32_t i = 0; i < tcount && count < max; i++)
        {
            const recycle_entry_t* e = recycle_bin_get_entry(i);
            if (e == NULL) continue;
            if (state->search[0] != '\0' && !explorer_str_ci_contains(e->name, state->search))
                continue;
            explorer_add_item(items, &count, max, e->name, e->orig_path, e->size,
                              EXP_ITEM_TRASH_ENTRY, (int)i);
        }
        return count;
    }

    if (strcmp(state->path, VPATH_RECENT) == 0)
    {
        for (int i = 0; i < state->recent_count && count < max; i++)
        {
            const char* rp = state->recent[i];
            if (state->search[0] != '\0' && !explorer_str_ci_contains(rp, state->search))
                continue;
            vfs_node_t* n = vfs_lookup(rp);
            explorer_item_kind_t k = EXP_ITEM_VFS_DIR;
            uint64_t sz = 0;
            if (strcmp(rp, VPATH_COMPUTER) == 0) k = EXP_ITEM_VIRTUAL_COMPUTER;
            else if (strcmp(rp, VPATH_TRASH) == 0) k = EXP_ITEM_VIRTUAL_TRASH;
            else if (strcmp(rp, "/C") == 0) k = EXP_ITEM_VIRTUAL_DRIVE;
            else if (strcmp(rp, "/Home") == 0) k = EXP_ITEM_VIRTUAL_HOME;
            else if (strcmp(rp, "/Home/Desktop") == 0) k = EXP_ITEM_VIRTUAL_DESKTOP;
            else if (n != NULL && n->type == VFS_TYPE_FILE) { k = EXP_ITEM_VFS_FILE; sz = n->size; }
            explorer_add_item(items, &count, max, explorer_base_name(rp), rp, sz, k, -1);
        }
        return count;
    }

    if (strcmp(state->path, VPATH_NETWORK) == 0)
    {
        explorer_add_item(items, &count, max, "RTL8139 Ethernet", VPATH_NETWORK, 0, EXP_ITEM_VIRTUAL_NETWORK, -1);
        return count;
    }

    vfs_node_t* entries[EXPLORER_MAX_ENTRIES];
    int raw = vfs_list(state->path, entries, EXPLORER_MAX_ENTRIES);
    if (raw < 0) raw = 0;
    for (int i = 0; i < raw && count < max; i++)
    {
        vfs_node_t* node = entries[i];
        if (node == NULL) continue;
        if (!state->show_hidden && node->name[0] == '.')
            continue;
        if (state->search[0] != '\0' && !explorer_str_ci_contains(node->name, state->search))
            continue;

        char full[VFS_PATH_MAX];
        explorer_join_path(state->path, node->name, full, sizeof(full));
        explorer_item_kind_t k = (node->type == VFS_TYPE_DIRECTORY) ? EXP_ITEM_VFS_DIR : EXP_ITEM_VFS_FILE;
        explorer_add_item(items, &count, max, node->name, full, node->size, k, -1);
    }

    explorer_sort_items(items, count, state->sort_mode);
    return count;
}

/* ==================== Dosya Goruntuleyici & Bilgi Pencereleri ==================== */

static void file_viewer_draw(gui_window_t* window)
{
    file_viewer_state_t* state = (file_viewer_state_t*)window->user_data;
    const goros_theme_t* theme = theme_get();
    int32_t ox = window->x;
    int32_t oy = window->y + GUI_TITLEBAR_HEIGHT;
    uint32_t width = window->width - 20;
    uint32_t height = window->height - GUI_TITLEBAR_HEIGHT - 48;

    graphics_fill_rect(ox, oy, window->width, window->height - GUI_TITLEBAR_HEIGHT,
                       theme->window_background);
    char display_path[VFS_PATH_MAX];
    explorer_path_to_display(state->path, display_path, sizeof(display_path));
    graphics_draw_string(ox + 12, oy + 10, display_path, theme->text_dim, 0, 1);
    graphics_fill_rect(ox + 10, oy + 28, width, height, 0xFF101923);
    graphics_draw_rect(ox + 10, oy + 28, width, height, theme->border);

    if (state->binary)
    {
        graphics_draw_string(ox + 24, oy + 48,
                             "This file is not suitable for text preview.",
                             0xFFFFD18A, 0, 1);
    }
    else
    {
        uint32_t columns = (window->width - 48) / 6;
        if (columns == 0) columns = 1;
        uint32_t visible_lines = (height - 16) / 12;
        uint32_t line = state->scroll;
        uint32_t row = 0;
        uint32_t col = 0;
        int32_t tx = ox + 18;
        int32_t ty = oy + 38;

        while (line < state->length && row < visible_lines)
        {
            char c = state->content[line++];
            if (c == '\n') { row++; col = 0; continue; }
            if (c == '\r') continue;
            graphics_draw_char(tx + (int32_t)col * 6, ty + (int32_t)row * 12,
                               c, 0xFFE1EAF3, 0, 1);
            if (++col >= columns) { row++; col = 0; }
        }
    }

    graphics_draw_string(ox + 12, oy + (int32_t)window->height - GUI_TITLEBAR_HEIGHT - 14,
                         "Up/Down: scroll   Esc: close", theme->text_dim, 0, 1);
}

static void file_viewer_key(gui_window_t* window, char key)
{
    file_viewer_state_t* state = (file_viewer_state_t*)window->user_data;
    if (key == 27) { window_destroy(window); return; }
    if (key == 'w' && state->scroll > 0)
        state->scroll = state->scroll > 12 ? state->scroll - 12 : 0;
    else if (key == 's' && state->scroll + 12 < state->length)
        state->scroll += 12;
    compositor_invalidate();
}

static void file_viewer_close(gui_window_t* window)
{
    kfree(window->user_data);
    window->user_data = NULL;
}

static void file_viewer_scroll(gui_window_t* window, int32_t x, int32_t y, int8_t wheel)
{
    GOROS_UNUSED(x);
    file_viewer_state_t* state = (file_viewer_state_t*)window->user_data;
    if (state == NULL || wheel == 0 || state->binary) return;
    if (y < 36 || y >= (int32_t)window->height - GUI_TITLEBAR_HEIGHT - 26) return;
    int32_t next = (int32_t)state->scroll - (int32_t)wheel * 48;
    if (next < 0) next = 0;
    if ((uint32_t)next > state->length) next = (int32_t)state->length;
    if ((uint32_t)next != state->scroll)
    {
        state->scroll = (uint32_t)next;
        compositor_invalidate();
    }
}

static gui_window_t* explorer_show_text_dialog(const char* title, const char* header,
                                               const char* body, uint32_t w, uint32_t h)
{
    file_viewer_state_t* state = (file_viewer_state_t*)kcalloc(1, sizeof(*state));
    if (state == NULL) return NULL;
    strncpy(state->path, header, sizeof(state->path) - 1);
    int written = snprintf(state->content, VIEWER_BUFFER_SIZE, "%s", body);
    state->length = (written > 0) ? (uint32_t)written : 0;
    state->content[state->length] = '\0';
    state->binary = 0;

    gui_window_t* window = window_create(title, 220, 140, w, h, file_viewer_draw);
    if (window == NULL) { kfree(state); return NULL; }
    window->user_data = state;
    window->on_key = file_viewer_key;
    window->on_scroll = file_viewer_scroll;
    window->on_close = file_viewer_close;
    return window;
}

static gui_window_t* explorer_open_file(const char* path)
{
    vfs_node_t* node = vfs_lookup(path);
    if (node == NULL || node->type != VFS_TYPE_FILE) return NULL;

    if (explorer_is_elf_path(path))
    {
        int exit_code = 0;
        int rc = elf64_exec(path, &exit_code);
        log_info("explorer: ELF calistirildi (%s) rc=%d exit=%d", path, rc, exit_code);
        compositor_invalidate();
        char buf[256];
        if (rc == GOROS_OK)
            snprintf(buf, sizeof(buf), "ELF64 program finished.\nExit code: %d\n", exit_code);
        else
            snprintf(buf, sizeof(buf), "ELF64 failed to run.\nError code: %d\n", rc);
        return explorer_show_text_dialog("Program Sonucu", path, buf, 460, 200);
    }

    if (explorer_is_exe_path(path))
    {
        int exit_code = 0;
        int rc = pe64_exec(path, &exit_code);
        log_info("explorer: PE64 EXE calistirildi (%s) rc=%d exit=%d", path, rc, exit_code);
        compositor_invalidate();
        char buf[1280];
        if (rc == GOROS_OK)
        {
            char clr_out[1024];
            clr_out[0] = '\0';
            clr_get_last_output(clr_out, sizeof(clr_out));
            if (clr_out[0] != '\0')
                snprintf(buf, sizeof(buf),
                         "Windows EXE (.NET / CLR) finished.\nExit code: %d\n\n--- Program Output ---\n%s\n",
                         exit_code, clr_out);
            else
                snprintf(buf, sizeof(buf),
                         "PE64 (Windows EXE) finished.\nExit code: %d\n", exit_code);
        }
        else
            snprintf(buf, sizeof(buf), "PE64 (Windows EXE) failed to run.\nError code: %d\n", rc);
        return explorer_show_text_dialog("Windows EXE Sonucu", path, buf, 480, 240);
    }

    if (explorer_has_ext_ci(path, ".png") || explorer_has_ext_ci(path, ".bmp") ||
        explorer_has_ext_ci(path, ".jpg") || explorer_has_ext_ci(path, ".jpeg"))
        return imageviewer_open_file(path);

    if (explorer_has_ext_ci(path, ".wav") || explorer_has_ext_ci(path, ".mp3") || explorer_has_ext_ci(path, ".mp4"))
        return mediaplayer_open_file(path);

    /* Metin dosyalari her zaman Not Defteri ile acilir */
    if (explorer_has_ext_ci(path, ".txt") || explorer_has_ext_ci(path, ".md") ||
        explorer_has_ext_ci(path, ".c") || explorer_has_ext_ci(path, ".h") ||
        explorer_has_ext_ci(path, ".ini") || explorer_has_ext_ci(path, ".cfg") ||
        explorer_has_ext_ci(path, ".log") || explorer_has_ext_ci(path, ".json") ||
        explorer_has_ext_ci(path, ".xml") || explorer_has_ext_ci(path, ".asm") ||
        explorer_has_ext_ci(path, ".sh") || explorer_has_ext_ci(path, ".bat") ||
        explorer_has_ext_ci(path, ".py") || explorer_has_ext_ci(path, ".js") ||
        explorer_has_ext_ci(path, ".css") || explorer_has_ext_ci(path, ".html"))
        return notepad_open_file(path);

    /* Uzantisiz veya diger dosyalarda ikili degilse Not Defteri ile ac */
    {
        uint8_t probe[256];
        int pn = vfs_read(node, probe, sizeof(probe), 0);
        int is_bin = 0;
        for (int i = 0; i < pn; i++)
        {
            unsigned char c = probe[i];
            if (c == 0 || (c < 0x09) || (c > 0x0D && c < 0x20)) { is_bin = 1; break; }
        }
        if (!is_bin)
            return notepad_open_file(path);
    }

    file_viewer_state_t* state = (file_viewer_state_t*)kcalloc(1, sizeof(*state));
    if (state == NULL) return NULL;
    strncpy(state->path, path, sizeof(state->path) - 1);

    int read = vfs_read(node, state->content, VIEWER_BUFFER_SIZE, 0);
    if (read < 0) read = 0;
    state->length = (uint32_t)read;
    state->content[state->length] = '\0';
    state->binary = 1;

    gui_window_t* window = window_create("File Viewer", 190, 120, 620, 440, file_viewer_draw);
    if (window == NULL) { kfree(state); return NULL; }
    window->user_data = state;
    window->on_key = file_viewer_key;
    window->on_scroll = file_viewer_scroll;
    window->on_close = file_viewer_close;
    return window;
}

/* ==================== Navigasyon & Dosya Islemleri ==================== */

static void explorer_navigate(explorer_state_t* state, const char* path, int push_history)
{
    if (state == NULL || path == NULL) return;
    if (!explorer_is_virtual(path))
    {
        vfs_node_t* node = vfs_lookup(path);
        if (node == NULL || node->type != VFS_TYPE_DIRECTORY)
        {
            explorer_set_status(state, "Folder not found.");
            return;
        }
    }

    if (push_history && strcmp(state->path, path) != 0)
    {
        if (state->history_pos + 1 < state->history_count)
            state->history_count = state->history_pos + 1;
        if (state->history_count < EXPLORER_HISTORY_MAX)
        {
            strncpy(state->history[state->history_count], path, VFS_PATH_MAX - 1);
            state->history[state->history_count][VFS_PATH_MAX - 1] = '\0';
            state->history_pos = state->history_count;
            state->history_count++;
        }
        else
        {
            for (int i = 1; i < EXPLORER_HISTORY_MAX; i++)
                strcpy(state->history[i - 1], state->history[i]);
            strncpy(state->history[EXPLORER_HISTORY_MAX - 1], path, VFS_PATH_MAX - 1);
            state->history[EXPLORER_HISTORY_MAX - 1][VFS_PATH_MAX - 1] = '\0';
            state->history_pos = EXPLORER_HISTORY_MAX - 1;
        }
    }

    strncpy(state->path, path, sizeof(state->path) - 1);
    state->path[sizeof(state->path) - 1] = '\0';
    state->selected = -1;
    state->last_click_index = -1;
    state->scroll = 0;
    state->address_editing = 0;
    state->active_menu = -1;
    state->context_menu_open = 0;
    explorer_sync_address(state);
    explorer_add_recent(state, path);
    state->status_msg[0] = '\0';
}

static void explorer_go_back(explorer_state_t* state)
{
    if (state->history_pos > 0)
    {
        state->history_pos--;
        explorer_navigate(state, state->history[state->history_pos], 0);
    }
}

static void explorer_go_forward(explorer_state_t* state)
{
    if (state->history_pos + 1 < state->history_count)
    {
        state->history_pos++;
        explorer_navigate(state, state->history[state->history_pos], 0);
    }
}

static void explorer_go_up(explorer_state_t* state)
{
    char parent[VFS_PATH_MAX];
    explorer_parent_path(state->path, parent, sizeof(parent));
    explorer_navigate(state, parent, 1);
}

static int explorer_create_item(explorer_state_t* state, int directory)
{
    if (explorer_is_virtual(state->path))
    {
        explorer_set_status(state, "Cannot create item in this location.");
        return 0;
    }

    char path[VFS_PATH_MAX];
    const char* base = directory ? "New Folder" : "New Text Document";
    for (uint32_t n = 1; n < 1000; n++)
    {
        if (directory)
            snprintf(path, sizeof(path), "%s/%s %u", state->path, base, n);
        else
            snprintf(path, sizeof(path), "%s/%s %u.txt", state->path, base, n);
        if (vfs_lookup(path) != NULL) continue;
        int result = vfs_create(path, directory ? VFS_TYPE_DIRECTORY : VFS_TYPE_FILE);
        if (result == GOROS_OK && !directory)
        {
            vfs_node_t* file = vfs_lookup(path);
            static const char starter[] = "GOROS text document\r\n";
            if (file != NULL && vfs_write(file, starter, sizeof(starter) - 1, 0) < 0)
                return 0;
        }
        state->selected = -1;
        state->last_click_index = -1;
        state->context_menu_open = 0;
        explorer_set_status(state, directory ? "New folder created." : "New text document created.");
        return result == GOROS_OK;
    }
    return 0;
}

static int explorer_delete_selected(explorer_state_t* state)
{
    explorer_item_t* items = explorer_items_buf;
    int count = explorer_collect_items(state, items, EXPLORER_MAX_ENTRIES);
    if (state->selected < 0 || state->selected >= count)
    {
        explorer_set_status(state, "Select an item first.");
        return 0;
    }

    const explorer_item_t* it = &items[state->selected];
    if (it->kind == EXP_ITEM_TRASH_ENTRY && it->trash_index >= 0)
    {
        int rc = recycle_bin_delete_permanent((uint32_t)it->trash_index);
        if (rc == GOROS_OK)
        {
            state->selected = -1;
            explorer_set_status(state, "Item permanently deleted.");
            return 1;
        }
        explorer_set_status(state, "Permanent delete failed.");
        return 0;
    }

    if (it->kind != EXP_ITEM_VFS_FILE && it->kind != EXP_ITEM_VFS_DIR)
    {
        explorer_set_status(state, "System item cannot be deleted.");
        return 0;
    }

    int rc = recycle_bin_delete_file(it->target);
    if (rc == GOROS_OK)
    {
        state->selected = -1;
        state->last_click_index = -1;
        state->context_menu_open = 0;
        explorer_set_status(state, "Item moved to Recycle Bin.");
        return 1;
    }
    explorer_set_status(state, "Delete failed.");
    return 0;
}

static void explorer_restore_selected(explorer_state_t* state)
{
    explorer_item_t* items = explorer_items_buf;
    int count = explorer_collect_items(state, items, EXPLORER_MAX_ENTRIES);
    if (state->selected < 0 || state->selected >= count) return;
    if (items[state->selected].kind == EXP_ITEM_TRASH_ENTRY && items[state->selected].trash_index >= 0)
    {
        int rc = recycle_bin_restore((uint32_t)items[state->selected].trash_index);
        explorer_set_status(state, rc == GOROS_OK ? "Item restored." : "Restore failed.");
        if (rc == GOROS_OK) state->selected = -1;
    }
}

static void explorer_clipboard_set(explorer_state_t* state, int is_cut)
{
    explorer_item_t* items = explorer_items_buf;
    int count = explorer_collect_items(state, items, EXPLORER_MAX_ENTRIES);
    if (state->selected < 0 || state->selected >= count)
    {
        explorer_set_status(state, "Select a file first.");
        return;
    }
    if (items[state->selected].kind != EXP_ITEM_VFS_FILE)
    {
        explorer_set_status(state, "Only files can be copied.");
        return;
    }
    strncpy(state->clip_path, items[state->selected].target, VFS_PATH_MAX - 1);
    state->clip_path[VFS_PATH_MAX - 1] = '\0';
    state->clip_is_cut = is_cut;
    state->clip_valid = 1;
    explorer_set_status(state, is_cut ? "Cut to clipboard." : "Copied to clipboard.");
}

static void explorer_paste(explorer_state_t* state)
{
    if (!state->clip_valid || state->clip_path[0] == '\0')
    {
        explorer_set_status(state, "Clipboard is empty.");
        return;
    }
    if (explorer_is_virtual(state->path))
    {
        explorer_set_status(state, "Cannot paste in this location.");
        return;
    }

    vfs_node_t* src = vfs_lookup(state->clip_path);
    if (src == NULL || src->type != VFS_TYPE_FILE)
    {
        explorer_set_status(state, "Source file not found.");
        state->clip_valid = 0;
        return;
    }

    const char* name = explorer_base_name(state->clip_path);
    char dst_path[VFS_PATH_MAX];
    explorer_join_path(state->path, name, dst_path, sizeof(dst_path));
    if (strcmp(dst_path, state->clip_path) == 0)
        snprintf(dst_path, sizeof(dst_path), "%s/Kopya_%s", state->path, name);

    if (vfs_create(dst_path, VFS_TYPE_FILE) != GOROS_OK)
    {
        explorer_set_status(state, "Failed to create destination file.");
        return;
    }

    vfs_node_t* dst = vfs_lookup(dst_path);
    if (dst == NULL) return;

    uint8_t buf[512];
    uint64_t off = 0;
    while (off < src->size)
    {
        size_t chunk = (src->size - off > sizeof(buf)) ? sizeof(buf) : (size_t)(src->size - off);
        int r = vfs_read(src, buf, chunk, off);
        if (r <= 0) break;
        if (vfs_write(dst, buf, (size_t)r, off) < 0) break;
        off += (uint64_t)r;
    }

    if (state->clip_is_cut)
    {
        vfs_remove(state->clip_path);
        state->clip_valid = 0;
        explorer_set_status(state, "File moved.");
    }
    else
    {
        explorer_set_status(state, "File pasted.");
    }
}

static void explorer_add_bookmark(explorer_state_t* state)
{
    for (int i = 0; i < EXPLORER_BOOKMARKS_MAX; i++)
    {
        if (state->bookmarks[i].used && strcmp(state->bookmarks[i].path, state->path) == 0)
        {
            explorer_set_status(state, "Folder is already bookmarked.");
            return;
        }
    }
    for (int i = 0; i < EXPLORER_BOOKMARKS_MAX; i++)
    {
        if (!state->bookmarks[i].used)
        {
            state->bookmarks[i].used = 1;
            strncpy(state->bookmarks[i].path, state->path, VFS_PATH_MAX - 1);
            strncpy(state->bookmarks[i].label, explorer_base_name(state->path),
                    sizeof(state->bookmarks[i].label) - 1);
            explorer_set_status(state, "Yer imlerine eklendi.");
            return;
        }
    }
    explorer_set_status(state, "Bookmark list is full.");
}

static void explorer_show_properties(explorer_state_t* state)
{
    explorer_item_t* items = explorer_items_buf;
    int count = explorer_collect_items(state, items, EXPLORER_MAX_ENTRIES);
    char body[512];
    if (state->selected >= 0 && state->selected < count)
    {
        const explorer_item_t* it = &items[state->selected];
        char sz[32];
        explorer_format_size(it->size, sz, sizeof(sz));
        snprintf(body, sizeof(body),
                 "Name:  %s\nPath:  %s\nType:  %s\nSize:  %s (%llu bytes)\n",
                 it->name, it->target,
                 (it->kind == EXP_ITEM_VFS_FILE) ? "File" :
                 (it->kind == EXP_ITEM_TRASH_ENTRY) ? "Deleted Item" : "Folder / System Item",
                 sz, (unsigned long long)it->size);
        explorer_show_text_dialog("Properties", it->name, body, 420, 210);
    }
    else
    {
        char disp[VFS_PATH_MAX];
        explorer_path_to_display(state->path, disp, sizeof(disp));
        snprintf(body, sizeof(body),
                 "Folder: %s\nPath: %s\nItems: %d\nView: %s\n",
                 disp, state->path, count,
                 state->view_mode == EXP_VIEW_ICON ? "Icons (Grid)" : "List");
        explorer_show_text_dialog("Folder Properties", disp, body, 420, 210);
    }
}

static int explorer_selected_is_zip(explorer_state_t* state)
{
    if (state == NULL || state->selected < 0) return 0;
    explorer_item_t* items = explorer_items_buf;
    int cnt = explorer_collect_items(state, items, EXPLORER_MAX_ENTRIES);
    if (state->selected >= cnt) return 0;
    const explorer_item_t* it = &items[state->selected];
    return (it->kind == EXP_ITEM_VFS_FILE && zip_is_archive_name(it->name));
}

static void explorer_open_powershell_here(explorer_state_t* state)
{
    if (state == NULL) return;
    const char* target = state->path;
    if (state->selected >= 0)
    {
        explorer_item_t* items = explorer_items_buf;
        int cnt = explorer_collect_items(state, items, EXPLORER_MAX_ENTRIES);
        if (state->selected < cnt && items[state->selected].kind == EXP_ITEM_VFS_DIR)
            target = items[state->selected].target;
    }
    if (target == NULL || target[0] != '/')
        target = "/";
    terminal_open_at(target);
}

static void explorer_extract_selected_zip(explorer_state_t* state)
{
    if (state == NULL || state->selected < 0) return;
    explorer_item_t* items = explorer_items_buf;
    int cnt = explorer_collect_items(state, items, EXPLORER_MAX_ENTRIES);
    if (state->selected >= cnt) return;
    const explorer_item_t* it = &items[state->selected];
    if (it->kind != EXP_ITEM_VFS_FILE || !zip_is_archive_name(it->name)) return;

    int files = 0;
    int dirs = 0;
    int rc = zip_extract_to_dir(it->target, state->path, &files, &dirs);
    char msg[96];
    if (rc == 0)
    {
        snprintf(msg, sizeof(msg), "Extracted: %d files, %d folders.", files, dirs);
    }
    else
    {
        snprintf(msg, sizeof(msg), "ZIP extract error (%d).", rc);
    }
    explorer_set_status(state, msg);
}

static void explorer_open_item(explorer_state_t* state, const explorer_item_t* it)
{
    if (it == NULL) return;
    if (it->kind == EXP_ITEM_TRASH_ENTRY)
    {
        explorer_restore_selected(state);
        return;
    }
    if (it->kind == EXP_ITEM_VFS_FILE)
    {
        if (zip_is_archive_name(it->name))
        {
            explorer_set_status(state, "ZIP archive: right-click -> Extract Here");
            return;
        }
        if (state->picker_mode && state->picker_on_select != NULL)
        {
            void (*cb)(const char*) = state->picker_on_select;
            char chosen[VFS_PATH_MAX];
            strncpy(chosen, it->target, sizeof(chosen) - 1);
            chosen[sizeof(chosen) - 1] = '\0';
            gui_window_t* win = state->self_window;
            cb(chosen);
            if (win != NULL) window_destroy(win);
            return;
        }
        explorer_add_recent(state, it->target);
        explorer_open_file(it->target);
        return;
    }
    explorer_navigate(state, it->target, 1);
}

/* ==================== Cizim Yardimcilari ==================== */

static void explorer_draw_sidebar_row(int32_t x, int32_t y, uint32_t w,
                                      const char* label, int active,
                                      explorer_item_kind_t icon_kind)
{
    if (active)
    {
        graphics_fill_rect(x + 2, y, w - 4, 21, 0xFFCEE3F6);
        graphics_draw_rect(x + 2, y, w - 4, 21, 0xFF7AAAD4);
    }

    explorer_item_t tmp;
    memset(&tmp, 0, sizeof(tmp));
    tmp.kind = icon_kind;
    icon_draw_item_sm(x + 8, y + 3, &tmp);

    char short_lbl[20];
    strncpy(short_lbl, label, sizeof(short_lbl) - 1);
    short_lbl[sizeof(short_lbl) - 1] = '\0';
    graphics_draw_string(x + 28, y + 7, short_lbl, active ? 0xFF123452 : 0xFF23384C, 0, 1);
}

static void explorer_draw_dropdown(const explorer_state_t* state, int32_t ox, int32_t oy)
{
    if (state->active_menu < 0 || state->active_menu >= EXPLORER_MENU_COUNT)
        return;

    int32_t mx = explorer_menus[state->active_menu].x;
    int32_t my = EXPLORER_MENUBAR_H;
    uint32_t mw = 196;
    const char* items[8];
    int n = 0;

    switch (state->active_menu)
    {
        case 0: /* Dosya */
            items[n++] = "New Folder";
            items[n++] = "New Text Document";
            items[n++] = "Open Selected";
            items[n++] = "Properties";
            items[n++] = "Close";
            break;
        case 1: /* Duzen */
            items[n++] = "Cut";
            items[n++] = "Copy";
            items[n++] = "Paste";
            items[n++] = "Delete (Recycle Bin)";
            items[n++] = "Empty Bin";
            break;
        case 2: /* Gorunum */
            items[n++] = state->view_mode == EXP_VIEW_ICON ? "* Icon View" : "  Icon View";
            items[n++] = state->view_mode == EXP_VIEW_LIST ? "* List View" : "  List View";
            items[n++] = state->show_hidden ? "[x] Hidden Files" : "[ ] Hidden Files";
            items[n++] = state->sort_mode == EXP_SORT_NAME ? "* Ada Gore Sirala" : "  Ada Gore Sirala";
            items[n++] = state->sort_mode == EXP_SORT_SIZE ? "* Sort by Size" : "  Sort by Size";
            items[n++] = "Refresh";
            break;
        case 3: /* Git */
            items[n++] = "Back";
            items[n++] = "Forward";
            items[n++] = "Up";
            items[n++] = "This PC";
            items[n++] = "GOROS (/Home)";
            items[n++] = "Desktop";
            items[n++] = "Documents";
            items[n++] = "Recycle Bin";
            break;
        case 4: /* Yer Imi */
            items[n++] = "Bookmark Folder";
            items[n++] = "Clear Bookmarks";
            break;
        case 5: /* Yardim */
            items[n++] = "Shortcuts";
            items[n++] = "About";
            break;
    }

    uint32_t mh = (uint32_t)(n * 22 + 8);
    graphics_fill_rect(ox + mx + 3, oy + my + 3, mw, mh, 0x55000000);
    graphics_fill_rect(ox + mx, oy + my, mw, mh, 0xFFF7FAFD);
    graphics_draw_rect(ox + mx, oy + my, mw, mh, 0xFF6B8DA8);

    for (int i = 0; i < n; i++)
    {
        uint32_t col = 0xFF1F364A;
        if (strcmp(items[i], "Delete (Recycle Bin)") == 0 || strcmp(items[i], "Empty Bin") == 0)
            col = 0xFFB03030;
        graphics_draw_string(ox + mx + 10, oy + my + 8 + i * 22, items[i], col, 0, 1);
    }
}

static void explorer_draw(gui_window_t* window)
{
    explorer_state_t* state = (explorer_state_t*)window->user_data;
    const goros_theme_t* theme = theme_get();
    int32_t ox = window->x;
    int32_t oy = window->y + GUI_TITLEBAR_HEIGHT;
    uint32_t w = window->width;
    uint32_t h = window->height - GUI_TITLEBAR_HEIGHT;

    /* 1) Menu Cubugu (sol ustteki G logosunun hemen altinda) */
    graphics_fill_rect(ox, oy, w, EXPLORER_MENUBAR_H, 0xFFE9EFF5);
    graphics_draw_line(ox, oy + EXPLORER_MENUBAR_H - 1, ox + (int32_t)w, oy + EXPLORER_MENUBAR_H - 1, 0xFFC2CFD9);
    for (int i = 0; i < EXPLORER_MENU_COUNT; i++)
    {
        if (state->active_menu == i)
        {
            graphics_fill_rect(ox + explorer_menus[i].x, oy + 2,
                               (uint32_t)explorer_menus[i].w, EXPLORER_MENUBAR_H - 4, 0xFFC8DFEE);
            graphics_draw_rect(ox + explorer_menus[i].x, oy + 2,
                               (uint32_t)explorer_menus[i].w, EXPLORER_MENUBAR_H - 4, 0xFF6B9EC5);
        }
        graphics_draw_string(ox + explorer_menus[i].x + 6, oy + 7,
                             explorer_menus[i].title, 0xFF1E3245, 0, 1);
    }

    /* 2) Arac Cubugu */
    int32_t tb_y = oy + EXPLORER_MENUBAR_H;
    graphics_fill_rect(ox, tb_y, w, EXPLORER_TOOLBAR_H, 0xFFDDE6EE);
    graphics_draw_line(ox, tb_y + EXPLORER_TOOLBAR_H - 1, ox + (int32_t)w, tb_y + EXPLORER_TOOLBAR_H - 1, 0xFFB0C2D0);

    widgets_draw_button(ox + 6,  tb_y + 5, 26, 24, "<", state->history_pos > 0 ? WIDGET_STATE_NORMAL : WIDGET_STATE_DISABLED);
    widgets_draw_button(ox + 35, tb_y + 5, 26, 24, ">", (state->history_pos + 1 < state->history_count) ? WIDGET_STATE_NORMAL : WIDGET_STATE_DISABLED);
    widgets_draw_button(ox + 64, tb_y + 5, 26, 24, "^", WIDGET_STATE_NORMAL);
    widgets_draw_button(ox + 93, tb_y + 5, 26, 24, "", WIDGET_STATE_NORMAL);
    icon_draw_home_sm(ox + 98, tb_y + 9);

    /* Adres cubugu (veya arama aktifse arama kutusu) */
    int32_t addr_x = ox + 126;
    uint32_t search_btn_w = 28;
    uint32_t view_btn_w = 48;
    uint32_t addr_w = (w > 220) ? (w - 126 - search_btn_w - view_btn_w - 18) : 60;

    if (state->search_active)
    {
        uint32_t box_w = addr_w / 2 - 4;
        graphics_fill_rect(addr_x, tb_y + 5, box_w, 24, 0xFFFFFFFF);
        graphics_draw_rect(addr_x, tb_y + 5, box_w, 24, 0xFF9AB0C4);
        graphics_draw_string(addr_x + 6, tb_y + 13, state->address, 0xFF4F667A, 0, 1);

        int32_t sx = addr_x + (int32_t)box_w + 6;
        uint32_t sw = addr_w - box_w - 6;
        graphics_fill_rect(sx, tb_y + 5, sw, 24, 0xFFFFFFFF);
        graphics_draw_rect(sx, tb_y + 5, sw, 24, theme->accent);
        graphics_draw_string(sx + 6, tb_y + 13,
                             state->search[0] ? state->search : "Search...",
                             state->search[0] ? 0xFF1A2E40 : 0xFF8AA0B2, 0, 1);
    }
    else
    {
        graphics_fill_rect(addr_x, tb_y + 5, addr_w, 24, 0xFFFFFFFF);
        graphics_draw_rect(addr_x, tb_y + 5, addr_w, 24,
                           state->address_editing ? theme->accent : 0xFF8FA7BC);
        /* Konum simgesi */
        if (strcmp(state->path, VPATH_COMPUTER) == 0) icon_draw_computer_sm(addr_x + 4, tb_y + 9);
        else if (strcmp(state->path, VPATH_TRASH) == 0) icon_draw_trash_sm(addr_x + 4, tb_y + 9, recycle_bin_get_count() > 0);
        else if (strcmp(state->path, VPATH_NETWORK) == 0) icon_draw_network_sm(addr_x + 4, tb_y + 9);
        else if (strcmp(state->path, "/C") == 0) icon_draw_drive_sm(addr_x + 4, tb_y + 9);
        else if (strcmp(state->path, "/Home") == 0) icon_draw_home_sm(addr_x + 4, tb_y + 9);
        else icon_draw_folder_sm(addr_x + 4, tb_y + 9, 0xFFF2D49B, 0xFFDAB06A);

        char shown_addr[VFS_PATH_MAX];
        if (state->address_editing)
            strncpy(shown_addr, state->address, sizeof(shown_addr) - 1);
        else
            explorer_path_to_display(state->path, shown_addr, sizeof(shown_addr));
        shown_addr[sizeof(shown_addr) - 1] = '\0';
        graphics_draw_string(addr_x + 24, tb_y + 13, shown_addr, 0xFF1B3042, 0, 1);
    }

    int32_t vb_x = addr_x + (int32_t)addr_w + 4;
    widgets_draw_button(vb_x, tb_y + 5, view_btn_w, 24,
                        state->view_mode == EXP_VIEW_ICON ? "List" : "Icons",
                        WIDGET_STATE_NORMAL);

    int32_t sb_x = vb_x + (int32_t)view_btn_w + 4;
    widgets_draw_button(sb_x, tb_y + 5, search_btn_w, 24, "",
                        state->search_active ? WIDGET_STATE_PRESSED : WIDGET_STATE_NORMAL);
    icon_draw_search_sm(sb_x + 6, tb_y + 9);

    /* 3) Sol Yan Panel (Yerler / Yer Imleri / Aygitlar / Ag) */
    uint32_t sb_h = state->picker_mode ? 40U : EXPLORER_STATUSBAR_H;
    int32_t body_y = tb_y + EXPLORER_TOOLBAR_H;
    uint32_t body_h = (h > EXPLORER_MENUBAR_H + EXPLORER_TOOLBAR_H + sb_h)
                          ? (h - EXPLORER_MENUBAR_H - EXPLORER_TOOLBAR_H - sb_h) : 60;

    graphics_fill_rect(ox, body_y, EXPLORER_SIDEBAR_W, body_h, 0xFFEAF0F6);
    graphics_draw_line(ox + EXPLORER_SIDEBAR_W - 1, body_y,
                       ox + EXPLORER_SIDEBAR_W - 1, body_y + (int32_t)body_h, 0xFFAEBFCE);

    int32_t sy = body_y + 6;
    graphics_draw_string(ox + 8, sy, "Yerler", 0xFF476075, 0, 1); sy += 16;
    explorer_draw_sidebar_row(ox, sy, EXPLORER_SIDEBAR_W - 2, "This PC",
                              strcmp(state->path, VPATH_COMPUTER) == 0, EXP_ITEM_VIRTUAL_COMPUTER); sy += 22;
    explorer_draw_sidebar_row(ox, sy, EXPLORER_SIDEBAR_W - 2, "GOROS",
                              strcmp(state->path, "/Home") == 0, EXP_ITEM_VIRTUAL_HOME); sy += 22;
    explorer_draw_sidebar_row(ox, sy, EXPLORER_SIDEBAR_W - 2, "Desktop",
                              strcmp(state->path, "/Home/Desktop") == 0, EXP_ITEM_VIRTUAL_DESKTOP); sy += 22;
    explorer_draw_sidebar_row(ox, sy, EXPLORER_SIDEBAR_W - 2, "Documents",
                              strcmp(state->path, explorer_docs_path()) == 0, EXP_ITEM_VIRTUAL_DOCS); sy += 22;
    explorer_draw_sidebar_row(ox, sy, EXPLORER_SIDEBAR_W - 2, "Recent",
                              strcmp(state->path, VPATH_RECENT) == 0, EXP_ITEM_VFS_DIR); sy += 22;
    explorer_draw_sidebar_row(ox, sy, EXPLORER_SIDEBAR_W - 2, "Recycle Bin",
                              strcmp(state->path, VPATH_TRASH) == 0, EXP_ITEM_VIRTUAL_TRASH); sy += 26;

    /* Kullanici yer imleri */
    int any_bm = 0;
    for (int i = 0; i < EXPLORER_BOOKMARKS_MAX; i++)
    {
        if (!state->bookmarks[i].used) continue;
        if (!any_bm)
        {
            graphics_draw_string(ox + 8, sy, "Yer Imleri", 0xFF476075, 0, 1);
            sy += 16;
            any_bm = 1;
        }
        if (sy + 22 > body_y + (int32_t)body_h - 90) break;
        explorer_draw_sidebar_row(ox, sy, EXPLORER_SIDEBAR_W - 2, state->bookmarks[i].label,
                                  strcmp(state->path, state->bookmarks[i].path) == 0, EXP_ITEM_VFS_DIR);
        sy += 22;
    }

    if (sy + 44 < body_y + (int32_t)body_h)
    {
        sy += 4;
        graphics_draw_string(ox + 8, sy, "Devices", 0xFF476075, 0, 1); sy += 16;
        explorer_draw_sidebar_row(ox, sy, EXPLORER_SIDEBAR_W - 2, "Local Disk (C:)",
                                  strcmp(state->path, "/C") == 0, EXP_ITEM_VIRTUAL_DRIVE); sy += 22;
        explorer_draw_sidebar_row(ox, sy, EXPLORER_SIDEBAR_W - 2, "File System",
                                  strcmp(state->path, "/") == 0, EXP_ITEM_VFS_DIR); sy += 26;
    }

    if (sy + 38 < body_y + (int32_t)body_h)
    {
        graphics_draw_string(ox + 8, sy, "Network", 0xFF476075, 0, 1); sy += 16;
        explorer_draw_sidebar_row(ox, sy, EXPLORER_SIDEBAR_W - 2, "Browse Network",
                                  strcmp(state->path, VPATH_NETWORK) == 0, EXP_ITEM_VIRTUAL_NETWORK);
    }

    /* 4) Ana Icerik Alani */
    int32_t cx = ox + EXPLORER_SIDEBAR_W;
    uint32_t cw = (w > EXPLORER_SIDEBAR_W) ? (w - EXPLORER_SIDEBAR_W) : 100;
    graphics_fill_rect(cx, body_y, cw, body_h, 0xFFFFFFFF);

    explorer_item_t* items = explorer_items_buf;
    int count = explorer_collect_items(state, items, EXPLORER_MAX_ENTRIES);

    if (strcmp(state->path, VPATH_NETWORK) == 0)
    {
        icon_draw_network_lg(cx + 24, body_y + 20);
        graphics_draw_string(cx + 82, body_y + 26, "Network Connection (Ethernet)", 0xFF1F384E, 0, 1);
        graphics_draw_string(cx + 82, body_y + 44, "QEMU default RTL8139/E1000 network adapter.", 0xFF536C80, 0, 1);
        graphics_draw_string(cx + 82, body_y + 60, "Wi-Fi SSID scanning and network shares are not yet supported.", 0xFF7B8FA1, 0, 1);
    }
    else if (strcmp(state->path, VPATH_TRASH) == 0 && count == 0)
    {
        icon_draw_trash_lg(cx + 24, body_y + 24, 0);
        graphics_draw_string(cx + 82, body_y + 38, "Recycle Bin is empty.", 0xFF5C7386, 0, 1);
    }
    else if (count == 0)
    {
        graphics_draw_string(cx + 20, body_y + 24,
                             state->search[0] ? "No items match your search." : "This folder is empty.",
                             0xFF6B8194, 0, 1);
    }
    else if (state->view_mode == EXP_VIEW_ICON)
    {
        int cols = (int)((cw - 16) / EXPLORER_GRID_CELL_W);
        if (cols < 1) cols = 1;
        int start_idx = state->scroll * cols;
        int vis_rows = (int)((body_h - 12) / EXPLORER_GRID_CELL_H) + 1;

        for (int r = 0; r < vis_rows; r++)
        {
            for (int c = 0; c < cols; c++)
            {
                int idx = start_idx + r * cols + c;
                if (idx >= count) break;
                int32_t ix = cx + 10 + c * EXPLORER_GRID_CELL_W;
                int32_t iy = body_y + 10 + r * EXPLORER_GRID_CELL_H;
                if (iy + 42 > body_y + (int32_t)body_h) break;

                if (idx == state->selected)
                {
                    graphics_fill_rect(ix + 2, iy + 2, EXPLORER_GRID_CELL_W - 8, EXPLORER_GRID_CELL_H - 8, 0xFFD4E8F8);
                    graphics_draw_rect(ix + 2, iy + 2, EXPLORER_GRID_CELL_W - 8, EXPLORER_GRID_CELL_H - 8, 0xFF5D99C9);
                }

                icon_draw_item_lg(ix + 22, iy + 6, &items[idx]);

                char lbl[16];
                size_t nlen = strlen(items[idx].name);
                if (nlen > 14)
                {
                    memcpy(lbl, items[idx].name, 12);
                    lbl[12] = '~'; lbl[13] = '\0';
                }
                else
                {
                    strncpy(lbl, items[idx].name, sizeof(lbl) - 1);
                    lbl[sizeof(lbl) - 1] = '\0';
                }
                int32_t tw = (int32_t)(strlen(lbl) * 6);
                int32_t tx = ix + (EXPLORER_GRID_CELL_W - 4 - tw) / 2;
                if (tx < ix + 4) tx = ix + 4;
                graphics_draw_string(tx, iy + 52, lbl, 0xFF1D3244, 0, 1);
            }
        }
    }
    else /* EXP_VIEW_LIST */
    {
        /* Sutun basliklari */
        graphics_fill_rect(cx, body_y, cw, 22, 0xFFF1F5F9);
        graphics_draw_line(cx, body_y + 21, cx + (int32_t)cw, body_y + 21, 0xFFD0DCE6);
        graphics_draw_string(cx + 30, body_y + 7, "Name", 0xFF435B70, 0, 1);
        graphics_draw_string(cx + (int32_t)cw - 170, body_y + 7, "Type", 0xFF435B70, 0, 1);
        graphics_draw_string(cx + (int32_t)cw - 82, body_y + 7, "Size", 0xFF435B70, 0, 1);

        int vis_rows = (int)((body_h - 24) / EXPLORER_ROW_HEIGHT);
        for (int row = 0; row < vis_rows; row++)
        {
            int idx = state->scroll + row;
            if (idx >= count) break;
            int32_t ry = body_y + 24 + row * EXPLORER_ROW_HEIGHT;
            if (idx == state->selected)
                graphics_fill_rect(cx + 2, ry, cw - 4, EXPLORER_ROW_HEIGHT - 1, 0xFFD4E8F8);
            else if (row & 1)
                graphics_fill_rect(cx + 2, ry, cw - 4, EXPLORER_ROW_HEIGHT - 1, 0xFFF8FBFD);

            icon_draw_item_sm(cx + 8, ry + 5, &items[idx]);
            graphics_draw_string(cx + 30, ry + 9, items[idx].name, 0xFF1F364A, 0, 1);

            const char* kind_lbl = "Folder";
            if (items[idx].kind == EXP_ITEM_VFS_FILE) kind_lbl = "File";
            else if (items[idx].kind == EXP_ITEM_VIRTUAL_COMPUTER) kind_lbl = "System";
            else if (items[idx].kind == EXP_ITEM_VIRTUAL_DRIVE) kind_lbl = "Disk";
            else if (items[idx].kind == EXP_ITEM_VIRTUAL_TRASH) kind_lbl = "Recycle";
            else if (items[idx].kind == EXP_ITEM_TRASH_ENTRY) kind_lbl = "Deleted";
            else if (items[idx].kind == EXP_ITEM_VIRTUAL_NETWORK) kind_lbl = "Network";
            graphics_draw_string(cx + (int32_t)cw - 170, ry + 9, kind_lbl, 0xFF5A7287, 0, 1);

            if (items[idx].kind == EXP_ITEM_VFS_FILE || items[idx].kind == EXP_ITEM_TRASH_ENTRY)
            {
                char sz[24];
                explorer_format_size(items[idx].size, sz, sizeof(sz));
                graphics_draw_string(cx + (int32_t)cw - 82, ry + 9, sz, 0xFF5A7287, 0, 1);
            }
        }
    }

    /* 5) Durum Cubugu (+ Dosya Secici modunda sag altta Iptal / Ac) */
    int32_t sb_y = oy + (int32_t)h - (int32_t)sb_h;
    graphics_fill_rect(ox, sb_y, w, sb_h, 0xFFE3EAF0);
    graphics_draw_line(ox, sb_y, ox + (int32_t)w, sb_y, 0xFFB8C7D4);

    int dirs = 0, files = 0;
    for (int i = 0; i < count; i++)
    {
        if (items[i].kind == EXP_ITEM_VFS_FILE || items[i].kind == EXP_ITEM_TRASH_ENTRY) files++;
        else dirs++;
    }
    char status[140];
    if (state->status_msg[0] != '\0')
        snprintf(status, sizeof(status), "%s", state->status_msg);
    else if (state->selected >= 0 && state->selected < count &&
             (items[state->selected].kind == EXP_ITEM_VFS_FILE || items[state->selected].kind == EXP_ITEM_TRASH_ENTRY))
    {
        char sz[24];
        explorer_format_size(items[state->selected].size, sz, sizeof(sz));
        if (state->picker_mode)
            snprintf(status, sizeof(status), "Selected: %s (%s)", items[state->selected].name, sz);
        else
            snprintf(status, sizeof(status), "%d items (%d folders, %d files)  |  Selected: %s (%s)",
                     count, dirs, files, items[state->selected].name, sz);
    }
    else if (state->picker_mode)
        snprintf(status, sizeof(status), "Select a file and click Open at bottom right.");
    else
        snprintf(status, sizeof(status), "%d items (%d folders, %d files)%s",
                 count, dirs, files, state->clip_valid ? "  |  Clipboard ready" : "");
    graphics_draw_string(ox + 10, sb_y + (state->picker_mode ? 15 : 7), status, 0xFF334C61, 0, 1);

    if (state->picker_mode)
    {
        int32_t btn_y = sb_y + 7;
        int32_t cancel_x = ox + (int32_t)w - 172;
        int32_t open_x = ox + (int32_t)w - 86;
        widgets_draw_button(cancel_x, btn_y, 76, 26, "Cancel", WIDGET_STATE_NORMAL);
        graphics_fill_rect(open_x, btn_y, 76, 26, 0xFF0078D4U);
        graphics_draw_rect(open_x, btn_y, 76, 26, 0xFF005A9EU);
        graphics_draw_string(open_x + 30, btn_y + 8, "Open", 0xFFFFFFFFU, 0, 1);
    }

    /* 6) Acilir Ust Menu */
    explorer_draw_dropdown(state, ox, oy);

    /* 7) Sag Tik Menusu */
    if (state->context_menu_open)
    {
        int32_t mx = state->context_menu_x;
        int32_t my = state->context_menu_y;
        int is_trash = (strcmp(state->path, VPATH_TRASH) == 0);
        int is_zip = (!is_trash && explorer_selected_is_zip(state));
        uint32_t mh = is_trash ? 96 : (is_zip ? 204 : 184);
        if (mx + 200 > (int32_t)w - 6) mx = (int32_t)w - 206;
        if (my + (int32_t)mh > (int32_t)h - 24) my = (int32_t)h - (int32_t)mh - 24;
        if (mx < 4) mx = 4;
        if (my < EXPLORER_MENUBAR_H) my = EXPLORER_MENUBAR_H;
        state->context_menu_x = mx;
        state->context_menu_y = my;

        graphics_fill_rect(ox + mx + 4, oy + my + 4, 200, mh, 0x55000000);
        graphics_fill_rect(ox + mx, oy + my, 200, mh, 0xFFF4F8FC);
        graphics_draw_rect(ox + mx, oy + my, 200, mh, 0xFF6B8DA8);
        if (is_trash)
        {
            graphics_draw_string(ox + mx + 10, oy + my + 10, "Undo", 0xFF1F364A, 0, 1);
            graphics_draw_string(ox + mx + 10, oy + my + 32, "Delete Permanently", 0xFFB03030, 0, 1);
            graphics_draw_string(ox + mx + 10, oy + my + 54, "Empty Bin", 0xFFB03030, 0, 1);
            graphics_draw_string(ox + mx + 10, oy + my + 74, "Refresh", 0xFF476075, 0, 1);
        }
        else
        {
            int32_t row_y = oy + my + 8;
            graphics_draw_string(ox + mx + 10, row_y, "Open", 0xFF1F364A, 0, 1); row_y += 20;
            graphics_draw_string(ox + mx + 10, row_y, "Open in PowerShell", 0xFF012456, 0, 1); row_y += 20;
            if (is_zip)
            {
                graphics_draw_string(ox + mx + 10, row_y, "Extract Here", 0xFF1A5A96, 0, 1);
                row_y += 20;
            }
            graphics_draw_string(ox + mx + 10, row_y, "New Folder", 0xFF1F364A, 0, 1); row_y += 20;
            graphics_draw_string(ox + mx + 10, row_y, "New Text Document", 0xFF1F364A, 0, 1); row_y += 20;
            graphics_draw_string(ox + mx + 10, row_y, "Cut / Copy", 0xFF1F364A, 0, 1); row_y += 20;
            graphics_draw_string(ox + mx + 10, row_y, "Paste", 0xFF1F364A, 0, 1); row_y += 20;
            graphics_draw_string(ox + mx + 10, row_y, "Properties", 0xFF1F364A, 0, 1); row_y += 20;
            graphics_draw_string(ox + mx + 10, row_y, "Delete (Recycle Bin)", 0xFFB03030, 0, 1); row_y += 18;
            graphics_draw_string(ox + mx + 10, row_y, "Refresh", 0xFF476075, 0, 1);
        }
    }
}

/* ==================== Fare & Klavye Olaylari ==================== */

static void explorer_handle_menu_action(gui_window_t* window, explorer_state_t* state, int menu, int item)
{
    state->active_menu = -1;
    switch (menu)
    {
        case 0: /* Dosya */
            if (item == 0) explorer_create_item(state, 1);
            else if (item == 1) explorer_create_item(state, 0);
            else if (item == 2)
            {
                explorer_item_t* items = explorer_items_buf;
                int cnt = explorer_collect_items(state, items, EXPLORER_MAX_ENTRIES);
                if (state->selected >= 0 && state->selected < cnt)
                    explorer_open_item(state, &items[state->selected]);
            }
            else if (item == 3) explorer_show_properties(state);
            else if (item == 4) { window_destroy(window); return; }
            break;
        case 1: /* Duzen */
            if (item == 0) explorer_clipboard_set(state, 1);
            else if (item == 1) explorer_clipboard_set(state, 0);
            else if (item == 2) explorer_paste(state);
            else if (item == 3) explorer_delete_selected(state);
            else if (item == 4) { recycle_bin_empty(); explorer_set_status(state, "Recycle Bin emptied."); }
            break;
        case 2: /* Gorunum */
            if (item == 0) { state->view_mode = EXP_VIEW_ICON; state->scroll = 0; }
            else if (item == 1) { state->view_mode = EXP_VIEW_LIST; state->scroll = 0; }
            else if (item == 2) state->show_hidden = !state->show_hidden;
            else if (item == 3) state->sort_mode = EXP_SORT_NAME;
            else if (item == 4) state->sort_mode = EXP_SORT_SIZE;
            else if (item == 5) explorer_set_status(state, "Refreshed.");
            break;
        case 3: /* Git */
            if (item == 0) explorer_go_back(state);
            else if (item == 1) explorer_go_forward(state);
            else if (item == 2) explorer_go_up(state);
            else if (item == 3) explorer_navigate(state, VPATH_COMPUTER, 1);
            else if (item == 4) explorer_navigate(state, "/Home", 1);
            else if (item == 5) explorer_navigate(state, "/Home/Desktop", 1);
            else if (item == 6) explorer_navigate(state, explorer_docs_path(), 1);
            else if (item == 7) explorer_navigate(state, VPATH_TRASH, 1);
            break;
        case 4: /* Yer Imi */
            if (item == 0) explorer_add_bookmark(state);
            else if (item == 1)
            {
                memset(state->bookmarks, 0, sizeof(state->bookmarks));
                explorer_set_status(state, "Bookmarks cleared.");
            }
            break;
        case 5: /* Yardim */
            if (item == 0)
                explorer_show_text_dialog("Shortcuts", "GOROS File Explorer",
                    "Backspace : Up folder\nEnter     : Open selected\nDelete/x  : Move to Recycle Bin\nv         : Toggle Icon/List view\nh         : Show/hide hidden files\nr         : Refresh\nw / s     : Scroll Up / Down\nEsc       : Close menu\n",
                    430, 220);
            else if (item == 1)
                explorer_show_text_dialog("About", "GOROS File Explorer 2.4",
                    "GOROS 2.4 File Explorer.\n\nFeatures:\n- Top menu bar (File, Edit, View, Go, Bookmarks, Help)\n- Back / Forward history, Search and Sort\n- Places, Bookmarks, Devices and Network sidebar\n- Custom icons for This PC, Desktop, Documents, Recycle Bin\n- Icon (Grid) and List views\n",
                    460, 240);
            break;
    }
}

static void explorer_mouse(gui_window_t* window, int32_t x, int32_t y, uint8_t buttons)
{
    explorer_state_t* state = (explorer_state_t*)window->user_data;
    uint32_t w = window->width;
    uint32_t h = window->height - GUI_TITLEBAR_HEIGHT;
    int32_t tb_y = EXPLORER_MENUBAR_H;
    uint32_t sb_h = state->picker_mode ? 40U : EXPLORER_STATUSBAR_H;
    int32_t body_y = tb_y + EXPLORER_TOOLBAR_H;
    uint32_t body_h = (h > EXPLORER_MENUBAR_H + EXPLORER_TOOLBAR_H + sb_h)
                          ? (h - EXPLORER_MENUBAR_H - EXPLORER_TOOLBAR_H - sb_h) : 60;

    if (state->picker_mode && (buttons & MOUSE_BUTTON_LEFT))
    {
        int32_t sb_y = (int32_t)h - (int32_t)sb_h;
        int32_t btn_y = sb_y + 7;
        int32_t cancel_x = (int32_t)w - 172;
        int32_t open_x = (int32_t)w - 86;
        if (y >= btn_y && y < btn_y + 26)
        {
            if (x >= cancel_x && x < cancel_x + 76)
            {
                window_destroy(window);
                return;
            }
            if (x >= open_x && x < open_x + 76)
            {
                explorer_item_t* items = explorer_items_buf;
                int count = explorer_collect_items(state, items, EXPLORER_MAX_ENTRIES);
                if (state->selected >= 0 && state->selected < count)
                {
                    explorer_open_item(state, &items[state->selected]);
                }
                else
                {
                    explorer_set_status(state, "Select a file first.");
                    compositor_invalidate();
                }
                return;
            }
        }
    }

    if (buttons & MOUSE_BUTTON_RIGHT)
    {
        state->active_menu = -1;
        if (x >= EXPLORER_SIDEBAR_W && y >= body_y && y < body_y + (int32_t)body_h)
        {
            explorer_item_t* items = explorer_items_buf;
            int count = explorer_collect_items(state, items, EXPLORER_MAX_ENTRIES);
            int index = -1;
            if (state->view_mode == EXP_VIEW_ICON)
            {
                uint32_t cw = (w > EXPLORER_SIDEBAR_W) ? (w - EXPLORER_SIDEBAR_W) : 100;
                int cols = (int)((cw - 16) / EXPLORER_GRID_CELL_W);
                if (cols < 1) cols = 1;
                int col = (x - EXPLORER_SIDEBAR_W - 10) / EXPLORER_GRID_CELL_W;
                int row = (y - body_y - 10) / EXPLORER_GRID_CELL_H;
                if (col >= 0 && col < cols && row >= 0)
                    index = (state->scroll + row) * cols + col;
            }
            else
            {
                int row = (y - body_y - 24) / EXPLORER_ROW_HEIGHT;
                if (y >= body_y + 24 && row >= 0)
                    index = state->scroll + row;
            }
            if (index >= 0 && index < count)
                state->selected = index;

            state->context_menu_x = x;
            state->context_menu_y = y;
            state->context_menu_open = 1;
            compositor_invalidate();
        }
        return;
    }
    if ((buttons & MOUSE_BUTTON_LEFT) == 0)
        return;

    /* Acilir ust menu tiklama */
    if (state->active_menu >= 0)
    {
        int m = state->active_menu;
        int32_t mx = explorer_menus[m].x;
        int32_t my = EXPLORER_MENUBAR_H;
        int counts[6] = { 5, 5, 6, 8, 2, 2 };
        uint32_t mh = (uint32_t)(counts[m] * 22 + 8);
        if (widgets_point_in_rect(x, y, mx, my, 196, mh))
        {
            int item = (y - my - 4) / 22;
            if (item >= 0 && item < counts[m])
                explorer_handle_menu_action(window, state, m, item);
            compositor_invalidate();
            return;
        }
    }

    /* Menu cubugu basliklari */
    if (y >= 0 && y < EXPLORER_MENUBAR_H)
    {
        for (int i = 0; i < EXPLORER_MENU_COUNT; i++)
        {
            if (widgets_point_in_rect(x, y, explorer_menus[i].x, 0,
                                      (uint32_t)explorer_menus[i].w, EXPLORER_MENUBAR_H))
            {
                state->active_menu = (state->active_menu == i) ? -1 : i;
                state->context_menu_open = 0;
                compositor_invalidate();
                return;
            }
        }
        state->active_menu = -1;
        compositor_invalidate();
        return;
    }
    state->active_menu = -1;

    /* Sag tik menusu tiklama */
    if (state->context_menu_open)
    {
        int32_t mx = state->context_menu_x;
        int32_t my = state->context_menu_y;
        int is_trash = (strcmp(state->path, VPATH_TRASH) == 0);
        int is_zip = (!is_trash && explorer_selected_is_zip(state));
        uint32_t mh = is_trash ? 96 : (is_zip ? 204 : 184);
        if (widgets_point_in_rect(x, y, mx, my, 200, mh))
        {
            if (is_trash)
            {
                if (y < my + 24) explorer_restore_selected(state);
                else if (y < my + 46) explorer_delete_selected(state);
                else if (y < my + 68) { recycle_bin_empty(); explorer_set_status(state, "Recycle Bin emptied."); }
            }
            else
            {
                int32_t off = is_zip ? 40 : 20;
                if (y < my + 22)
                {
                    explorer_item_t* items = explorer_items_buf;
                    int cnt = explorer_collect_items(state, items, EXPLORER_MAX_ENTRIES);
                    if (state->selected >= 0 && state->selected < cnt)
                        explorer_open_item(state, &items[state->selected]);
                }
                else if (y < my + 42) explorer_open_powershell_here(state);
                else if (is_zip && y < my + 62) explorer_extract_selected_zip(state);
                else if (y < my + 42 + off) explorer_create_item(state, 1);
                else if (y < my + 62 + off) explorer_create_item(state, 0);
                else if (y < my + 82 + off) explorer_clipboard_set(state, 0);
                else if (y < my + 102 + off) explorer_paste(state);
                else if (y < my + 122 + off) explorer_show_properties(state);
                else if (y < my + 142 + off) explorer_delete_selected(state);
            }
            state->context_menu_open = 0;
            compositor_invalidate();
            return;
        }
        state->context_menu_open = 0;
    }

    /* Arac cubugu */
    if (y >= tb_y && y < tb_y + EXPLORER_TOOLBAR_H)
    {
        if (widgets_point_in_rect(x, y, 6, tb_y + 5, 26, 24)) { explorer_go_back(state); compositor_invalidate(); return; }
        if (widgets_point_in_rect(x, y, 35, tb_y + 5, 26, 24)) { explorer_go_forward(state); compositor_invalidate(); return; }
        if (widgets_point_in_rect(x, y, 64, tb_y + 5, 26, 24)) { explorer_go_up(state); compositor_invalidate(); return; }
        if (widgets_point_in_rect(x, y, 93, tb_y + 5, 26, 24)) { explorer_navigate(state, "/Home", 1); compositor_invalidate(); return; }

        uint32_t search_btn_w = 28;
        uint32_t view_btn_w = 48;
        uint32_t addr_w = (w > 220) ? (w - 126 - search_btn_w - view_btn_w - 18) : 60;
        int32_t vb_x = 126 + (int32_t)addr_w + 4;
        int32_t sb_x = vb_x + (int32_t)view_btn_w + 4;

        if (widgets_point_in_rect(x, y, vb_x, tb_y + 5, view_btn_w, 24))
        {
            state->view_mode = (state->view_mode == EXP_VIEW_ICON) ? EXP_VIEW_LIST : EXP_VIEW_ICON;
            state->scroll = 0;
            compositor_invalidate();
            return;
        }
        if (widgets_point_in_rect(x, y, sb_x, tb_y + 5, search_btn_w, 24))
        {
            state->search_active = !state->search_active;
            state->address_editing = 0;
            if (!state->search_active) state->search[0] = '\0';
            compositor_invalidate();
            return;
        }
        if (widgets_point_in_rect(x, y, 126, tb_y + 5, addr_w, 24))
        {
            if (!state->search_active)
            {
                state->address_editing = 1;
                explorer_sync_address(state);
            }
            compositor_invalidate();
            return;
        }
        return;
    }

    /* Sol yan panel tiklama */
    if (x < EXPLORER_SIDEBAR_W && y >= body_y && y < body_y + (int32_t)body_h)
    {
        int32_t sy = body_y + 22;
        if (y >= sy && y < sy + 22) { explorer_navigate(state, VPATH_COMPUTER, 1); compositor_invalidate(); return; } sy += 22;
        if (y >= sy && y < sy + 22) { explorer_navigate(state, "/Home", 1); compositor_invalidate(); return; } sy += 22;
        if (y >= sy && y < sy + 22) { explorer_navigate(state, "/Home/Desktop", 1); compositor_invalidate(); return; } sy += 22;
        if (y >= sy && y < sy + 22) { explorer_navigate(state, explorer_docs_path(), 1); compositor_invalidate(); return; } sy += 22;
        if (y >= sy && y < sy + 22) { explorer_navigate(state, VPATH_RECENT, 1); compositor_invalidate(); return; } sy += 22;
        if (y >= sy && y < sy + 22) { explorer_navigate(state, VPATH_TRASH, 1); compositor_invalidate(); return; } sy += 26;

        int any_bm = 0;
        for (int i = 0; i < EXPLORER_BOOKMARKS_MAX; i++)
        {
            if (!state->bookmarks[i].used) continue;
            if (!any_bm) { sy += 16; any_bm = 1; }
            if (sy + 22 > body_y + (int32_t)body_h - 90) break;
            if (y >= sy && y < sy + 22) { explorer_navigate(state, state->bookmarks[i].path, 1); compositor_invalidate(); return; }
            sy += 22;
        }
        if (sy + 44 < body_y + (int32_t)body_h)
        {
            sy += 20;
            if (y >= sy && y < sy + 22) { explorer_navigate(state, "/C", 1); compositor_invalidate(); return; } sy += 22;
            if (y >= sy && y < sy + 22) { explorer_navigate(state, "/", 1); compositor_invalidate(); return; } sy += 26;
        }
        if (sy + 38 < body_y + (int32_t)body_h)
        {
            sy += 16;
            if (y >= sy && y < sy + 22) { explorer_navigate(state, VPATH_NETWORK, 1); compositor_invalidate(); return; }
        }
        return;
    }

    /* Ana icerik alani tiklama */
    if (x < EXPLORER_SIDEBAR_W || y < body_y || y >= body_y + (int32_t)body_h)
        return;
    state->address_editing = 0;

    explorer_item_t* items = explorer_items_buf;
    int count = explorer_collect_items(state, items, EXPLORER_MAX_ENTRIES);
    int index = -1;

    if (state->view_mode == EXP_VIEW_ICON)
    {
        uint32_t cw = (w > EXPLORER_SIDEBAR_W) ? (w - EXPLORER_SIDEBAR_W) : 100;
        int cols = (int)((cw - 16) / EXPLORER_GRID_CELL_W);
        if (cols < 1) cols = 1;
        int col = (x - EXPLORER_SIDEBAR_W - 10) / EXPLORER_GRID_CELL_W;
        int row = (y - body_y - 10) / EXPLORER_GRID_CELL_H;
        if (col >= 0 && col < cols && row >= 0)
            index = (state->scroll + row) * cols + col;
    }
    else
    {
        int row = (y - body_y - 24) / EXPLORER_ROW_HEIGHT;
        if (y >= body_y + 24 && row >= 0)
            index = state->scroll + row;
    }

    if (index < 0 || index >= count)
    {
        state->selected = -1;
        compositor_invalidate();
        return;
    }

    uint64_t now = scheduler_get_ticks();
    if (state->last_click_index == index && now - state->last_click_tick <= 500)
    {
        state->selected = index;
        explorer_open_item(state, &items[index]);
        state->last_click_index = -1;
    }
    else
    {
        state->selected = index;
        state->last_click_index = index;
        state->last_click_tick = now;
    }
    compositor_invalidate();
}

static void explorer_scroll(gui_window_t* window, int32_t x, int32_t y, int8_t wheel)
{
    explorer_state_t* state = (explorer_state_t*)window->user_data;
    if (state == NULL || wheel == 0 || state->address_editing || state->context_menu_open)
        return;
    if (x < EXPLORER_SIDEBAR_W || y < EXPLORER_MENUBAR_H + EXPLORER_TOOLBAR_H)
        return;

    explorer_item_t* items = explorer_items_buf;
    int count = explorer_collect_items(state, items, EXPLORER_MAX_ENTRIES);
    int next = state->scroll - (int)wheel * (state->view_mode == EXP_VIEW_ICON ? 1 : 3);
    if (next < 0) next = 0;
    if (next >= count) next = count > 0 ? count - 1 : 0;
    if (next != state->scroll)
    {
        state->scroll = next;
        compositor_invalidate();
    }
}

static void explorer_key(gui_window_t* window, char key)
{
    explorer_state_t* state = (explorer_state_t*)window->user_data;

    if (key == 27) /* Escape */
    {
        state->active_menu = -1;
        state->context_menu_open = 0;
        state->address_editing = 0;
        state->search_active = 0;
        state->search[0] = '\0';
        compositor_invalidate();
        return;
    }

    if (state->search_active)
    {
        if (key == '\b')
        {
            size_t len = strlen(state->search);
            if (len > 0) state->search[len - 1] = '\0';
        }
        else if (key >= 32 && key < 127)
        {
            size_t len = strlen(state->search);
            if (len + 1 < sizeof(state->search))
            {
                state->search[len] = key;
                state->search[len + 1] = '\0';
            }
        }
        state->scroll = 0;
        compositor_invalidate();
        return;
    }

    if (state->address_editing)
    {
        if (key == '\n' || key == '\r')
        {
            char internal_path[VFS_PATH_MAX];
            if (explorer_display_to_path(state, state->address, internal_path, sizeof(internal_path)))
            {
                if (explorer_is_virtual(internal_path))
                    explorer_navigate(state, internal_path, 1);
                else
                {
                    vfs_node_t* node = vfs_lookup(internal_path);
                    if (node != NULL && node->type == VFS_TYPE_DIRECTORY)
                        explorer_navigate(state, internal_path, 1);
                    else if (node != NULL && node->type == VFS_TYPE_FILE)
                    {
                        explorer_open_file(internal_path);
                        state->address_editing = 0;
                        explorer_sync_address(state);
                    }
                    else
                    {
                        explorer_sync_address(state);
                        state->address_editing = 0;
                    }
                }
            }
            else
            {
                explorer_sync_address(state);
                state->address_editing = 0;
            }
        }
        else if (key == '\b')
        {
            size_t len = strlen(state->address);
            if (len > 0) state->address[len - 1] = '\0';
        }
        else if (key >= 32 && key < 127)
        {
            size_t len = strlen(state->address);
            if (len + 1 < sizeof(state->address))
            {
                state->address[len] = key;
                state->address[len + 1] = '\0';
            }
        }
        compositor_invalidate();
        return;
    }

    if (key == '\b')
        explorer_go_up(state);
    else if (key == '\n' || key == '\r')
    {
        explorer_item_t* items = explorer_items_buf;
        int count = explorer_collect_items(state, items, EXPLORER_MAX_ENTRIES);
        if (state->selected >= 0 && state->selected < count)
            explorer_open_item(state, &items[state->selected]);
    }
    else if (key == 'w' && state->scroll > 0)
        state->scroll--;
    else if (key == 's')
        state->scroll++;
    else if (key == 'v')
    {
        state->view_mode = (state->view_mode == EXP_VIEW_ICON) ? EXP_VIEW_LIST : EXP_VIEW_ICON;
        state->scroll = 0;
    }
    else if (key == 'h')
        state->show_hidden = !state->show_hidden;
    else if (key == 'r')
        explorer_set_status(state, "Refreshed.");
    else if (key == 0x7F || key == 'x')
        explorer_delete_selected(state);

    compositor_invalidate();
}

static void explorer_close(gui_window_t* window)
{
    kfree(window->user_data);
    window->user_data = NULL;
}

gui_window_t* explorer_open_file_path(const char* path)
{
    return explorer_open_file(path);
}

gui_window_t* explorer_open_path(const char* path)
{
    if (path == NULL || path[0] == '\0')
        path = VPATH_COMPUTER;
    if (!explorer_is_virtual(path))
    {
        vfs_node_t* node = vfs_lookup(path);
        if (node == NULL || node->type != VFS_TYPE_DIRECTORY)
            path = VPATH_COMPUTER;
    }

    explorer_state_t* state = (explorer_state_t*)kcalloc(1, sizeof(*state));
    if (state == NULL) return NULL;

    strncpy(state->path, path, sizeof(state->path) - 1);
    state->selected = -1;
    state->last_click_index = -1;
    state->active_menu = -1;
    state->view_mode = EXP_VIEW_ICON;
    state->sort_mode = EXP_SORT_NAME;
    state->show_hidden = 0;

    strncpy(state->history[0], path, VFS_PATH_MAX - 1);
    state->history_count = 1;
    state->history_pos = 0;

    explorer_sync_address(state);
    explorer_add_recent(state, path);

    gui_window_t* window = window_create("File Explorer", 110, 62, 820, 520, explorer_draw);
    if (window == NULL)
    {
        kfree(state);
        return NULL;
    }

    state->self_window = window;
    window->user_data = state;
    window->on_mouse = explorer_mouse;
    window->on_scroll = explorer_scroll;
    window->on_key = explorer_key;
    window->on_close = explorer_close;
    return window;
}

gui_window_t* explorer_open_file_picker(const char* title, const char* initial_path, void (*on_select)(const char* path))
{
    gui_window_t* window = explorer_open_path(initial_path ? initial_path : "/C");
    if (window == NULL) return NULL;
    if (title != NULL && title[0] != '\0')
    {
        strncpy(window->title, title, sizeof(window->title) - 1);
        window->title[sizeof(window->title) - 1] = '\0';
    }
    explorer_state_t* state = (explorer_state_t*)window->user_data;
    if (state != NULL)
    {
        state->picker_mode = 1;
        state->picker_on_select = on_select;
        state->self_window = window;
    }
    compositor_invalidate();
    return window;
}

gui_window_t* explorer_open(void)
{
    return explorer_open_path(VPATH_COMPUTER);
}
