#include <stdarg.h>
#include "kernel.h"
#include "win32.h"
#include "win32_internal.h"

static int crt_k32_write(HANDLE h, const void* buf, DWORD n)
{
    typedef int (MSABI *fn_t)(HANDLE, const void*, DWORD, DWORD*, void*);
    fn_t fn = (fn_t)win32_resolve_import("kernel32.dll", "WriteFile");
    DWORD written = 0;
    return (fn != NULL && fn(h, buf, n, &written, NULL)) ? (int)written : -1;
}
static int crt_k32_read(HANDLE h, void* buf, DWORD n)
{
    typedef int (MSABI *fn_t)(HANDLE, void*, DWORD, DWORD*, void*);
    fn_t fn = (fn_t)win32_resolve_import("kernel32.dll", "ReadFile");
    DWORD read = 0;
    return (fn != NULL && fn(h, buf, n, &read, NULL)) ? (int)read : -1;
}
static int crt_k32_close(HANDLE h)
{
    typedef int (MSABI *fn_t)(HANDLE);
    fn_t fn = (fn_t)win32_resolve_import("kernel32.dll", "CloseHandle");
    return (fn != NULL) ? fn(h) : 0;
}
static HANDLE crt_k32_create_file(const WCHAR* name, DWORD access, DWORD disp)
{
    typedef HANDLE (MSABI *fn_t)(PCWSTR, DWORD, DWORD, void*, DWORD, DWORD, HANDLE);
    fn_t fn = (fn_t)win32_resolve_import("kernel32.dll", "CreateFileW");
    return (fn != NULL) ? fn(name, access, FILE_SHARE_READ, NULL, disp, 0, NULL) : INVALID_HANDLE_VALUE;
}
static BOOL crt_k32_create_dir(const WCHAR* path)
{
    typedef BOOL (MSABI *fn_t)(PCWSTR, void*);
    fn_t fn = (fn_t)win32_resolve_import("kernel32.dll", "CreateDirectoryW");
    return (fn != NULL) ? fn(path, NULL) : FALSE;
}
static DWORD crt_k32_get_full_path(const WCHAR* rel, DWORD n, PWSTR out)
{
    typedef DWORD (MSABI *fn_t)(PCWSTR, DWORD, PWSTR, PWSTR*);
    fn_t fn = (fn_t)win32_resolve_import("kernel32.dll", "GetFullPathNameW");
    return (fn != NULL) ? fn(rel, n, out, NULL) : 0;
}

/* GOROS 2.4 - UCRT / MSVCRT / OLE32 / Advapi32 / Shell32 Uyumluluk Katmani
 * GorkemNET.exe (MSYS2 UCRT64) ve libstdc++ / libgcc / WebView2Loader bagimliliklari.
 */

typedef void (MSABI *crt_init_fn_t)(void);

static int   crt_argc = 1;
static char  crt_cmdline_a_copy[512];
static WCHAR crt_cmdline_w_copy[512];
static PSTR  crt_argv_a[16];
static PSTR* crt_aargv_ptr = crt_argv_a;
static PSTR  crt_acmdln_ptr = w32_cmdline_a;
static PWSTR crt_argv[16];
static PWSTR* crt_wargv_ptr = crt_argv;
static char  crt_env_a_store[4][128] = {
    "LOCALAPPDATA=C:\\Users\\GOROS\\AppData\\Local",
    "TEMP=C:\\Users\\GOROS\\AppData\\Local\\Temp",
    "USERPROFILE=C:\\Users\\GOROS",
    ""
};
static PSTR  crt_env_a[8] = {
    crt_env_a_store[0], crt_env_a_store[1], crt_env_a_store[2], NULL
};
static PSTR* crt_aenv_ptr = crt_env_a;
static WCHAR crt_wenv_store[4][128] = {
    u"LOCALAPPDATA=C:\\Users\\GOROS\\AppData\\Local",
    u"TEMP=C:\\Users\\GOROS\\AppData\\Local\\Temp",
    u"USERPROFILE=C:\\Users\\GOROS",
    u""
};
static PWSTR crt_wenv[8] = {
    crt_wenv_store[0], crt_wenv_store[1], crt_wenv_store[2], NULL
};
static PWSTR* crt_wenv_ptr = crt_wenv;
static PWSTR crt_wcmdln_ptr = w32_cmdline_w;
static int   crt_commode = 0;
static int   crt_fmode = 0;
static int   crt_errno = 0;
static int   crt_new_mode = 0;
static int   crt_app_type = 2; /* _CUI_APP */
static int   crt_thread_locale = 0;
static void* crt_invalid_param_handler = NULL;
static void* crt_matherr = NULL;

/* UCRT FILE (48 bayt) */
typedef struct
{
    char*  _ptr;
    int    _cnt;
    char*  _base;
    int    _flag;
    int    _file;
    char   _charbuf;
    int    _bufsiz;
    char*  _tmpfname;
} crt_file_t;

static crt_file_t crt_iob[16] = {
    [0] = { ._file = 0 },
    [1] = { ._file = 1 },
    [2] = { ._file = 2 },
    [3 ... 15] = { ._file = -1 }
};

static crt_file_t* MSABI crt___acrt_iob_func(unsigned fd)
{
    if (fd >= 16) return NULL;
    return &crt_iob[fd];
}

static void crt_parse_cmdline(void)
{
    strncpy(crt_cmdline_a_copy, w32_cmdline_a, sizeof(crt_cmdline_a_copy) - 1);
    crt_cmdline_a_copy[sizeof(crt_cmdline_a_copy) - 1] = '\0';
    w32_wcsncpy(crt_cmdline_w_copy, w32_cmdline_w, 512);

    crt_argv_a[0] = crt_cmdline_a_copy;
    crt_argv[0] = crt_cmdline_w_copy;
    crt_argc = 0;

    for (int i = 0; crt_argc < 15 && crt_cmdline_a_copy[i] != '\0';)
    {
        while (crt_cmdline_a_copy[i] == ' ' || crt_cmdline_a_copy[i] == '\t') i++;
        if (crt_cmdline_a_copy[i] == '\0') break;
        if (crt_cmdline_a_copy[i] == '"')
        {
            i++;
            crt_argv_a[crt_argc++] = &crt_cmdline_a_copy[i];
            while (crt_cmdline_a_copy[i] != '\0' && crt_cmdline_a_copy[i] != '"') i++;
            if (crt_cmdline_a_copy[i] != '\0') crt_cmdline_a_copy[i++] = '\0';
        }
        else
        {
            crt_argv_a[crt_argc++] = &crt_cmdline_a_copy[i];
            while (crt_cmdline_a_copy[i] != '\0' && crt_cmdline_a_copy[i] != ' ' && crt_cmdline_a_copy[i] != '\t') i++;
            if (crt_cmdline_a_copy[i] != '\0') crt_cmdline_a_copy[i++] = '\0';
        }
    }
    if (crt_argc == 0)
    {
        crt_argv_a[0] = crt_cmdline_a_copy;
        crt_argc = 1;
    }
    crt_argv_a[crt_argc] = NULL;

    int wargc = 0;
    for (int i = 0; wargc < 15 && crt_cmdline_w_copy[i] != 0;)
    {
        while (crt_cmdline_w_copy[i] == L' ' || crt_cmdline_w_copy[i] == L'\t') i++;
        if (crt_cmdline_w_copy[i] == 0) break;
        if (crt_cmdline_w_copy[i] == L'"')
        {
            i++;
            crt_argv[wargc++] = &crt_cmdline_w_copy[i];
            while (crt_cmdline_w_copy[i] != 0 && crt_cmdline_w_copy[i] != L'"') i++;
            if (crt_cmdline_w_copy[i] != 0) crt_cmdline_w_copy[i++] = 0;
        }
        else
        {
            crt_argv[wargc++] = &crt_cmdline_w_copy[i];
            while (crt_cmdline_w_copy[i] != 0 && crt_cmdline_w_copy[i] != L' ' && crt_cmdline_w_copy[i] != L'\t') i++;
            if (crt_cmdline_w_copy[i] != 0) crt_cmdline_w_copy[i++] = 0;
        }
    }
    if (wargc == 0)
    {
        crt_argv[0] = crt_cmdline_w_copy;
        wargc = 1;
    }
    crt_argv[wargc] = NULL;

    crt_aargv_ptr = crt_argv_a;
    crt_wargv_ptr = crt_argv;
    crt_acmdln_ptr = w32_cmdline_a;
    crt_wcmdln_ptr = w32_cmdline_w;

    crt_env_a[0] = crt_env_a_store[0];
    crt_env_a[1] = crt_env_a_store[1];
    crt_env_a[2] = crt_env_a_store[2];
    crt_env_a[3] = NULL;
    crt_aenv_ptr = crt_env_a;

    crt_wenv[0] = crt_wenv_store[0];
    crt_wenv[1] = crt_wenv_store[1];
    crt_wenv[2] = crt_wenv_store[2];
    crt_wenv[3] = NULL;
    crt_wenv_ptr = crt_wenv;
}

/* Windows CRT __p_* functions return pointers TO the global variables:
 *   __p___argc()     -> int*
 *   __p___argv()     -> char***
 *   __p___wargv()    -> wchar_t***
 *   __p__acmdln()    -> char**
 *   __p__wcmdln()    -> wchar_t**
 *   __p__environ()   -> char***
 *   __p__wenviron()  -> wchar_t***
 */
static int*    MSABI crt_p_argc(void)     { crt_parse_cmdline(); return &crt_argc; }
static PSTR**  MSABI crt_p_argv(void)     { crt_parse_cmdline(); return &crt_aargv_ptr; }
static PWSTR** MSABI crt_p_wargv(void)    { crt_parse_cmdline(); return &crt_wargv_ptr; }
static PSTR*   MSABI crt_p_acmdln(void)   { crt_acmdln_ptr = w32_cmdline_a; return &crt_acmdln_ptr; }
static PWSTR*  MSABI crt_p_wcmdln(void)   { crt_wcmdln_ptr = w32_cmdline_w; return &crt_wcmdln_ptr; }
static PSTR**  MSABI crt_p_environ(void)  { crt_aenv_ptr = crt_env_a; return &crt_aenv_ptr; }
static PWSTR** MSABI crt_p_wenviron(void) { crt_wenv_ptr = crt_wenv; return &crt_wenv_ptr; }
static int*    MSABI crt_p_commode(void)  { return &crt_commode; }
static int*    MSABI crt_p_fmode(void)    { return &crt_fmode; }
static int*    MSABI crt_errno_ptr(void)  { return &crt_errno; }
static int*    MSABI crt_mb_cur_max(void) { static int v = 1; return &v; }

static int MSABI crt__get_errno(void) { return crt_errno; }
static void MSABI crt__set_errno(int e) { crt_errno = e; }

/* ==================== Bellek / C++ ==================== */

static void* MSABI crt_malloc(size_t n) { return win32_heap_alloc(n ? n : 1, 0); }
static void  MSABI crt_free(void* p) { win32_heap_free(p); }
static void* MSABI crt_calloc(size_t n, size_t sz)
{
    if (n != 0 && sz > ((size_t)-1) / n) return NULL;
    return win32_heap_alloc(n * sz, 1);
}
static void* MSABI crt_realloc(void* p, size_t n) { return win32_heap_realloc(p, n); }
static void* MSABI crt__aligned_malloc(size_t n, size_t align)
{
    if (align < 16) align = 16;
    void* p = win32_heap_alloc(n + align + sizeof(void*), 0);
    if (p == NULL) return NULL;
    uintptr_t aligned = ((uintptr_t)p + align + sizeof(void*)) & ~(uintptr_t)(align - 1);
    ((void**)(aligned - sizeof(void*)))[0] = p;
    return (void*)aligned;
}
static void  MSABI crt__aligned_free(void* p)
{
    if (p == NULL) return;
    void* orig = ((void**)p)[-1];
    win32_heap_free(orig);
}
static char* MSABI crt__strdup(const char* s)
{
    if (s == NULL) return NULL;
    size_t n = strlen(s) + 1;
    char* d = (char*)crt_malloc(n);
    if (d != NULL) memcpy(d, s, n);
    return d;
}
static void* MSABI crt_Znwy(size_t n) { return crt_malloc(n); }
static void  MSABI crt_ZdlPvy(void* p, size_t n) { GOROS_UNUSED(n); crt_free(p); }
static void* MSABI crt_Znwm(size_t n) { return crt_malloc(n); }
static void  MSABI crt_ZdlPvm(void* p, size_t n) { GOROS_UNUSED(n); crt_free(p); }

static int MSABI crt__set_new_mode(int mode)
{ int old = crt_new_mode; crt_new_mode = mode; return old; }
static void MSABI crt__set_invalid_parameter_handler(void* handler)
{ crt_invalid_param_handler = handler; }
static void MSABI crt__setusermatherr(void* handler) { crt_matherr = handler; }
static int MSABI crt__configthreadlocale(int mode)
{ int old = crt_thread_locale; crt_thread_locale = mode; return old; }
static void MSABI crt__set_app_type(int type) { crt_app_type = type; }
static void MSABI crt__configure_wide_argv(int mode) { GOROS_UNUSED(mode); crt_parse_cmdline(); }
static void MSABI crt__initialize_wide_environment(void) { crt_wenv[0] = crt_wenv_store[0]; }
static int MSABI crt__configure_narrow_argv(int mode)
{
    GOROS_UNUSED(mode);
    crt_parse_cmdline();
    return 0;
}
static int MSABI crt__initialize_narrow_environment(void)
{
    crt_env_a[0] = crt_env_a_store[0];
    crt_env_a[1] = crt_env_a_store[1];
    crt_env_a[2] = crt_env_a_store[2];
    crt_env_a[3] = NULL;
    crt_aenv_ptr = crt_env_a;
    return 0;
}

static void MSABI crt__initterm(crt_init_fn_t* start, crt_init_fn_t* end)
{
    if (start == NULL || end == NULL) return;
    for (crt_init_fn_t* f = start; f < end; f++)
    {
        if (*f != NULL)
        {
            log_info("win32 crt: _initterm func=0x%llx", (unsigned long long)(uintptr_t)(*f));
            (*f)();
        }
    }
}

static int MSABI crt__initterm_e(crt_init_fn_t* start, crt_init_fn_t* end)
{
    crt__initterm(start, end);
    return 0;
}

#define CRT_ONEXIT_MAX 64
static void* crt_onexit[CRT_ONEXIT_MAX];
static int   crt_onexit_count = 0;

static int MSABI crt__crt_atexit(void* fn)
{
    if (crt_onexit_count >= CRT_ONEXIT_MAX) return -1;
    crt_onexit[crt_onexit_count++] = fn;
    return 0;
}
static int MSABI crt_atexit(void* fn) { return crt__crt_atexit(fn); }
static int MSABI crt__register_onexit_function(void* table, void* fn)
{ GOROS_UNUSED(table); return crt__crt_atexit(fn); }
static int MSABI crt__initialize_onexit_table(void* table)
{ GOROS_UNUSED(table); crt_onexit_count = 0; return 0; }
static int MSABI crt__execute_onexit_table(void* table)
{
    GOROS_UNUSED(table);
    for (int i = crt_onexit_count - 1; i >= 0; i--)
    {
        if (crt_onexit[i] != NULL)
            ((crt_init_fn_t)crt_onexit[i])();
    }
    crt_onexit_count = 0;
    return crt_errno;
}
static void MSABI crt__cexit(void) { crt__execute_onexit_table(NULL); }
static void MSABI crt_exit(int code)
{
    crt__cexit();
    win32_exit_process_notify(code);
}
static void MSABI crt__exit(int code) { win32_exit_process_notify(code); }
static void MSABI crt_abort(void) { win32_exit_process_notify(134); }
static int MSABI crt__seh_filter_exe(uint64_t exceptionNum, void* exceptionPointers)
{ GOROS_UNUSED(exceptionNum); GOROS_UNUSED(exceptionPointers); return 1; }
static char* MSABI crt_strerror(int err)
{
    static char buf[64];
    snprintf(buf, sizeof(buf), "CRT error %d", err);
    return buf;
}

/* ==================== Yazı / Dize ==================== */

static size_t MSABI crt_strlen(const char* s) { return (s != NULL) ? strlen(s) : 0; }
static size_t MSABI crt_strnlen(const char* s, size_t max)
{
    size_t n = 0;
    if (s == NULL) return 0;
    while (n < max && s[n] != 0) n++;
    return n;
}
static int MSABI crt_strcmp(const char* a, const char* b)
{ return (a != NULL && b != NULL) ? strcmp(a, b) : (a == b ? 0 : 1); }
static int MSABI crt_strncmp(const char* a, const char* b, size_t n)
{ return (a != NULL && b != NULL) ? strncmp(a, b, n) : (a == b ? 0 : 1); }
static void* MSABI crt_memcpy(void* d, const void* s, size_t n) { return memcpy(d, s, n); }
static void* MSABI crt_memmove(void* d, const void* s, size_t n) { return memmove(d, s, n); }
static void* MSABI crt_memset(void* d, int v, size_t n) { return memset(d, v, n); }
static int MSABI crt_memcmp(const void* a, const void* b, size_t n) { return memcmp(a, b, n); }
static void* MSABI crt_memchr(const void* s, int c, size_t n) { return memchr(s, c, n); }
static char* MSABI crt_strchr(const char* s, int c)
{
    if (s == NULL) return NULL;
    while (*s) { if (*s == (char)c) return (char*)s; s++; }
    return (c == 0) ? (char*)s : NULL;
}
static char* MSABI crt_strstr(const char* h, const char* n) { return (h && n) ? strstr(h, n) : NULL; }
static int MSABI crt_isspace(int c) { return (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f'); }
static int MSABI crt_toupper(int c) { return (c >= 'a' && c <= 'z') ? c - 'a' + 'A' : c; }
static int MSABI crt_strcoll(const char* a, const char* b) { return crt_strcmp(a, b); }
static int MSABI crt_strxfrm(char* d, const char* s, size_t n) { if (n > 0) strncpy(d, s, n - 1); return (int)strlen(s); }

static size_t MSABI crt_wcslen(const WCHAR* s) { return w32_wide_len(s); }
static size_t MSABI crt_wcsnlen(const WCHAR* s, size_t max)
{
    size_t n = 0;
    if (s == NULL) return 0;
    while (n < max && s[n] != 0) n++;
    return n;
}
static int MSABI crt_wcscmp(const WCHAR* a, const WCHAR* b)
{
    if (a == NULL || b == NULL) return a == b ? 0 : 1;
    while (*a && *a == *b) { a++; b++; }
    return (int)*a - (int)*b;
}
static WCHAR* MSABI crt_wcscpy(WCHAR* d, const WCHAR* s) { w32_wcsncpy(d, s, 65536); return d; }
static WCHAR* MSABI crt_wcscat(WCHAR* d, const WCHAR* s)
{ w32_wcsncpy(d + w32_wide_len(d), s, 65536); return d; }
static int MSABI crt_wcscoll(const WCHAR* a, const WCHAR* b) { return crt_wcscmp(a, b); }
static int MSABI crt_wcsxfrm(WCHAR* d, const WCHAR* s, size_t n)
{ w32_wcsncpy(d, s, n); return (int)w32_wide_len(s); }
static WCHAR MSABI crt_towlower(WCHAR c) { return (c >= L'A' && c <= L'Z') ? (WCHAR)(c - L'A' + L'a') : c; }
static WCHAR MSABI crt_towupper(WCHAR c) { return (c >= L'a' && c <= L'z') ? (WCHAR)(c - L'a' + L'A') : c; }
static int MSABI crt_iswctype(WCHAR c, void* cat)
{ GOROS_UNUSED(cat); return (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z'); }
static void* MSABI crt_wctype(const char* name) { return (void*)name; }

static size_t MSABI crt_mbrtowc(WCHAR* pwc, const char* s, size_t n, void* state)
{
    GOROS_UNUSED(state);
    if (s == NULL || n == 0) return (size_t)-2;
    if (pwc != NULL) *pwc = (WCHAR)(uint8_t)*s;
    return 1;
}
static size_t MSABI crt_wcrtomb(char* s, WCHAR wc, void* state)
{
    GOROS_UNUSED(state);
    if (s == NULL) return 0;
    if (wc < 0x80) { *s = (char)wc; return 1; }
    *s = '?'; return 1;
}
static size_t MSABI crt_mbsrtowcs(WCHAR* dst, const char** src, size_t len, void* state)
{
    GOROS_UNUSED(state);
    if (src == NULL || *src == NULL) return 0;
    size_t n = 0;
    while (n < len && (*src)[n] != 0)
    {
        if (dst != NULL) dst[n] = (WCHAR)(uint8_t)(*src)[n];
        n++;
    }
    if (dst != NULL && n < len) dst[n] = 0;
    if (dst != NULL) *src = NULL;
    return n;
}
static unsigned long MSABI crt_strtoul(const char* s, char** end, int base)
{
    if (s == NULL) return 0;
    return strtoul(s, end, base);
}
static long MSABI crt_strtol(const char* s, char** end, int base)
{
    if (s == NULL) return 0;
    while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
    int neg = 0;
    if (*s == '-') { neg = 1; s++; }
    else if (*s == '+') s++;
    unsigned long v = strtoul(s, end, base);
    return neg ? -(long)v : (long)v;
}
static long long MSABI crt_strtoll(const char* s, char** end, int base)
{
    if (s == NULL) return 0;
    while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
    int neg = 0;
    if (*s == '-') { neg = 1; s++; }
    else if (*s == '+') s++;
    unsigned long v = strtoul(s, end, base);
    return neg ? -(long long)v : (long long)v;
}
static int MSABI crt_atoi(const char* s)
{
    return (int)crt_strtol(s, NULL, 10);
}
static int MSABI crt_isalpha(int c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}
static int MSABI crt_isalnum(int c)
{
    return crt_isalpha(c) || (c >= '0' && c <= '9');
}
static int MSABI crt_isxdigit(int c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}
static int MSABI crt_tolower(int c)
{
    return (c >= 'A' && c <= 'Z') ? (c - 'A' + 'a') : c;
}
static int MSABI crt__isatty(int fd)
{
    return (fd >= 0 && fd <= 2) ? 1 : 0;
}
static double MSABI crt_frexp(double x, int* exp) { if (exp) *exp = 0; return x; }

/* ==================== Console / Formatlama ==================== */

static void crt_console_write(const char* s, size_t len)
{
    for (size_t i = 0; i < len; i++) win32_stdout_emit_char(s[i]);
}

typedef struct
{
    char*  buf;
    size_t pos;
    size_t max;
    int    to_console;
} crt_fmt_t;

static void crt_fmt_put(crt_fmt_t* f, char c)
{
    if (f->to_console) win32_stdout_emit_char(c);
    else if (f->buf != NULL && f->pos + 1 < f->max) f->buf[f->pos++] = c;
}

static void crt_fmt_str(crt_fmt_t* f, const char* s)
{
    if (s == NULL) s = "(null)";
    while (*s) crt_fmt_put(f, *s++);
}

static void crt_fmt_u64(crt_fmt_t* f, uint64_t v, int base, int upper)
{
    char tmp[24];
    int n = 0;
    const char* digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    if (v == 0) { crt_fmt_put(f, '0'); return; }
    while (v > 0) { tmp[n++] = digits[v % base]; v /= base; }
    while (n > 0) crt_fmt_put(f, tmp[--n]);
}

typedef __builtin_ms_va_list crt_va_list;

static int crt_format(crt_fmt_t* f, const char* fmt, crt_va_list ap)
{
    if (fmt == NULL) return 0;
    size_t start = f->pos;
    for (const char* p = fmt; *p; p++)
    {
        if (*p != '%') { crt_fmt_put(f, *p); continue; }
        p++;
        if (*p == '%') { crt_fmt_put(f, '%'); continue; }
        int upper = 0, width = 0, zero = 0;
        long long_flag = 0, precision = 0;
        if (*p == '0') { zero = 1; p++; }
        while (*p >= '0' && *p <= '9') { width = width * 10 + (*p - '0'); p++; }
        if (*p == '.')
        {
            p++;
            while (*p >= '0' && *p <= '9') { precision = precision * 10 + (*p - '0'); p++; }
        }
        while (*p == 'l' || *p == 'h' || *p == 'z' || *p == 'w') { long_flag++; p++; }
        char spec = *p;
        if (spec == 0) break;
        switch (spec)
        {
        case 'd': case 'i':
        {
            int64_t v = long_flag ? __builtin_va_arg(ap, int64_t) : (int64_t)__builtin_va_arg(ap, int);
            if (v < 0) { crt_fmt_put(f, '-'); crt_fmt_u64(f, (uint64_t)(-v), 10, 0); }
            else crt_fmt_u64(f, (uint64_t)v, 10, 0);
            break;
        }
        case 'u':
            crt_fmt_u64(f, long_flag ? (uint64_t)__builtin_va_arg(ap, unsigned long long)
                                     : (uint64_t)__builtin_va_arg(ap, unsigned int), 10, 0);
            break;
        case 'x': case 'X':
            upper = (spec == 'X');
            crt_fmt_u64(f, long_flag ? (uint64_t)__builtin_va_arg(ap, unsigned long long)
                                     : (uint64_t)__builtin_va_arg(ap, unsigned int), 16, upper);
            break;
        case 'p':
            crt_fmt_str(f, "0x");
            crt_fmt_u64(f, (uint64_t)(uintptr_t)__builtin_va_arg(ap, void*), 16, 0);
            break;
        case 'c': crt_fmt_put(f, (char)__builtin_va_arg(ap, int)); break;
        case 's':
        {
            const char* s = __builtin_va_arg(ap, const char*);
            if (s != NULL)
                for (int i = 0; s[i] && (precision == 0 || i < precision); i++)
                    crt_fmt_put(f, s[i]);
            else crt_fmt_str(f, "(null)");
            break;
        }
        case 'f': case 'g': case 'e':
        {
            double d = __builtin_va_arg(ap, double);
            int64_t iv = (int64_t)d;
            crt_fmt_u64(f, (uint64_t)(iv < 0 ? -iv : iv), 10, 0);
            if (spec == 'f') crt_fmt_str(f, ".0");
            break;
        }
        default: crt_fmt_put(f, spec); break;
        }
        (void)width; (void)zero;
    }
    if (f->buf != NULL && !f->to_console && f->max > 0) f->buf[f->pos] = '\0';
    return (int)(f->pos - start);
}

static int MSABI crt___stdio_common_vfprintf(uint64_t options, crt_file_t* stream,
                                             const char* format, void* locale,
                                             crt_va_list arglist)
{
    GOROS_UNUSED(locale);
    crt_fmt_t f;
    memset(&f, 0, sizeof(f));
    if (stream == NULL || (options & 0x00000002ULL))
    {
        f.to_console = 1;
        return crt_format(&f, format, arglist);
    }
    int fd = stream->_file;
    if (fd == 1 || fd == 2 || fd == -1)
    {
        f.to_console = 1;
        return crt_format(&f, format, arglist);
    }
    char tmp[4096];
    f.buf = tmp; f.max = sizeof(tmp);
    int n = crt_format(&f, format, arglist);
    HANDLE h = (HANDLE)(uintptr_t)(4 + fd);
    return crt_k32_write(h, tmp, (DWORD)n);
}

static int MSABI crt___stdio_common_vfwprintf(uint64_t options, crt_file_t* stream,
                                              const WCHAR* format, void* locale,
                                              crt_va_list arglist)
{
    if (format == NULL) return 0;
    char ascii[1024];
    w32_wide_to_utf8(format, ascii, sizeof(ascii));
    return crt___stdio_common_vfprintf(options, stream, ascii, locale, arglist);
}

static int MSABI crt___stdio_common_vsprintf(uint64_t options, char* buffer, size_t size,
                                             const char* format, void* locale, crt_va_list arglist)
{
    GOROS_UNUSED(options); GOROS_UNUSED(locale);
    crt_fmt_t f;
    memset(&f, 0, sizeof(f));
    f.buf = buffer;
    f.max = (size > 0) ? size : 65536;
    return crt_format(&f, format, arglist);
}

static int MSABI crt_vfprintf(crt_file_t* stream, const char* fmt, crt_va_list ap)
{ return crt___stdio_common_vfprintf(0, stream, fmt, NULL, ap); }
static int MSABI crt_vprintf(const char* fmt, crt_va_list ap)
{ return crt___stdio_common_vfprintf(0, &crt_iob[1], fmt, NULL, ap); }
static int MSABI crt_fprintf(crt_file_t* stream, const char* fmt, ...)
{
    crt_va_list ap; __builtin_ms_va_start(ap, fmt);
    int r = crt_vfprintf(stream, fmt, ap);
    __builtin_ms_va_end(ap); return r;
}
static int MSABI crt_printf(const char* fmt, ...)
{
    crt_va_list ap; __builtin_ms_va_start(ap, fmt);
    int r = crt___stdio_common_vfprintf(0, &crt_iob[1], fmt, NULL, ap);
    __builtin_ms_va_end(ap); return r;
}
static int MSABI crt_puts(const char* s)
{
    if (s == NULL) return -1;
    crt_console_write(s, strlen(s));
    crt_console_write("\n", 1);
    return 0;
}
static int MSABI crt_fputc(int c, crt_file_t* stream)
{
    char ch = (char)c;
    crt_console_write(&ch, 1);
    return c;
}
static int MSABI crt_putc(int c, crt_file_t* stream) { return crt_fputc(c, stream); }
static int MSABI crt_putchar(int c) { return crt_fputc(c, &crt_iob[1]); }
static int MSABI crt_fputs(const char* s, crt_file_t* stream)
{
    if (s == NULL) return -1;
    crt_console_write(s, strlen(s));
    return 0;
}
static WCHAR MSABI crt_fputwc(WCHAR c, crt_file_t* stream)
{ GOROS_UNUSED(stream); char ch = (c < 128) ? (char)c : '?'; crt_console_write(&ch, 1); return c; }
static WCHAR MSABI crt_putwc(WCHAR c, crt_file_t* stream) { return crt_fputwc(c, stream); }
static int MSABI crt_fflush(crt_file_t* stream) { GOROS_UNUSED(stream); return 0; }
static int MSABI crt_setvbuf(crt_file_t* stream, char* buf, int mode, size_t size)
{ GOROS_UNUSED(stream); GOROS_UNUSED(buf); GOROS_UNUSED(mode); GOROS_UNUSED(size); return 0; }
static int MSABI crt_getc(crt_file_t* stream)
{
    GOROS_UNUSED(stream);
    char c = keyboard_getchar();
    return c ? (int)(uint8_t)c : -1;
}
static WCHAR MSABI crt_getwc(crt_file_t* stream) { return (WCHAR)crt_getc(stream); }
static int MSABI crt_ungetc(int c, crt_file_t* stream) { GOROS_UNUSED(c); GOROS_UNUSED(stream); return 0; }
static WCHAR MSABI crt_ungetwc(WCHAR c, crt_file_t* stream) { GOROS_UNUSED(c); GOROS_UNUSED(stream); return 0; }
static int MSABI crt__fileno(crt_file_t* stream) { return (stream != NULL) ? stream->_file : -1; }

static intptr_t MSABI crt__get_osfhandle(int fd)
{
    if (fd >= 0 && fd <= 2) return (intptr_t)(fd + 1);
    return (intptr_t)(4 + fd);
}

static int MSABI crt__read(int fd, void* buf, unsigned count)
{
    return crt_k32_read((HANDLE)(uintptr_t)(fd <= 2 ? fd + 1 : 4 + fd), buf, count);
}
static int MSABI crt__write(int fd, const void* buf, unsigned count)
{
    return crt_k32_write((HANDLE)(uintptr_t)(fd <= 2 ? fd + 1 : 4 + fd), buf, count);
}
static int MSABI crt__close(int fd)
{
    if (fd < 0 || fd > 2)
        return crt_k32_close((HANDLE)(uintptr_t)(4 + fd)) ? 0 : -1;
    return 0;
}
static int64_t MSABI crt__lseeki64(int fd, int64_t offset, int origin)
{
    HANDLE h = (HANDLE)(uintptr_t)(4 + fd);
    typedef BOOL (MSABI *fn_t)(HANDLE, int64_t, int64_t*, DWORD);
    fn_t fn = (fn_t)win32_resolve_import("kernel32.dll", "SetFilePointerEx");
    if (fn == NULL || !fn(h, offset, &offset, (DWORD)origin)) return -1;
    return offset;
}
static int MSABI crt__fseeki64(crt_file_t* stream, int64_t offset, int origin)
{ return crt__lseeki64(stream->_file, offset, origin) < 0 ? -1 : 0; }
static int64_t MSABI crt__ftelli64(crt_file_t* stream)
{ return crt__lseeki64(stream->_file, 0, FILE_CURRENT); }
static int MSABI crt__chsize_s(int fd, uint64_t size) { GOROS_UNUSED(fd); GOROS_UNUSED(size); return 0; }

static crt_file_t* MSABI crt__wfopen(const WCHAR* filename, const WCHAR* mode)
{
    if (filename == NULL) return NULL;
    static const WCHAR read_mode[] = u"r";
    DWORD access = (mode != NULL && !w32_wide_eq(mode, read_mode)) ? GENERIC_WRITE : GENERIC_READ;
    DWORD disp = (mode != NULL && (mode[0] == L'w' || mode[0] == L'a')) ? CREATE_ALWAYS : OPEN_EXISTING;
    HANDLE h = crt_k32_create_file(filename, access, disp);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    int handle_num = (int)(uintptr_t)h - 4;
    if (handle_num < 0 || handle_num >= 16) return NULL;
    crt_iob[handle_num]._file = handle_num;
    return &crt_iob[handle_num];
}
static crt_file_t* MSABI crt_fopen(const char* filename, const char* mode)
{
    WCHAR wf[320], wm[16];
    if (filename == NULL) return NULL;
    w32_utf8_to_wide(filename, wf, 320);
    if (mode != NULL) w32_utf8_to_wide(mode, wm, 16);
    return crt__wfopen(wf, (mode != NULL) ? wm : NULL);
}
static int MSABI crt__wopen(const WCHAR* filename, int oflag, int pmode)
{
    HANDLE h = crt_k32_create_file(filename, (oflag & 1) ? (GENERIC_READ | GENERIC_WRITE) : GENERIC_READ,
                                   (oflag & 0x40) ? CREATE_ALWAYS : OPEN_EXISTING);
    if (h == INVALID_HANDLE_VALUE) return -1;
    return (int)(uintptr_t)h - 4;
}
static size_t MSABI crt_fread(void* ptr, size_t size, size_t count, crt_file_t* stream)
{
    if (stream == NULL) return 0;
    int n = crt_k32_read((HANDLE)(uintptr_t)(4 + stream->_file), ptr, (DWORD)(size * count));
    return (size > 0 && n > 0) ? ((size_t)n / size) : 0;
}
static size_t MSABI crt_fwrite(const void* ptr, size_t size, size_t count, crt_file_t* stream)
{
    if (stream == NULL || ptr == NULL) return 0;
    size_t total = size * count;
    if (total == 0) return 0;
    if (stream->_file == 1 || stream->_file == 2)
    {
        crt_console_write((const char*)ptr, total);
        return count;
    }
    int n = crt_k32_write((HANDLE)(uintptr_t)(4 + stream->_file), ptr, (DWORD)total);
    return (size > 0 && n > 0) ? ((size_t)n / size) : 0;
}
static int MSABI crt_fclose(crt_file_t* stream)
{
    if (stream == NULL) return -1;
    return crt__close(stream->_file);
}

/* ==================== CRT Dosya / Yol / Yerel ==================== */

static char* MSABI crt_getenv(const char* name)
{
    static char buf[256];
    WCHAR w[128];
    w32_utf8_to_wide(name, w, 128);
    typedef DWORD (MSABI *fn_t)(PCWSTR, PWSTR, DWORD);
    fn_t fn = (fn_t)win32_resolve_import("kernel32.dll", "GetEnvironmentVariableW");
    DWORD n = (fn != NULL) ? fn(w, (PWSTR)buf, 64) : 0;
    if (n == 0) return NULL;
    return buf;
}
static WCHAR* MSABI crt__wgetcwd(WCHAR* buf, DWORD size)
{
    return crt_k32_get_full_path(u"C:\\GorkNet", size, buf) ? buf : NULL;
}
static struct lconv { char* decimal_point; } crt_lconv = { "." };
static struct lconv* MSABI crt_localeconv(void) { return &crt_lconv; }
static char* MSABI crt_setlocale(int category, const char* locale)
{ GOROS_UNUSED(category); GOROS_UNUSED(locale); return "C"; }


static int  MSABI crt__wstat64(const WCHAR* path, void* buf)
{
    char utf8[320], vfs[300];
    if (path == NULL || buf == NULL) return -1;
    w32_wide_to_utf8(path, utf8, sizeof(utf8));
    if (w32_vfs_path(utf8, vfs, sizeof(vfs)) == NULL) return -1;
    vfs_node_t* n = vfs_lookup(vfs);
    if (n == NULL) return -1;
    memset(buf, 0, 144);
    uint32_t* p = (uint32_t*)buf;
    p[0] = (n->type == VFS_TYPE_DIRECTORY) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    uint64_t* sz = (uint64_t*)((uint8_t*)buf + 24);
    *sz = n->size;
    return 0;
}
static int MSABI crt__stat64(const char* path, void* buf)
{
    WCHAR w[320];
    w32_utf8_to_wide(path, w, 320);
    return crt__wstat64(w, buf);
}
static int MSABI crt__fstat64(int fd, void* buf)
{
    win32_handle_t* e = w32_get_handle((HANDLE)(uintptr_t)(4 + fd), W32_HANDLE_FILE);
    if (e == NULL || buf == NULL) return -1;
    memset(buf, 0, 144);
    uint64_t* sz = (uint64_t*)((uint8_t*)buf + 24);
    *sz = e->node->size;
    return 0;
}
static void MSABI crt__lock_file(crt_file_t* f) { GOROS_UNUSED(f); }
static void MSABI crt__unlock_file(crt_file_t* f) { GOROS_UNUSED(f); }
static int MSABI crt__wchmod(const WCHAR* path, int mode) { GOROS_UNUSED(path); GOROS_UNUSED(mode); return 0; }
static int MSABI crt__wchdir(const WCHAR* path) { GOROS_UNUSED(path); return 0; }
static int MSABI crt__wmkdir(const WCHAR* path) { return crt_k32_create_dir(path) ? 0 : -1; }
static WCHAR* MSABI crt__wfullpath(WCHAR* abs, const WCHAR* rel, size_t max)
{
    return crt_k32_get_full_path(rel, (DWORD)max, abs) ? abs : NULL;
}
static int MSABI crt__wutime64(const WCHAR* path, const void* times) { GOROS_UNUSED(path); GOROS_UNUSED(times); return 0; }

/* _findfirst64i32 / _findnext64i32 */
typedef struct
{
    intptr_t   handle;
    long       attrib;
    int64_t    size;
    char       name[260];
} crt_find_t;

static intptr_t MSABI crt__wfindfirst64i32(const WCHAR* filespec, crt_find_t* find)
{
    WIN32_FIND_DATAW data;
    typedef HANDLE (MSABI *fn_t)(PCWSTR, int, WIN32_FIND_DATAW*, int, void*, DWORD);
    fn_t fn = (fn_t)win32_resolve_import("kernel32.dll", "FindFirstFileExW");
    HANDLE h = (fn != NULL) ? fn(filespec, 0, &data, 0, NULL, 0) : INVALID_HANDLE_VALUE;
    if (h == INVALID_HANDLE_VALUE) return -1;
    memset(find, 0, sizeof(*find));
    find->handle = (intptr_t)h;
    find->attrib = (long)data.dwFileAttributes;
    find->size = ((int64_t)data.nFileSizeHigh << 32) | data.nFileSizeLow;
    w32_wide_to_utf8(data.cFileName, find->name, sizeof(find->name));
    return (intptr_t)find;
}
static int MSABI crt__wfindnext64i32(intptr_t handle, crt_find_t* find)
{
    WIN32_FIND_DATAW data;
    typedef BOOL (MSABI *fn_t)(HANDLE, WIN32_FIND_DATAW*);
    fn_t fn = (fn_t)win32_resolve_import("kernel32.dll", "FindNextFileW");
    if (fn == NULL || !fn((HANDLE)(uintptr_t)find->handle, &data)) return -1;
    find->attrib = (long)data.dwFileAttributes;
    find->size = ((int64_t)data.nFileSizeHigh << 32) | data.nFileSizeLow;
    w32_wide_to_utf8(data.cFileName, find->name, sizeof(find->name));
    return 0;
}
static int MSABI crt__findclose(intptr_t handle)
{
    crt_find_t* f = (crt_find_t*)handle;
    if (f == NULL) return -1;
    return crt_k32_close((HANDLE)(uintptr_t)f->handle) ? 0 : -1;
}

static size_t MSABI crt_strftime(char* buf, size_t max, const char* fmt, const void* tm)
{ GOROS_UNUSED(tm); if (buf != NULL && max > 0) strncpy(buf, fmt, max - 1); return (fmt ? strlen(fmt) : 0); }
static size_t MSABI crt_wcsftime(WCHAR* buf, size_t max, const WCHAR* fmt, const void* tm)
{ GOROS_UNUSED(tm); if (buf != NULL && fmt != NULL) w32_wcsncpy(buf, fmt, max); return w32_wide_len(fmt); }
static unsigned int MSABI crt_rand_s(unsigned int* val)
{
    if (val != NULL) *val = (unsigned int)(w32_ticks_ms() & 0x7FFFFFFF);
    return 0;
}
static void* MSABI crt___intrinsic_setjmp(void* buf) { return NULL; }
static void MSABI crt_longjmp(void* buf, int val) { GOROS_UNUSED(buf); win32_exit_process_notify(val); }

/* ==================== OLE32 ==================== */

static HRESULT MSABI ole_CoInitializeEx(void* pvReserved, DWORD dwCoInit)
{ GOROS_UNUSED(pvReserved); GOROS_UNUSED(dwCoInit); return S_OK; }
static void MSABI ole_CoUninitialize(void) {}
static LPVOID MSABI ole_CoTaskMemAlloc(size_t cb) { return win32_heap_alloc(cb, 1); }
static void MSABI ole_CoTaskMemFree(LPVOID pv) { win32_heap_free(pv); }
static LPVOID MSABI ole_CoTaskMemRealloc(LPVOID pv, size_t cb) { return win32_heap_realloc(pv, cb); }
static HRESULT MSABI ole_CoCreateInstance(const void* rclsid, void* pUnkOuter, DWORD dwClsContext,
                                          const void* riid, void** ppv)
{ GOROS_UNUSED(rclsid); GOROS_UNUSED(pUnkOuter); GOROS_UNUSED(dwClsContext); GOROS_UNUSED(riid);
  if (ppv != NULL) *ppv = NULL; return E_NOINTERFACE; }
static HRESULT MSABI ole_PropVariantClear(void* pvar) { GOROS_UNUSED(pvar); return S_OK; }

/* ==================== Advapi32 / Shell32 / extras ==================== */

static LONG MSABI adv_RegOpenKeyExW(HKEY hKey, PCWSTR lpSubKey, DWORD ulOptions,
                                    DWORD samDesired, HKEY* phkResult)
{ GOROS_UNUSED(hKey); GOROS_UNUSED(lpSubKey); GOROS_UNUSED(ulOptions); GOROS_UNUSED(samDesired);
  if (phkResult != NULL) *phkResult = NULL; return 2; /* ERROR_FILE_NOT_FOUND */ }
static LONG MSABI adv_RegQueryValueExW(HKEY hKey, PCWSTR lpValueName, LPDWORD lpReserved,
                                       LPDWORD lpType, BYTE* lpData, LPDWORD lpcbData)
{ GOROS_UNUSED(hKey); GOROS_UNUSED(lpValueName); GOROS_UNUSED(lpReserved); GOROS_UNUSED(lpType);
  if (lpcbData != NULL) *lpcbData = 0; return 2; }
static LONG MSABI adv_RegCloseKey(HKEY hKey) { GOROS_UNUSED(hKey); return 0; }
static BOOL MSABI adv_OpenProcessToken(HANDLE hProcess, DWORD desired, HANDLE* token)
{ GOROS_UNUSED(hProcess); GOROS_UNUSED(desired); if (token) *token = NULL; return FALSE; }
static BOOL MSABI adv_GetTokenInformation(HANDLE token, int infoClass, void* buf, DWORD size, DWORD* ret)
{ GOROS_UNUSED(token); GOROS_UNUSED(infoClass); GOROS_UNUSED(buf); GOROS_UNUSED(size); if (ret) *ret = 0; return FALSE; }
static LONG MSABI adv_RegGetValueW(HKEY hKey, PCWSTR lpSubKey, PCWSTR lpValue, DWORD dwFlags,
                                   LPDWORD pdwType, void* pvData, LPDWORD pcbData)
{
    GOROS_UNUSED(hKey); GOROS_UNUSED(lpSubKey); GOROS_UNUSED(lpValue);
    GOROS_UNUSED(dwFlags); GOROS_UNUSED(pdwType); GOROS_UNUSED(pvData);
    if (pcbData != NULL) *pcbData = 0;
    return 2; /* ERROR_FILE_NOT_FOUND */
}
static ULONG MSABI adv_EventRegister(const void* ProviderId, void* EnableCallback,
                                     void* CallbackContext, uint64_t* RegHandle)
{
    GOROS_UNUSED(ProviderId); GOROS_UNUSED(EnableCallback); GOROS_UNUSED(CallbackContext);
    if (RegHandle != NULL) *RegHandle = 1;
    return 0; /* ERROR_SUCCESS */
}
static ULONG MSABI adv_EventSetInformation(uint64_t RegHandle, int InformationClass,
                                           void* EventInformation, ULONG InformationLength)
{
    GOROS_UNUSED(RegHandle); GOROS_UNUSED(InformationClass);
    GOROS_UNUSED(EventInformation); GOROS_UNUSED(InformationLength);
    return 0; /* ERROR_SUCCESS */
}
static ULONG MSABI adv_EventUnregister(uint64_t RegHandle)
{
    GOROS_UNUSED(RegHandle);
    return 0; /* ERROR_SUCCESS */
}
static ULONG MSABI adv_EventWriteTransfer(uint64_t RegHandle, const void* EventDescriptor,
                                          const void* ActivityId, const void* RelatedActivityId,
                                          ULONG UserDataCount, void* UserData)
{
    GOROS_UNUSED(RegHandle); GOROS_UNUSED(EventDescriptor);
    GOROS_UNUSED(ActivityId); GOROS_UNUSED(RelatedActivityId);
    GOROS_UNUSED(UserDataCount); GOROS_UNUSED(UserData);
    return 0; /* ERROR_SUCCESS */
}
static DWORD* MSABI adv_GetSidSubAuthority(void* pSid, DWORD nSubAuthority)
{
    static DWORD sub_auth = 0;
    GOROS_UNUSED(pSid); GOROS_UNUSED(nSubAuthority);
    return &sub_auth;
}
static uint8_t* MSABI adv_GetSidSubAuthorityCount(void* pSid)
{
    static uint8_t count = 1;
    GOROS_UNUSED(pSid);
    return &count;
}

static intptr_t MSABI shl_ShellExecuteW(HWND hwnd, PCWSTR lpVerb, PCWSTR lpFile,
                                        PCWSTR lpParameters, PCWSTR lpDirectory, int nShowCmd)
{ GOROS_UNUSED(hwnd); GOROS_UNUSED(lpVerb); GOROS_UNUSED(lpFile);
  GOROS_UNUSED(lpParameters); GOROS_UNUSED(lpDirectory); GOROS_UNUSED(nShowCmd); return 0; }
static BOOL MSABI shl_SHGetFolderPathW(HWND hwnd, int csidl, HANDLE hToken,
                                       DWORD dwFlags, PWSTR pszPath)
{
    GOROS_UNUSED(hwnd); GOROS_UNUSED(csidl); GOROS_UNUSED(hToken); GOROS_UNUSED(dwFlags);
    if (pszPath == NULL) return FALSE;
    w32_utf8_to_wide("C:\\Users\\GOROS", pszPath, MAX_PATH);
    return TRUE;
}
static DWORD MSABI shl_GetVersion(void) { return 0x000A0000; } /* Windows 10 */

/* CRT imports used by MinGW/UCRT-linked applications. */
static void MSABI crt__assert(const char* expr, const char* file, unsigned line)
{
    log_error("Win32 CRT assertion: %s (%s:%u)", expr ? expr : "?", file ? file : "?", line);
    win32_set_last_error(ERROR_PROC_NOT_FOUND);
}
static crt_file_t* MSABI crt__fdopen(int fd, const char* mode)
{
    GOROS_UNUSED(mode);
    if (fd < 0 || fd >= 3) return NULL;
    return &crt_iob[fd];
}

const win32_export_t win32_crt_exports[] = {
    { "__acrt_iob_func",             (uint64_t)(uintptr_t)crt___acrt_iob_func },
    { "_assert",                     (uint64_t)(uintptr_t)crt__assert },
    { "_fdopen",                     (uint64_t)(uintptr_t)crt__fdopen },
    { "__p___argc",                  (uint64_t)(uintptr_t)crt_p_argc },
    { "__p___wargv",                 (uint64_t)(uintptr_t)crt_p_wargv },
    { "__p___argv",                  (uint64_t)(uintptr_t)crt_p_argv },
    { "__p__argv",                   (uint64_t)(uintptr_t)crt_p_argv },
    { "__p__wcmdln",                 (uint64_t)(uintptr_t)crt_p_wcmdln },
    { "__p__acmdln",                 (uint64_t)(uintptr_t)crt_p_acmdln },
    { "__p__wenviron",               (uint64_t)(uintptr_t)crt_p_wenviron },
    { "__p__environ",                (uint64_t)(uintptr_t)crt_p_environ },
    { "__p__commode",                (uint64_t)(uintptr_t)crt_p_commode },
    { "__p__fmode",                  (uint64_t)(uintptr_t)crt_p_fmode },
    { "_errno",                      (uint64_t)(uintptr_t)crt_errno_ptr },
    { "___mb_cur_max_func",          (uint64_t)(uintptr_t)crt_mb_cur_max },
    { "_get_errno",                  (uint64_t)(uintptr_t)crt__get_errno },
    { "_set_errno",                  (uint64_t)(uintptr_t)crt__set_errno },
    { "malloc",                      (uint64_t)(uintptr_t)crt_malloc },
    { "free",                        (uint64_t)(uintptr_t)crt_free },
    { "calloc",                      (uint64_t)(uintptr_t)crt_calloc },
    { "realloc",                     (uint64_t)(uintptr_t)crt_realloc },
    { "_aligned_malloc",             (uint64_t)(uintptr_t)crt__aligned_malloc },
    { "_aligned_free",               (uint64_t)(uintptr_t)crt__aligned_free },
    { "_strdup",                     (uint64_t)(uintptr_t)crt__strdup },
    { "_strdup_dbg",                 (uint64_t)(uintptr_t)crt__strdup },
    { "_Znwy",                       (uint64_t)(uintptr_t)crt_Znwy },
    { "_ZdlPvy",                     (uint64_t)(uintptr_t)crt_ZdlPvy },
    { "_Znwm",                       (uint64_t)(uintptr_t)crt_Znwm },
    { "_ZdlPvm",                     (uint64_t)(uintptr_t)crt_ZdlPvm },
    { "_set_new_mode",               (uint64_t)(uintptr_t)crt__set_new_mode },
    { "_set_invalid_parameter_handler", (uint64_t)(uintptr_t)crt__set_invalid_parameter_handler },
    { "__setusermatherr",            (uint64_t)(uintptr_t)crt__setusermatherr },
    { "_configthreadlocale",         (uint64_t)(uintptr_t)crt__configthreadlocale },
    { "_set_app_type",               (uint64_t)(uintptr_t)crt__set_app_type },
    { "_configure_wide_argv",        (uint64_t)(uintptr_t)crt__configure_wide_argv },
    { "_initialize_wide_environment",(uint64_t)(uintptr_t)crt__initialize_wide_environment },
    { "_configure_narrow_argv",      (uint64_t)(uintptr_t)crt__configure_narrow_argv },
    { "_initialize_narrow_environment", (uint64_t)(uintptr_t)crt__initialize_narrow_environment },
    { "_initterm",                   (uint64_t)(uintptr_t)crt__initterm },
    { "_initterm_e",                 (uint64_t)(uintptr_t)crt__initterm_e },
    { "_crt_atexit",                 (uint64_t)(uintptr_t)crt__crt_atexit },
    { "atexit",                      (uint64_t)(uintptr_t)crt_atexit },
    { "_register_onexit_function",   (uint64_t)(uintptr_t)crt__register_onexit_function },
    { "_initialize_onexit_table",    (uint64_t)(uintptr_t)crt__initialize_onexit_table },
    { "_execute_onexit_table",       (uint64_t)(uintptr_t)crt__execute_onexit_table },
    { "_cexit",                      (uint64_t)(uintptr_t)crt__cexit },
    { "exit",                        (uint64_t)(uintptr_t)crt_exit },
    { "_exit",                       (uint64_t)(uintptr_t)crt__exit },
    { "abort",                       (uint64_t)(uintptr_t)crt_abort },
    { "_seh_filter_exe",             (uint64_t)(uintptr_t)crt__seh_filter_exe },
    { "strerror",                    (uint64_t)(uintptr_t)crt_strerror },
    { "strlen",                      (uint64_t)(uintptr_t)crt_strlen },
    { "strnlen",                     (uint64_t)(uintptr_t)crt_strnlen },
    { "strcmp",                      (uint64_t)(uintptr_t)crt_strcmp },
    { "strncmp",                     (uint64_t)(uintptr_t)crt_strncmp },
    { "memcpy",                      (uint64_t)(uintptr_t)crt_memcpy },
    { "memmove",                     (uint64_t)(uintptr_t)crt_memmove },
    { "memset",                      (uint64_t)(uintptr_t)crt_memset },
    { "memcmp",                      (uint64_t)(uintptr_t)crt_memcmp },
    { "memchr",                      (uint64_t)(uintptr_t)crt_memchr },
    { "strchr",                      (uint64_t)(uintptr_t)crt_strchr },
    { "strstr",                      (uint64_t)(uintptr_t)crt_strstr },
    { "isspace",                     (uint64_t)(uintptr_t)crt_isspace },
    { "isalpha",                     (uint64_t)(uintptr_t)crt_isalpha },
    { "isalnum",                     (uint64_t)(uintptr_t)crt_isalnum },
    { "isxdigit",                    (uint64_t)(uintptr_t)crt_isxdigit },
    { "tolower",                     (uint64_t)(uintptr_t)crt_tolower },
    { "toupper",                     (uint64_t)(uintptr_t)crt_toupper },
    { "_isatty",                     (uint64_t)(uintptr_t)crt__isatty },
    { "strcoll",                     (uint64_t)(uintptr_t)crt_strcoll },
    { "strxfrm",                     (uint64_t)(uintptr_t)crt_strxfrm },
    { "wcslen",                      (uint64_t)(uintptr_t)crt_wcslen },
    { "wcsnlen",                     (uint64_t)(uintptr_t)crt_wcsnlen },
    { "wcscmp",                      (uint64_t)(uintptr_t)crt_wcscmp },
    { "wcscpy",                      (uint64_t)(uintptr_t)crt_wcscpy },
    { "wcscat",                      (uint64_t)(uintptr_t)crt_wcscat },
    { "wcscoll",                     (uint64_t)(uintptr_t)crt_wcscoll },
    { "wcsxfrm",                     (uint64_t)(uintptr_t)crt_wcsxfrm },
    { "towlower",                    (uint64_t)(uintptr_t)crt_towlower },
    { "towupper",                    (uint64_t)(uintptr_t)crt_towupper },
    { "iswctype",                    (uint64_t)(uintptr_t)crt_iswctype },
    { "wctype",                      (uint64_t)(uintptr_t)crt_wctype },
    { "mbrtowc",                     (uint64_t)(uintptr_t)crt_mbrtowc },
    { "wcrtomb",                     (uint64_t)(uintptr_t)crt_wcrtomb },
    { "mbsrtowcs",                   (uint64_t)(uintptr_t)crt_mbsrtowcs },
    { "atoi",                        (uint64_t)(uintptr_t)crt_atoi },
    { "strtol",                      (uint64_t)(uintptr_t)crt_strtol },
    { "strtoll",                     (uint64_t)(uintptr_t)crt_strtoll },
    { "strtoul",                     (uint64_t)(uintptr_t)crt_strtoul },
    { "frexp",                       (uint64_t)(uintptr_t)crt_frexp },
    { "__stdio_common_vfprintf",     (uint64_t)(uintptr_t)crt___stdio_common_vfprintf },
    { "__stdio_common_vfwprintf",    (uint64_t)(uintptr_t)crt___stdio_common_vfwprintf },
    { "__stdio_common_vsprintf",     (uint64_t)(uintptr_t)crt___stdio_common_vsprintf },
    { "vfprintf",                    (uint64_t)(uintptr_t)crt_vfprintf },
    { "vprintf",                     (uint64_t)(uintptr_t)crt_vprintf },
    { "fprintf",                     (uint64_t)(uintptr_t)crt_fprintf },
    { "printf",                      (uint64_t)(uintptr_t)crt_printf },
    { "puts",                        (uint64_t)(uintptr_t)crt_puts },
    { "fputc",                       (uint64_t)(uintptr_t)crt_fputc },
    { "putc",                        (uint64_t)(uintptr_t)crt_putc },
    { "putchar",                     (uint64_t)(uintptr_t)crt_putchar },
    { "fputs",                       (uint64_t)(uintptr_t)crt_fputs },
    { "fputwc",                      (uint64_t)(uintptr_t)crt_fputwc },
    { "putwc",                       (uint64_t)(uintptr_t)crt_putwc },
    { "fflush",                      (uint64_t)(uintptr_t)crt_fflush },
    { "setvbuf",                     (uint64_t)(uintptr_t)crt_setvbuf },
    { "getc",                        (uint64_t)(uintptr_t)crt_getc },
    { "getwc",                       (uint64_t)(uintptr_t)crt_getwc },
    { "ungetc",                      (uint64_t)(uintptr_t)crt_ungetc },
    { "ungetwc",                     (uint64_t)(uintptr_t)crt_ungetwc },
    { "_fileno",                     (uint64_t)(uintptr_t)crt__fileno },
    { "_get_osfhandle",              (uint64_t)(uintptr_t)crt__get_osfhandle },
    { "_read",                       (uint64_t)(uintptr_t)crt__read },
    { "_write",                      (uint64_t)(uintptr_t)crt__write },
    { "_close",                      (uint64_t)(uintptr_t)crt__close },
    { "_lseeki64",                   (uint64_t)(uintptr_t)crt__lseeki64 },
    { "_fseeki64",                   (uint64_t)(uintptr_t)crt__fseeki64 },
    { "_ftelli64",                   (uint64_t)(uintptr_t)crt__ftelli64 },
    { "_chsize_s",                   (uint64_t)(uintptr_t)crt__chsize_s },
    { "_wfopen",                     (uint64_t)(uintptr_t)crt__wfopen },
    { "fopen",                       (uint64_t)(uintptr_t)crt_fopen },
    { "_wopen",                      (uint64_t)(uintptr_t)crt__wopen },
    { "fread",                       (uint64_t)(uintptr_t)crt_fread },
    { "fwrite",                      (uint64_t)(uintptr_t)crt_fwrite },
    { "fclose",                      (uint64_t)(uintptr_t)crt_fclose },
    { "getenv",                      (uint64_t)(uintptr_t)crt_getenv },
    { "_wgetcwd",                    (uint64_t)(uintptr_t)crt__wgetcwd },
    { "localeconv",                  (uint64_t)(uintptr_t)crt_localeconv },
    { "setlocale",                   (uint64_t)(uintptr_t)crt_setlocale },
    { "_wstat64",                    (uint64_t)(uintptr_t)crt__wstat64 },
    { "_stat64",                     (uint64_t)(uintptr_t)crt__stat64 },
    { "_fstat64",                    (uint64_t)(uintptr_t)crt__fstat64 },
    { "_lock_file",                  (uint64_t)(uintptr_t)crt__lock_file },
    { "_unlock_file",                (uint64_t)(uintptr_t)crt__unlock_file },
    { "_wchmod",                     (uint64_t)(uintptr_t)crt__wchmod },
    { "_wchdir",                     (uint64_t)(uintptr_t)crt__wchdir },
    { "_wmkdir",                     (uint64_t)(uintptr_t)crt__wmkdir },
    { "_wfullpath",                  (uint64_t)(uintptr_t)crt__wfullpath },
    { "_wutime64",                   (uint64_t)(uintptr_t)crt__wutime64 },
    { "_wfindfirst64i32",            (uint64_t)(uintptr_t)crt__wfindfirst64i32 },
    { "_wfindnext64i32",             (uint64_t)(uintptr_t)crt__wfindnext64i32 },
    { "_findclose",                  (uint64_t)(uintptr_t)crt__findclose },
    { "strftime",                    (uint64_t)(uintptr_t)crt_strftime },
    { "wcsftime",                    (uint64_t)(uintptr_t)crt_wcsftime },
    { "rand_s",                      (uint64_t)(uintptr_t)crt_rand_s },
    { "__intrinsic_setjmp",          (uint64_t)(uintptr_t)crt___intrinsic_setjmp },
    { "longjmp",                     (uint64_t)(uintptr_t)crt_longjmp },
    { NULL, 0 }
};

const win32_export_t win32_ole32_exports[] = {
    { "CoInitialize",        (uint64_t)(uintptr_t)ole_CoInitializeEx },
    { "CoInitializeEx",      (uint64_t)(uintptr_t)ole_CoInitializeEx },
    { "CoUninitialize",      (uint64_t)(uintptr_t)ole_CoUninitialize },
    { "CoTaskMemAlloc",      (uint64_t)(uintptr_t)ole_CoTaskMemAlloc },
    { "CoTaskMemFree",       (uint64_t)(uintptr_t)ole_CoTaskMemFree },
    { "CoTaskMemRealloc",    (uint64_t)(uintptr_t)ole_CoTaskMemRealloc },
    { "CoCreateInstance",    (uint64_t)(uintptr_t)ole_CoCreateInstance },
    { "PropVariantClear",    (uint64_t)(uintptr_t)ole_PropVariantClear },
    { NULL, 0 }
};

const win32_export_t win32_advapi32_exports[] = {
    { "RegOpenKeyExW",          (uint64_t)(uintptr_t)adv_RegOpenKeyExW },
    { "RegOpenKeyExA",          (uint64_t)(uintptr_t)adv_RegOpenKeyExW },
    { "RegQueryValueExW",       (uint64_t)(uintptr_t)adv_RegQueryValueExW },
    { "RegGetValueW",           (uint64_t)(uintptr_t)adv_RegGetValueW },
    { "RegCloseKey",            (uint64_t)(uintptr_t)adv_RegCloseKey },
    { "OpenProcessToken",       (uint64_t)(uintptr_t)adv_OpenProcessToken },
    { "GetTokenInformation",    (uint64_t)(uintptr_t)adv_GetTokenInformation },
    { "EventRegister",          (uint64_t)(uintptr_t)adv_EventRegister },
    { "EventSetInformation",    (uint64_t)(uintptr_t)adv_EventSetInformation },
    { "EventUnregister",        (uint64_t)(uintptr_t)adv_EventUnregister },
    { "EventWriteTransfer",     (uint64_t)(uintptr_t)adv_EventWriteTransfer },
    { "GetSidSubAuthority",     (uint64_t)(uintptr_t)adv_GetSidSubAuthority },
    { "GetSidSubAuthorityCount",(uint64_t)(uintptr_t)adv_GetSidSubAuthorityCount },
    { NULL, 0 }
};


static void MSABI shl_DragAcceptFiles(HWND hwnd, BOOL fAccept)
{
    GOROS_UNUSED(hwnd); GOROS_UNUSED(fAccept);
}

static void MSABI shl_DragFinish(void* hDrop)
{
    GOROS_UNUSED(hDrop);
}

static UINT MSABI shl_DragQueryFileA(void* hDrop, UINT iFile, PSTR lpszFile, UINT cch)
{
    GOROS_UNUSED(hDrop); GOROS_UNUSED(iFile);
    if (lpszFile != NULL && cch > 0) lpszFile[0] = '\0';
    return 0;
}

static BOOL MSABI comdlg_GetOpenFileNameA(void* lpofn)
{
    GOROS_UNUSED(lpofn);
    return FALSE;
}

/* WINMM waveOut minimal shim (uses GOROS audio volume/stop) */
static uint32_t MSABI mm_waveOutOpen(HANDLE* phwo, UINT uDeviceID, const void* pwfx,
                                     uintptr_t dwCallback, uintptr_t dwInstance, DWORD fdwOpen)
{
    GOROS_UNUSED(uDeviceID); GOROS_UNUSED(pwfx);
    GOROS_UNUSED(dwCallback); GOROS_UNUSED(dwInstance); GOROS_UNUSED(fdwOpen);
    if (phwo != NULL) *phwo = (HANDLE)(uintptr_t)0x57415631;
    return 0; /* MMSYSERR_NOERROR */
}

static uint32_t MSABI mm_waveOutClose(HANDLE hwo)
{
    GOROS_UNUSED(hwo);
    audio_stop();
    return 0;
}

static uint32_t MSABI mm_waveOutPrepareHeader(HANDLE hwo, void* pwh, UINT cbwh)
{
    GOROS_UNUSED(hwo); GOROS_UNUSED(cbwh);
    if (pwh != NULL)
    {
        uint32_t* flags = (uint32_t*)((uint8_t*)pwh + 24);
        *flags |= 0x02U; /* WHDR_PREPARED */
    }
    return 0;
}

static uint32_t MSABI mm_waveOutUnprepareHeader(HANDLE hwo, void* pwh, UINT cbwh)
{
    GOROS_UNUSED(hwo); GOROS_UNUSED(cbwh);
    if (pwh != NULL)
    {
        uint32_t* flags = (uint32_t*)((uint8_t*)pwh + 24);
        *flags &= ~0x02U;
    }
    return 0;
}

static uint32_t MSABI mm_waveOutWrite(HANDLE hwo, void* pwh, UINT cbwh)
{
    GOROS_UNUSED(hwo); GOROS_UNUSED(cbwh);
    if (pwh != NULL)
    {
        uint32_t* flags = (uint32_t*)((uint8_t*)pwh + 24);
        *flags |= 0x01U; /* WHDR_DONE */
    }
    return 0;
}

static uint32_t MSABI mm_waveOutPause(HANDLE hwo)   { GOROS_UNUSED(hwo); return 0; }
static uint32_t MSABI mm_waveOutRestart(HANDLE hwo) { GOROS_UNUSED(hwo); return 0; }
static uint32_t MSABI mm_waveOutReset(HANDLE hwo)   { GOROS_UNUSED(hwo); audio_stop(); return 0; }
static uint32_t MSABI mm_waveOutSetVolume(HANDLE hwo, DWORD dwVolume)
{
    GOROS_UNUSED(hwo);
    uint32_t left = dwVolume & 0xFFFFU;
    uint8_t pct = (uint8_t)((left * 100U) / 65535U);
    audio_set_volume(pct);
    return 0;
}

const win32_export_t win32_shell32_exports[] = {
    { "ShellExecuteW",          (uint64_t)(uintptr_t)shl_ShellExecuteW },
    { "SHGetFolderPathW",       (uint64_t)(uintptr_t)shl_SHGetFolderPathW },
    { "GetVersion",             (uint64_t)(uintptr_t)shl_GetVersion },
    { "DragAcceptFiles",        (uint64_t)(uintptr_t)shl_DragAcceptFiles },
    { "DragFinish",             (uint64_t)(uintptr_t)shl_DragFinish },
    { "DragQueryFileA",         (uint64_t)(uintptr_t)shl_DragQueryFileA },
    { "GetOpenFileNameA",       (uint64_t)(uintptr_t)comdlg_GetOpenFileNameA },
    { "waveOutOpen",            (uint64_t)(uintptr_t)mm_waveOutOpen },
    { "waveOutClose",           (uint64_t)(uintptr_t)mm_waveOutClose },
    { "waveOutPrepareHeader",   (uint64_t)(uintptr_t)mm_waveOutPrepareHeader },
    { "waveOutUnprepareHeader", (uint64_t)(uintptr_t)mm_waveOutUnprepareHeader },
    { "waveOutWrite",           (uint64_t)(uintptr_t)mm_waveOutWrite },
    { "waveOutPause",           (uint64_t)(uintptr_t)mm_waveOutPause },
    { "waveOutRestart",         (uint64_t)(uintptr_t)mm_waveOutRestart },
    { "waveOutReset",           (uint64_t)(uintptr_t)mm_waveOutReset },
    { "waveOutSetVolume",       (uint64_t)(uintptr_t)mm_waveOutSetVolume },
    { NULL, 0 }
};

win32_export_t* win32_all_exports[] = {
    (win32_export_t*)win32_kernel32_exports,
    (win32_export_t*)win32_user32_exports,
    (win32_export_t*)win32_gdi32_exports,
    (win32_export_t*)win32_crt_exports,
    (win32_export_t*)win32_ole32_exports,
    (win32_export_t*)win32_advapi32_exports,
    (win32_export_t*)win32_shell32_exports,
    (win32_export_t*)win32_webview2_exports,
    NULL
};
