#include "kernel.h"
#include "win32.h"
#include "win32_internal.h"

/* GOROS 2.4 - Win32 Uyumluluk Cekirdegi
 * Handle tablosu, Win32 heap, PEB/TEB, yol/dize donusumleri ve DLL export cozumu.
 */

win32_handle_t w32_handles[W32_MAX_HANDLES];
GOROS_PEB*     w32_peb = NULL;
GOROS_TEB*     w32_teb = NULL;
char           w32_cmdline_a[512] = "GorkemNET.exe";
WCHAR          w32_cmdline_w[512];
uint64_t       w32_heap_base = 0;
uint64_t       w32_heap_size = 0;

static uint64_t w32_heap_end = 0;

int w32_alloc_handle(win32_handle_kind_t kind)
{
    for (int i = 0; i < W32_MAX_HANDLES; i++)
    {
        if (w32_handles[i].kind == W32_HANDLE_NONE)
        {
            memset(&w32_handles[i], 0, sizeof(w32_handles[i]));
            w32_handles[i].kind = kind;
            return i + 4;
        }
    }
    win32_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
    return -1;
}

void w32_free_handle(int handle)
{
    int idx = handle - 4;
    if (idx < 0 || idx >= W32_MAX_HANDLES) return;
    memset(&w32_handles[idx], 0, sizeof(w32_handles[idx]));
}

win32_handle_t* w32_get_handle(void* h, win32_handle_kind_t kind)
{
    uintptr_t v = (uintptr_t)h;
    if (v < 4 || v > (uintptr_t)(W32_MAX_HANDLES + 3)) return NULL;
    int idx = (int)v - 4;
    win32_handle_t* entry = &w32_handles[idx];
    if (entry->kind == W32_HANDLE_NONE) return NULL;
    if (kind != W32_HANDLE_NONE && entry->kind != kind) return NULL;
    return entry;
}

uint32_t win32_get_last_error(void)
{
    return (w32_teb != NULL) ? w32_teb->LastErrorValue : 0;
}

void win32_set_last_error(uint32_t err)
{
    if (w32_teb != NULL) w32_teb->LastErrorValue = err;
}

static void w32_setup_heap(uint64_t base, uint64_t size)
{
    w32_heap_base = GOROS_ALIGN_UP(base, 16);
    w32_heap_end  = base + size;
    w32_heap_size = w32_heap_end - w32_heap_base;

    w32_heap_block_t* head = (w32_heap_block_t*)(uintptr_t)w32_heap_base;
    head->size = (uint32_t)(w32_heap_size - sizeof(w32_heap_block_t));
    head->magic = W32_HEAP_MAGIC;
    head->free = 1;
    head->next = NULL;
}

void* win32_heap_alloc(size_t bytes, int zero)
{
    if (w32_heap_base == 0) return NULL;
    size_t need = (bytes + 15U) & ~15U;
    if (need < sizeof(w32_heap_block_t)) need = sizeof(w32_heap_block_t);

    w32_heap_block_t* cur = (w32_heap_block_t*)(uintptr_t)w32_heap_base;
    while (cur != NULL && cur->magic == W32_HEAP_MAGIC)
    {
        if (cur->free && cur->size >= need)
        {
            size_t leftover = cur->size - need;
            if (leftover >= sizeof(w32_heap_block_t) + 16U)
            {
                w32_heap_block_t* next = (w32_heap_block_t*)((uint8_t*)cur + sizeof(w32_heap_block_t) + need);
                next->size = (uint32_t)(leftover - sizeof(w32_heap_block_t));
                next->magic = W32_HEAP_MAGIC;
                next->free = 1;
                next->next = cur->next;
                cur->size = (uint32_t)need;
                cur->next = next;
            }
            cur->free = 0;
            void* ptr = (uint8_t*)cur + sizeof(w32_heap_block_t);
            if (zero) memset(ptr, 0, need);
            return ptr;
        }
        cur = cur->next;
    }
    win32_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
    return NULL;
}

int win32_heap_free(void* ptr)
{
    if (ptr == NULL) return 1;
    w32_heap_block_t* blk = (w32_heap_block_t*)((uint8_t*)ptr - sizeof(w32_heap_block_t));
    if (blk->magic != W32_HEAP_MAGIC) return 0;
    blk->free = 1;

    /* Birlesen bos bloklari topla */
    w32_heap_block_t* cur = (w32_heap_block_t*)(uintptr_t)w32_heap_base;
    while (cur != NULL && cur->next != NULL)
    {
        if (cur->free && cur->next->free)
        {
            w32_heap_block_t* nxt = cur->next;
            cur->size += (uint32_t)(sizeof(w32_heap_block_t) + nxt->size);
            cur->next = nxt->next;
            continue;
        }
        cur = cur->next;
    }
    return 1;
}

void* win32_heap_realloc(void* ptr, size_t bytes)
{
    if (ptr == NULL) return win32_heap_alloc(bytes, 0);
    if (bytes == 0) { win32_heap_free(ptr); return NULL; }
    w32_heap_block_t* blk = (w32_heap_block_t*)((uint8_t*)ptr - sizeof(w32_heap_block_t));
    if (blk->magic != W32_HEAP_MAGIC) return NULL;
    if (blk->size >= bytes) return ptr;

    void* np = win32_heap_alloc(bytes, 0);
    if (np == NULL) return NULL;
    memcpy(np, ptr, blk->size);
    win32_heap_free(ptr);
    return np;
}

/* Implicit TLS array for TEB->ThreadLocalStoragePointer (gs:[0x58]).
 * MSVC/MinGW x64 code reads [gs:0x58] -> [tls_index*8] -> [offset] for
 * thread-safe static locals (_Init_thread_header) and __declspec(thread). */
#define W32_IMPLICIT_TLS_MAX       64
#define W32_IMPLICIT_TLS_SLOT_SIZE 256
static uint64_t w32_implicit_tls_ptrs[W32_IMPLICIT_TLS_MAX];
static uint8_t  w32_implicit_tls_slots[W32_IMPLICIT_TLS_MAX][W32_IMPLICIT_TLS_SLOT_SIZE];

void win32_set_implicit_tls_slot(uint32_t index, void* block)
{
    if (index < W32_IMPLICIT_TLS_MAX && block != NULL)
        w32_implicit_tls_ptrs[index] = (uint64_t)(uintptr_t)block;
}

uint32_t win32_alloc_implicit_tls_slot(void* block)
{
    static uint32_t next_slot = 0;
    uint32_t idx = next_slot;
    if (idx >= W32_IMPLICIT_TLS_MAX)
        idx = W32_IMPLICIT_TLS_MAX - 1;
    else
        next_slot++;
    if (block != NULL)
        w32_implicit_tls_ptrs[idx] = (uint64_t)(uintptr_t)block;
    return idx;
}

void win32_runtime_init(GOROS_PEB* peb, GOROS_TEB* teb, const char* cmdline,
                        uint64_t heap_base, uint64_t heap_size)
{
    memset(w32_handles, 0, sizeof(w32_handles));
    memset(w32_implicit_tls_slots, 0, sizeof(w32_implicit_tls_slots));
    for (uint32_t i = 0; i < W32_IMPLICIT_TLS_MAX; i++)
        w32_implicit_tls_ptrs[i] = (uint64_t)(uintptr_t)w32_implicit_tls_slots[i];

    w32_peb = peb;
    w32_teb = teb;

    if (cmdline != NULL && cmdline[0] != '\0')
        strncpy(w32_cmdline_a, cmdline, sizeof(w32_cmdline_a) - 1);
    else
        strcpy(w32_cmdline_a, "GorkemNET.exe");
    w32_cmdline_a[sizeof(w32_cmdline_a) - 1] = '\0';
    w32_utf8_to_wide(w32_cmdline_a, w32_cmdline_w, 512);

    w32_setup_heap(heap_base, heap_size);

    if (w32_peb != NULL)
    {
        memset(w32_peb, 0, sizeof(*w32_peb));
        strncpy(w32_peb->CommandLine, w32_cmdline_a, sizeof(w32_peb->CommandLine) - 1);
        w32_peb->ProcessParameters = (uint64_t)(uintptr_t)w32_peb->CommandLine;
        w32_peb->ProcessHeap = w32_heap_base;
    }
    if (w32_teb != NULL)
    {
        w32_teb->LastErrorValue = 0;
        w32_teb->Self = (uint64_t)(uintptr_t)w32_teb;
        w32_teb->ThreadLocalStoragePtr = (uint64_t)(uintptr_t)w32_implicit_tls_ptrs;
        w32_teb->ProcessEnvironmentBlock = (uint64_t)(uintptr_t)w32_peb;
        w32_teb->StackBase = USER_STACK_TOP;
        w32_teb->StackLimit = USER_STACK_TOP - ((uint64_t)USER_STACK_PAGES * PAGE_SIZE);
        w32_teb->UniqueProcessId = 1;
        w32_teb->UniqueThreadId = (uint64_t)(thread_current() ? thread_current()->tid : 1);
    }
    w32_msg_reset_quit();
}

/* ==================== Dize / yol yardimcilari ==================== */

size_t w32_wide_len(const WCHAR* s)
{
    size_t n = 0;
    if (s == NULL) return 0;
    while (s[n] != 0) n++;
    return n;
}

int w32_wide_eq(const WCHAR* a, const WCHAR* b)
{
    if (a == NULL || b == NULL) return a == b;
    while (*a && *b)
    {
        if (*a != *b) return 0;
        a++; b++;
    }
    return *a == 0 && *b == 0;
}

void w32_wcsncpy(WCHAR* dst, const WCHAR* src, size_t max)
{
    if (dst == NULL || max == 0) return;
    size_t i = 0;
    if (src != NULL)
    {
        while (i + 1 < max && src[i] != 0) { dst[i] = src[i]; i++; }
    }
    dst[i] = 0;
}

int w32_wcsncmp(const WCHAR* a, const WCHAR* b, size_t max)
{
    if (a == NULL || b == NULL) return a == b ? 0 : 1;
    for (size_t i = 0; i < max; i++)
    {
        if (a[i] != b[i]) return (a[i] < b[i]) ? -1 : 1;
        if (a[i] == 0) return 0;
    }
    return 0;
}

int w32_lock_xchg(volatile uint32_t* ptr, uint32_t val)
{
    uint32_t old = val;
    __asm__ volatile("xchgl %0, %1" : "+r"(old) : "m"(*ptr) : "memory");
    return (int)old;
}

void w32_lock_init(volatile uint32_t* ptr)
{
    __asm__ volatile("movl $0, %0" : "=m"(*ptr) : : "memory");
}

void w32_spin_acquire(volatile uint32_t* ptr)
{
    uint32_t spins = 0;
    while (w32_lock_xchg(ptr, 1) != 0)
    {
        if (++spins > 10000U)
        {
            log_warn("win32: spinlock zaman asimi (ptr=0x%llx), devam ediliyor",
                     (unsigned long long)(uintptr_t)ptr);
            return;
        }
        thread_yield();
    }
}

void w32_spin_release(volatile uint32_t* ptr)
{
    __asm__ volatile("movl $0, %0" : "=m"(*ptr) : : "memory");
}

int w32_wieq(const char* a, const char* b)
{
    if (a == NULL || b == NULL) return a == b;
    while (*a && *b)
    {
        char ca = (*a >= 'A' && *a <= 'Z') ? (char)(*a - 'A' + 'a') : *a;
        char cb = (*b >= 'A' && *b <= 'Z') ? (char)(*b - 'A' + 'a') : *b;
        if (ca != cb) return 0;
        a++; b++;
    }
    return *a == '\0' && *b == '\0';
}

void w32_utf8_to_wide(const char* src, WCHAR* dst, size_t dst_chars)
{
    if (dst == NULL || dst_chars == 0) return;
    size_t i = 0;
    if (src != NULL)
    {
        while (*src && i + 1 < dst_chars)
        {
            uint8_t c = (uint8_t)*src++;
            WCHAR wc = c;
            if (c >= 0xC2 && c <= 0xDF && (*src & 0xC0) == 0x80)
                wc = (WCHAR)(((c & 0x1F) << 6) | ((uint8_t)*src++ & 0x3F));
            else if (c >= 0xE0 && c <= 0xEF && (*src & 0xC0) == 0x80)
            {
                uint8_t c2 = (uint8_t)*src++;
                if ((*src & 0xC0) == 0x80)
                    wc = (WCHAR)(((c & 0x0F) << 12) | ((c2 & 0x3F) << 6) | ((uint8_t)*src++ & 0x3F));
            }
            dst[i++] = wc;
        }
    }
    dst[i] = 0;
}

size_t w32_wide_to_utf8(const WCHAR* src, char* dst, size_t dst_bytes)
{
    size_t out = 0;
    if (src == NULL || dst == NULL || dst_bytes == 0) return 0;
    for (size_t i = 0; src[i] != 0; i++)
    {
        uint32_t c = src[i];
        if (c < 0x80)
        {
            if (out + 1 >= dst_bytes) break;
            dst[out++] = (char)c;
        }
        else if (c < 0x800)
        {
            if (out + 2 >= dst_bytes) break;
            dst[out++] = (char)(0xC0 | (c >> 6));
            dst[out++] = (char)(0x80 | (c & 0x3F));
        }
        else
        {
            if (out + 3 >= dst_bytes) break;
            dst[out++] = (char)(0xE0 | (c >> 12));
            dst[out++] = (char)(0x80 | ((c >> 6) & 0x3F));
            dst[out++] = (char)(0x80 | (c & 0x3F));
        }
    }
    dst[out] = '\0';
    return out;
}

/* Windows/yol cevirisi: "C:\GorkNet\a.dll" -> "/C/GorkNet/a.dll" */
char* w32_vfs_path(const char* input, char* out, size_t max)
{
    if (input == NULL || out == NULL || max == 0) return NULL;
    size_t o = 0;
    const char* p = input;

    if (p[0] && p[1] == ':' && ((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')))
    {
        out[o++] = '/';
        out[o++] = p[0];
        p += 2;
        if (*p == '\\' || *p == '/') p++;
    }
    else if (p[0] != '/' && p[0] != '\\')
    {
        const char* cwd = "/C/GorkNet";
        size_t clen = strlen(cwd);
        if (clen + 2 >= max) return NULL;
        memcpy(out, cwd, clen);
        o = clen;
        out[o++] = '/';
    }

    while (*p && o + 2 < max)
    {
        char c = (*p == '\\') ? '/' : *p;
        p++;
        if (c == '/')
        {
            if (o == 0 || out[o - 1] == '/') continue;
            out[o++] = '/';
            continue;
        }
        if (c == '.' && (out[o - 1] == '/' || o == 0))
        {
            if (p[0] == '.' && (p[1] == '/' || p[1] == '\\' || p[1] == '\0'))
            {
                p += (p[1] == '\0') ? 1 : 2;
                if (o > 1) { o--; while (o > 1 && out[o - 1] != '/') o--; }
                continue;
            }
            if (p[0] == '/' || p[0] == '\\' || p[0] == '\0')
            {
                p += (p[0] == '\0') ? 0 : 1;
                continue;
            }
        }
        out[o++] = c;
    }
    if (o > 1 && out[o - 1] == '/') o--;
    out[o] = '\0';
    return out;
}

int w32_path_is_dir(const char* vfs_path)
{
    vfs_node_t* node = vfs_lookup(vfs_path);
    return (node != NULL && node->type == VFS_TYPE_DIRECTORY);
}

uint64_t w32_ticks_ms(void)
{
    return scheduler_get_ticks();
}

static uint8_t w32_cmos_read(uint8_t reg)
{
    outb(0x70, (uint8_t)(0x80 | reg));
    return inb(0x71);
}

static uint8_t w32_bcd(uint8_t v)
{
    return (uint8_t)((v / 10) * 16 + (v % 10));
}

void w32_date_time(uint16_t* year, uint16_t* month, uint16_t* day,
                   uint16_t* hour, uint16_t* minute, uint16_t* second)
{
    uint8_t s = w32_cmos_read(0x00);
    uint8_t m = w32_cmos_read(0x02);
    uint8_t h = w32_cmos_read(0x04);
    uint8_t d = w32_cmos_read(0x07);
    uint8_t mo = w32_cmos_read(0x08);
    uint8_t y = w32_cmos_read(0x09);
    uint8_t status_b = w32_cmos_read(0x0B);
    if (!(status_b & 0x04))
    {
        s = w32_bcd(s); m = w32_bcd(m); h = w32_bcd(h);
        d = w32_bcd(d); mo = w32_bcd(mo); y = w32_bcd(y);
    }
    *second = (uint16_t)(s & 0x7F);
    *minute = m & 0x3F;
    *hour   = h & 0x3F;
    *day    = d & 0x3F;
    *month  = mo & 0x1F;
    *year   = (uint16_t)(2000 + (y & 0xFF));
}

/* ==================== Export cozumu ==================== */

int win32_is_builtin_dll(const char* req)
{
    static const char* const names[] = {
        "kernel32.dll", "kernel32", "kernelbase.dll", "kernelbase",
        "user32.dll", "user32", "gdi32.dll", "gdi32",
        "msvcrt.dll", "msvcrt", "ucrtbase.dll", "ucrtbase",
        "ole32.dll", "ole32", "advapi32.dll", "advapi32",
        "shell32.dll", "shell32", "comctl32.dll", "comctl32",
        "ntdll.dll", "ntdll", "shlwapi.dll", "shlwapi",
        "version.dll", "version", "ws2_32.dll", "ws2_32",
        "comdlg32.dll", "comdlg32", "winmm.dll", "winmm",
        "webview2loader.dll", "webview2loader",
        "api-ms-win-crt-convert-l1-1-0.dll",
        "api-ms-win-crt-environment-l1-1-0.dll",
        "api-ms-win-crt-filesystem-l1-1-0.dll",
        "api-ms-win-crt-heap-l1-1-0.dll",
        "api-ms-win-crt-locale-l1-1-0.dll",
        "api-ms-win-crt-math-l1-1-0.dll",
        "api-ms-win-crt-private-l1-1-0.dll",
        "api-ms-win-crt-runtime-l1-1-0.dll",
        "api-ms-win-crt-stdio-l1-1-0.dll",
        "api-ms-win-crt-string-l1-1-0.dll",
        "api-ms-win-crt-time-l1-1-0.dll",
        "api-ms-win-crt-utility-l1-1-0.dll",
        "api-ms-win-crt-conio-l1-1-0.dll",
        "api-ms-win-crt-process-l1-1-0.dll",
        "api-ms-win-core-*",
        NULL
    };
    if (req == NULL) return 0;
    for (int i = 0; names[i] != NULL; i++)
    {
        if (w32_wieq(req, names[i])) return 1;
        if (strncmp(names[i], "api-ms-win-core-", 16) == 0 &&
            strncmp(req, "api-ms-win-core-", 16) == 0) return 1;
    }
    return 0;
}

static uint64_t find_in_table(const win32_export_t* table, const char* func_name)
{
    if (table == NULL || func_name == NULL) return 0;
    for (int i = 0; table[i].name != NULL; i++)
    {
        if (strcmp(table[i].name, func_name) == 0)
            return table[i].addr;
    }
    return 0;
}

static const win32_export_t* builtin_table(const char* dll_name)
{
    if (dll_name == NULL) return NULL;
    if (w32_wieq(dll_name, "kernel32.dll") || w32_wieq(dll_name, "kernel32") ||
        w32_wieq(dll_name, "kernelbase.dll") || w32_wieq(dll_name, "kernelbase") ||
        strncmp(dll_name, "api-ms-win-core-", 16) == 0)
        return win32_kernel32_exports;
    if (w32_wieq(dll_name, "user32.dll") || w32_wieq(dll_name, "user32"))
        return win32_user32_exports;
    if (w32_wieq(dll_name, "gdi32.dll") || w32_wieq(dll_name, "gdi32"))
        return win32_gdi32_exports;
    if (strncmp(dll_name, "api-ms-win-crt-", 15) == 0 ||
        w32_wieq(dll_name, "msvcrt.dll") || w32_wieq(dll_name, "msvcrt") ||
        w32_wieq(dll_name, "ucrtbase.dll") || w32_wieq(dll_name, "ucrtbase"))
        return win32_crt_exports;
    if (w32_wieq(dll_name, "ole32.dll") || w32_wieq(dll_name, "ole32"))
        return win32_ole32_exports;
    if (w32_wieq(dll_name, "advapi32.dll") || w32_wieq(dll_name, "advapi32"))
        return win32_advapi32_exports;
    if (w32_wieq(dll_name, "shell32.dll") || w32_wieq(dll_name, "shell32") ||
        w32_wieq(dll_name, "comctl32.dll") || w32_wieq(dll_name, "comctl32") ||
        w32_wieq(dll_name, "shlwapi.dll") || w32_wieq(dll_name, "shlwapi") ||
        w32_wieq(dll_name, "version.dll") || w32_wieq(dll_name, "version") ||
        w32_wieq(dll_name, "ws2_32.dll") || w32_wieq(dll_name, "ws2_32") ||
        w32_wieq(dll_name, "comdlg32.dll") || w32_wieq(dll_name, "comdlg32") ||
        w32_wieq(dll_name, "winmm.dll") || w32_wieq(dll_name, "winmm") ||
        w32_wieq(dll_name, "ntdll.dll") || w32_wieq(dll_name, "ntdll"))
        return win32_shell32_exports;
    if (w32_wieq(dll_name, "webview2loader.dll") || w32_wieq(dll_name, "webview2loader"))
        return win32_webview2_exports;
    return NULL;
}

uint64_t win32_resolve_import(const char* dll_name, const char* func_name)
{
    const win32_export_t* table = builtin_table(dll_name);
    if (table != NULL)
    {
        uint64_t addr = find_in_table(table, func_name);
        if (addr != 0) return addr;

        /* API-set CRT runtime forwards several thread/process APIs to kernel32. */
        if (strncmp(dll_name, "api-ms-win-crt-", 15) == 0 ||
            w32_wieq(dll_name, "ucrtbase.dll") || w32_wieq(dll_name, "ucrtbase") ||
            w32_wieq(dll_name, "msvcrt.dll") || w32_wieq(dll_name, "msvcrt"))
        {
            addr = find_in_table(win32_kernel32_exports, func_name);
            if (addr != 0) return addr;
        }
        return 0;
    }
    return 0;
}
