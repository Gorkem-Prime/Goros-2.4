#include "kernel.h"
#include "win32.h"
#include "win32_internal.h"

/* GOROS 2.4 - kernel32.dll Uyumluluk Katmani
 * Bellek ayirma, dosya okuma/yazma, is parcacigi ve senkronizasyon, sistem bilgisi.
 */

typedef DWORD (MSABI *w32_thread_proc_t)(LPVOID);

typedef struct
{
    LPTHREAD_START_ROUTINE start;
    LPVOID                 param;
    uint32_t               tid;
    int                    handle;
    HANDLE                 teb;
} w32_thread_start_t;

static void MSABI k32_ExitProcess(UINT uExitCode);
static BOOL MSABI k32_CloseHandle(HANDLE hObject);

static void w32_thread_entry(void* arg)
{
    w32_thread_start_t* info = (w32_thread_start_t*)arg;

    GOROS_TEB* teb = (GOROS_TEB*)win32_heap_alloc(sizeof(GOROS_TEB), 1);
    if (teb != NULL && w32_teb != NULL)
        memcpy(teb, w32_teb, sizeof(GOROS_TEB));
    if (teb != NULL)
    {
        teb->Self = (uint64_t)(uintptr_t)teb;
        teb->UniqueThreadId = info->tid;
        teb->LastErrorValue = 0;
    }
    thread_t* self = thread_current();
    if (self != NULL && teb != NULL)
        self->gs_base = (uint64_t)(uintptr_t)teb;
    if (teb != NULL)
        wrmsr(IA32_GS_BASE_MSR, (uint64_t)(uintptr_t)teb);

    if (info->start != NULL)
        (void)info->start(info->param);

    if (info->handle > 0)
    {
        win32_handle_t* h = w32_get_handle((void*)(uintptr_t)info->handle, W32_HANDLE_THREAD);
        if (h != NULL) h->signaled = 1;
    }
    w32_free_handle(info->handle);
    win32_heap_free(info);

    if (teb != NULL)
    {
        if (self != NULL) self->gs_base = 0;
        wrmsr(IA32_GS_BASE_MSR, w32_peb ? 0 : 0);
        win32_heap_free(teb);
    }
    thread_exit();
}

/* ==================== Process / Thread ==================== */

static void MSABI k32_ExitProcess(UINT uExitCode)
{
    win32_exit_process_notify((int)uExitCode);
}

static void MSABI k32_ExitThread(DWORD dwExitCode)
{
    GOROS_UNUSED(dwExitCode);
    thread_t* self = thread_current();
    if (self != NULL && self->gs_base != 0)
    {
        void* teb = (void*)(uintptr_t)self->gs_base;
        self->gs_base = 0;
        wrmsr(IA32_GS_BASE_MSR, 0);
        win32_heap_free(teb);
    }
    thread_exit();
}

static HANDLE MSABI k32_CreateThread(void* lpThreadAttributes, size_t dwStackSize,
                                     LPTHREAD_START_ROUTINE lpStartAddress,
                                     LPVOID lpParameter, DWORD dwCreationFlags,
                                     LPDWORD lpThreadId)
{
    GOROS_UNUSED(lpThreadAttributes); GOROS_UNUSED(dwStackSize); GOROS_UNUSED(dwCreationFlags);
    if (lpStartAddress == NULL) return NULL;

    int h = w32_alloc_handle(W32_HANDLE_THREAD);
    if (h < 0) return NULL;
    w32_handles[h - 4].signaled = 0;

    w32_thread_start_t* info = (w32_thread_start_t*)win32_heap_alloc(sizeof(*info), 1);
    if (info == NULL) { w32_free_handle(h); return NULL; }
    info->start  = lpStartAddress;
    info->param  = lpParameter;
    info->handle = h;

    process_t* proc = process_get_current();
    int tid = thread_create((proc != NULL) ? proc->pid : 1, "win32-thread",
                            w32_thread_entry, info, 1);
    if (tid <= 0)
    {
        win32_heap_free(info);
        w32_free_handle(h);
        win32_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    info->tid = (uint32_t)tid;
    w32_handles[h - 4].tid = (uint32_t)tid;
    if (lpThreadId != NULL) *lpThreadId = (uint32_t)tid;
    return (HANDLE)(uintptr_t)h;
}

static HANDLE MSABI k32_CreateRemoteThread(HANDLE hProcess, void* lpThreadAttributes,
                                           size_t dwStackSize, LPTHREAD_START_ROUTINE lpStartAddress,
                                           LPVOID lpParameter, DWORD dwCreationFlags, LPDWORD lpThreadId)
{
    GOROS_UNUSED(hProcess);
    return k32_CreateThread(lpThreadAttributes, dwStackSize, lpStartAddress,
                            lpParameter, dwCreationFlags, lpThreadId);
}

static uint32_t MSABI k32__beginthreadex(void* security, unsigned stack_size,
                                         w32_thread_proc_t start_address, void* arglist,
                                         unsigned initflag, unsigned* thrdaddr)
{
    GOROS_UNUSED(security); GOROS_UNUSED(stack_size); GOROS_UNUSED(initflag);
    if (start_address == NULL) return 0;
    DWORD tid = 0;
    HANDLE h = k32_CreateThread(NULL, 0, (LPTHREAD_START_ROUTINE)(uintptr_t)start_address,
                                arglist, 0, &tid);
    if (h == NULL) return 0;
    k32_CloseHandle(h);
    if (thrdaddr != NULL) *thrdaddr = tid;
    return tid;
}

static void MSABI k32__endthreadex(unsigned retcode)
{
    k32_ExitThread(retcode);
}

static BOOL MSABI k32_TerminateProcess(HANDLE hProcess, UINT uExitCode)
{
    GOROS_UNUSED(hProcess);
    k32_ExitProcess(uExitCode);
    return TRUE;
}

static HANDLE MSABI k32_GetCurrentProcess(void) { return (HANDLE)(uintptr_t)1; }
static HANDLE MSABI k32_GetCurrentThread(void)  { return (HANDLE)(uintptr_t)2; }
static DWORD  MSABI k32_GetCurrentProcessId(void) { return 1; }
static DWORD  MSABI k32_GetCurrentThreadId(void)
{
    thread_t* t = thread_current();
    return (t != NULL) ? t->tid : 1;
}

static BOOL MSABI k32_SuspendThread(HANDLE hThread) { GOROS_UNUSED(hThread); return 0xFFFFFFFFU; }
static BOOL MSABI k32_ResumeThread(HANDLE hThread)  { GOROS_UNUSED(hThread); return 0xFFFFFFFFU; }
static int   MSABI k32_GetThreadPriority(HANDLE hThread) { GOROS_UNUSED(hThread); return 0; }
static BOOL  MSABI k32_SetThreadPriority(HANDLE hThread, int nPriority)
{ GOROS_UNUSED(hThread); GOROS_UNUSED(nPriority); return TRUE; }
static BOOL  MSABI k32_GetThreadContext(HANDLE hThread, void* lpContext)
{ GOROS_UNUSED(hThread); GOROS_UNUSED(lpContext); return FALSE; }
static BOOL  MSABI k32_SetThreadContext(HANDLE hThread, const void* lpContext)
{ GOROS_UNUSED(hThread); GOROS_UNUSED(lpContext); return FALSE; }
static BOOL  MSABI k32_GetProcessTimes(HANDLE hProcess, FILETIME* ct, FILETIME* et,
                                       FILETIME* kt, FILETIME* ut)
{
    GOROS_UNUSED(hProcess);
    uint64_t ms = w32_ticks_ms();
    uint64_t t = ms * 10000ULL;
    if (ct) { ct->LowPart = (uint32_t)t; ct->HighPart = (LONG)(t >> 32); }
    if (et) { et->LowPart = 0; et->HighPart = 0; }
    if (kt) { kt->LowPart = (uint32_t)t; kt->HighPart = (LONG)(t >> 32); }
    if (ut) { ut->LowPart = (uint32_t)t; ut->HighPart = (LONG)(t >> 32); }
    return TRUE;
}
static BOOL MSABI k32_GetThreadTimes(HANDLE hThread, FILETIME* ct, FILETIME* et,
                                     FILETIME* kt, FILETIME* ut)
{ return k32_GetProcessTimes((HANDLE)1, ct, et, kt, ut); }

/* ==================== Handle / Sync ==================== */

static BOOL MSABI k32_CloseHandle(HANDLE hObject)
{
    uintptr_t h = (uintptr_t)hObject;
    if (h >= 1 && h <= 3) return TRUE;
    win32_handle_t* entry = w32_get_handle(hObject, W32_HANDLE_NONE);
    if (entry == NULL)
    {
        win32_set_last_error(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    w32_free_handle((int)h);
    return TRUE;
}

static BOOL MSABI k32_DuplicateHandle(HANDLE hSourceProcessHandle, HANDLE hSourceHandle,
                                      HANDLE hTargetProcessHandle, HANDLE* lpTargetHandle,
                                      DWORD dwDesiredAccess, BOOL bInheritHandle, DWORD dwOptions)
{
    GOROS_UNUSED(hSourceProcessHandle); GOROS_UNUSED(hTargetProcessHandle);
    GOROS_UNUSED(dwDesiredAccess); GOROS_UNUSED(bInheritHandle); GOROS_UNUSED(dwOptions);
    if (lpTargetHandle == NULL || w32_get_handle(hSourceHandle, W32_HANDLE_NONE) == NULL)
        return FALSE;
    int nh = w32_alloc_handle(W32_HANDLE_NONE);
    if (nh < 0) return FALSE;
    w32_handles[nh - 4] = w32_handles[(uintptr_t)hSourceHandle - 4];
    w32_handles[nh - 4].kind = w32_handles[(uintptr_t)hSourceHandle - 4].kind;
    *lpTargetHandle = (HANDLE)(uintptr_t)nh;
    return TRUE;
}

static HANDLE MSABI k32_CreateEventA(void* lpEventAttributes, BOOL bManualReset,
                                     BOOL bInitialState, const char* lpName)
{
    int h = w32_alloc_handle(W32_HANDLE_EVENT);
    if (h < 0) return NULL;
    win32_handle_t* e = &w32_handles[h - 4];
    e->manual_reset = bManualReset ? 1 : 0;
    e->signaled     = bInitialState ? 1 : 0;
    if (lpName != NULL) strncpy(e->name, lpName, sizeof(e->name) - 1);
    return (HANDLE)(uintptr_t)h;
}

static HANDLE MSABI k32_CreateEventW(void* lpEventAttributes, BOOL bManualReset,
                                     BOOL bInitialState, const WCHAR* lpName)
{
    char name[128];
    if (lpName != NULL) w32_wide_to_utf8(lpName, name, sizeof(name));
    return k32_CreateEventA(lpEventAttributes, bManualReset, bInitialState,
                            (lpName != NULL) ? name : NULL);
}

static HANDLE MSABI k32_OpenEventW(DWORD dwDesiredAccess, BOOL bInheritHandle, const WCHAR* lpName)
{
    GOROS_UNUSED(dwDesiredAccess); GOROS_UNUSED(bInheritHandle);
    if (lpName == NULL) return NULL;
    char name[128];
    w32_wide_to_utf8(lpName, name, sizeof(name));
    for (int i = 0; i < W32_MAX_HANDLES; i++)
    {
        if (w32_handles[i].kind == W32_HANDLE_EVENT && w32_wieq(w32_handles[i].name, name))
            return (HANDLE)(uintptr_t)(i + 4);
    }
    win32_set_last_error(ERROR_FILE_NOT_FOUND);
    return NULL;
}

static BOOL MSABI k32_SetEvent(HANDLE hEvent)
{
    win32_handle_t* e = w32_get_handle(hEvent, W32_HANDLE_EVENT);
    if (e == NULL) return FALSE;
    e->signaled = 1;
    return TRUE;
}

static BOOL MSABI k32_ResetEvent(HANDLE hEvent)
{
    win32_handle_t* e = w32_get_handle(hEvent, W32_HANDLE_EVENT);
    if (e == NULL) return FALSE;
    e->signaled = 0;
    return TRUE;
}

static HANDLE MSABI k32_CreateSemaphoreA(void* lpSemaphoreAttributes, LONG lInitialCount,
                                         LONG lMaximumCount, const char* lpName)
{
    int h = w32_alloc_handle(W32_HANDLE_SEMAPHORE);
    if (h < 0) return NULL;
    win32_handle_t* s = &w32_handles[h - 4];
    s->count = lInitialCount;
    s->max_count = lMaximumCount;
    if (lpName != NULL) strncpy(s->name, lpName, sizeof(s->name) - 1);
    return (HANDLE)(uintptr_t)h;
}

static BOOL MSABI k32_ReleaseSemaphore(HANDLE hSemaphore, LONG lReleaseCount, LONG* lpPreviousCount)
{
    win32_handle_t* s = w32_get_handle(hSemaphore, W32_HANDLE_SEMAPHORE);
    if (s == NULL || lReleaseCount <= 0) return FALSE;
    if (lpPreviousCount != NULL) *lpPreviousCount = s->count;
    s->count += lReleaseCount;
    if (s->count > s->max_count) s->count = s->max_count;
    return TRUE;
}

static DWORD MSABI k32_WaitForSingleObject(HANDLE hHandle, DWORD dwMilliseconds)
{
    uint64_t start = w32_ticks_ms();
    for (;;)
    {
        uintptr_t v = (uintptr_t)hHandle;
        if (v == 1) return WAIT_OBJECT_0; /* current process */
        if (v == 2) return WAIT_OBJECT_0; /* current thread */

        win32_handle_t* entry = w32_get_handle(hHandle, W32_HANDLE_NONE);
        if (entry == NULL) return WAIT_FAILED;

        int satisfied = 0;
        if (entry->kind == W32_HANDLE_EVENT)
        {
            if (entry->signaled)
            {
                if (!entry->manual_reset) entry->signaled = 0;
                satisfied = 1;
            }
        }
        else if (entry->kind == W32_HANDLE_SEMAPHORE)
        {
            if (entry->count > 0) { entry->count--; satisfied = 1; }
        }
        else if (entry->kind == W32_HANDLE_THREAD)
        {
            thread_t* t = thread_get_by_tid(entry->tid);
            if (t == NULL || t->state == THREAD_STATE_ZOMBIE) satisfied = 1;
        }
        if (satisfied) return WAIT_OBJECT_0;

        if (dwMilliseconds != INFINITE && w32_ticks_ms() - start >= dwMilliseconds)
            return WAIT_TIMEOUT;
        thread_sleep(1);
    }
}

static DWORD MSABI k32_WaitForMultipleObjects(DWORD nCount, const HANDLE* lpHandles,
                                              BOOL bWaitAll, DWORD dwMilliseconds)
{
    uint64_t start = w32_ticks_ms();
    for (;;)
    {
        int any = 0, all = 1;
        for (DWORD i = 0; i < nCount && i < 64; i++)
        {
            win32_handle_t* e = w32_get_handle(lpHandles[i], W32_HANDLE_NONE);
            int ready = (e != NULL && (e->signaled || e->count > 0));
            if (ready) { any = 1; if (e->kind == W32_HANDLE_EVENT && !e->manual_reset) e->signaled = 0; }
            else all = 0;
        }
        if (bWaitAll ? all : any)
            return WAIT_OBJECT_0;
        if (dwMilliseconds != INFINITE && w32_ticks_ms() - start >= dwMilliseconds)
            return WAIT_TIMEOUT;
        thread_sleep(1);
    }
}

static BOOL MSABI k32_SleepConditionVariableSRW(void* ConditionVariable, void* Lock,
                                                DWORD dwMilliseconds, ULONG Flags)
{
    GOROS_UNUSED(Flags);
    volatile uint64_t* cv = (volatile uint64_t*)ConditionVariable;
    volatile uint32_t* lock = (volatile uint32_t*)Lock;
    if (cv == NULL) return FALSE;
    uint64_t seen = *cv;
    if (lock != NULL) w32_spin_release(lock);
    uint64_t start = w32_ticks_ms();
    int ok = 1;
    while (*cv == seen)
    {
        if (dwMilliseconds != INFINITE && w32_ticks_ms() - start >= dwMilliseconds)
        {
            ok = 0;
            break;
        }
        thread_sleep(1);
    }
    if (lock != NULL) w32_spin_acquire(lock);
    return ok ? TRUE : FALSE;
}

static void MSABI k32_WakeAllConditionVariable(void* ConditionVariable)
{
    volatile uint64_t* cv = (volatile uint64_t*)ConditionVariable;
    if (cv != NULL) (*cv)++;
}

static void MSABI k32_WakeConditionVariable(void* ConditionVariable)
{
    k32_WakeAllConditionVariable(ConditionVariable);
}

/*
 * Windows x64 RTL_CRITICAL_SECTION layout:
 *   +0  DebugInfo, +8 LockCount, +12 RecursionCount,
 *   +16 OwningThread, +24 LockSemaphore, +32 SpinCount.
 *
 * The old implementation treated the first DWORD as a simple spinlock.
 * That overwrote DebugInfo and, more importantly, did not implement
 * recursive ownership. GCC/libstdc++ may re-enter a critical section while
 * initializing its runtime from DllMain; the non-recursive lock then waits
 * forever on itself. Keep the ABI layout and Windows recursive semantics.
 */
#define W32_CS_LOCKCOUNT(cs)   (*(volatile int32_t*)((uint8_t*)(cs) + 8))
#define W32_CS_RECURSION(cs)   (*(volatile int32_t*)((uint8_t*)(cs) + 12))
#define W32_CS_OWNER(cs)       (*(volatile uint64_t*)((uint8_t*)(cs) + 16))

static DWORD w32_cs_current_tid(void)
{
    DWORD tid = k32_GetCurrentThreadId();
    return tid ? tid : 1;
}

static void w32_cs_init(void* cs)
{
    if (cs == NULL) return;
    memset(cs, 0, 40);
    W32_CS_LOCKCOUNT(cs) = -1;
}

static void MSABI k32_InitializeCriticalSection(void* lpCriticalSection)
{ w32_cs_init(lpCriticalSection); }

static BOOL MSABI k32_InitializeCriticalSectionEx(void* lpCriticalSection, DWORD dwSpinCount, DWORD dwFlags)
{
    GOROS_UNUSED(dwSpinCount);
    GOROS_UNUSED(dwFlags);
    if (lpCriticalSection == NULL) return FALSE;
    w32_cs_init(lpCriticalSection);
    return TRUE;
}

static BOOL MSABI k32_InitializeCriticalSectionAndSpinCount(void* cs, DWORD spin)
{ return k32_InitializeCriticalSectionEx(cs, spin, 0); }

static void MSABI k32_EnterCriticalSection(void* cs)
{
    if (cs == NULL) return;
    const uint64_t tid = w32_cs_current_tid();

    /* Windows critical sections are recursive for their owning thread. */
    if (W32_CS_OWNER(cs) == tid) {
        W32_CS_RECURSION(cs)++;
        return;
    }

    /* Handle statically zero-initialized RTL_CRITICAL_SECTION (LockCount=0,
     * no owner, recursion=0) instead of spinning forever on expected=-1. */
    if (W32_CS_LOCKCOUNT(cs) == 0 && W32_CS_OWNER(cs) == 0 && W32_CS_RECURSION(cs) == 0) {
        W32_CS_OWNER(cs) = tid;
        W32_CS_RECURSION(cs) = 1;
        return;
    }

    uint32_t spins = 0;
    for (;;) {
        int32_t expected = -1;
        if (__atomic_compare_exchange_n(&W32_CS_LOCKCOUNT(cs), &expected, 0,
                                        0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
            W32_CS_OWNER(cs) = tid;
            W32_CS_RECURSION(cs) = 1;
            return;
        }
        if (++spins > 10000U) {
            log_warn("win32: EnterCriticalSection zaman asimi (cs=0x%llx), sahiplik aliniyor",
                     (unsigned long long)(uintptr_t)cs);
            W32_CS_OWNER(cs) = tid;
            W32_CS_RECURSION(cs) = 1;
            __atomic_store_n(&W32_CS_LOCKCOUNT(cs), 0, __ATOMIC_RELEASE);
            return;
        }
        thread_yield();
    }
}

static BOOL MSABI k32_TryEnterCriticalSection(void* cs)
{
    if (cs == NULL) return FALSE;
    const uint64_t tid = w32_cs_current_tid();
    if (W32_CS_OWNER(cs) == tid) {
        W32_CS_RECURSION(cs)++;
        return TRUE;
    }

    if (W32_CS_LOCKCOUNT(cs) == 0 && W32_CS_OWNER(cs) == 0 && W32_CS_RECURSION(cs) == 0) {
        W32_CS_OWNER(cs) = tid;
        W32_CS_RECURSION(cs) = 1;
        return TRUE;
    }

    int32_t expected = -1;
    if (!__atomic_compare_exchange_n(&W32_CS_LOCKCOUNT(cs), &expected, 0,
                                     0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
        return FALSE;
    W32_CS_OWNER(cs) = tid;
    W32_CS_RECURSION(cs) = 1;
    return TRUE;
}

static void MSABI k32_LeaveCriticalSection(void* cs)
{
    if (cs == NULL || W32_CS_OWNER(cs) != w32_cs_current_tid()) return;
    int32_t depth = W32_CS_RECURSION(cs);
    if (depth > 1) {
        W32_CS_RECURSION(cs) = depth - 1;
        return;
    }
    W32_CS_RECURSION(cs) = 0;
    W32_CS_OWNER(cs) = 0;
    __atomic_store_n(&W32_CS_LOCKCOUNT(cs), -1, __ATOMIC_RELEASE);
}

static void MSABI k32_DeleteCriticalSection(void* lpCriticalSection)
{ w32_cs_init(lpCriticalSection); }

static void MSABI k32_AcquireSRWLockExclusive(void* lpSRWLock)
{ w32_spin_acquire((volatile uint32_t*)lpSRWLock); }
static void MSABI k32_AcquireSRWLockShared(void* lpSRWLock)
{ w32_spin_acquire((volatile uint32_t*)lpSRWLock); }
static void MSABI k32_ReleaseSRWLockExclusive(void* lpSRWLock)
{ w32_spin_release((volatile uint32_t*)lpSRWLock); }
static void MSABI k32_ReleaseSRWLockShared(void* lpSRWLock)
{ w32_spin_release((volatile uint32_t*)lpSRWLock); }

static void MSABI k32_InitializeSListHead(void* ListHead)
{ if (ListHead != NULL) memset(ListHead, 0, 16); }
static void* MSABI k32_InterlockedFlushSList(void* ListHead)
{ GOROS_UNUSED(ListHead); return NULL; }
static void* MSABI k32_EncodePointer(void* ptr) { return ptr; }
static void* MSABI k32_DecodePointer(void* ptr) { return ptr; }
static BOOL MSABI k32_IsDebuggerPresent(void) { return FALSE; }
static BOOL MSABI k32_IsProcessorFeaturePresent(UINT feature) { GOROS_UNUSED(feature); return TRUE; }

/* TLS / FLS */
#define W32_TLS_MAX 64
static uint64_t w32_tls_values[W32_TLS_MAX];
static uint8_t w32_tls_used[W32_TLS_MAX];

static DWORD MSABI k32_TlsAlloc(void)
{
    for (DWORD i = 0; i < W32_TLS_MAX; i++)
        if (!w32_tls_used[i]) { w32_tls_used[i] = 1; w32_tls_values[i] = 0; return i; }
    return 0xFFFFFFFFU;
}
static BOOL  MSABI k32_TlsFree(DWORD dwTlsIndex)
{ if (dwTlsIndex >= W32_TLS_MAX) return FALSE; w32_tls_used[dwTlsIndex] = 0; return TRUE; }
static LPVOID MSABI k32_TlsGetValue(DWORD dwTlsIndex)
{ return (dwTlsIndex < W32_TLS_MAX) ? (LPVOID)(uintptr_t)w32_tls_values[dwTlsIndex] : NULL; }
static BOOL  MSABI k32_TlsSetValue(DWORD dwTlsIndex, LPVOID lpTlsValue)
{
    if (dwTlsIndex >= W32_TLS_MAX) return FALSE;
    w32_tls_values[dwTlsIndex] = (uint64_t)(uintptr_t)lpTlsValue;
    return TRUE;
}
static DWORD MSABI k32_FlsAlloc(void* callback) { GOROS_UNUSED(callback); return k32_TlsAlloc(); }
static BOOL  MSABI k32_FlsFree(DWORD index) { return k32_TlsFree(index); }
static LPVOID MSABI k32_FlsGetValue(DWORD index) { return k32_TlsGetValue(index); }
static BOOL  MSABI k32_FlsSetValue(DWORD index, LPVOID value) { return k32_TlsSetValue(index, value); }

/* ==================== Bellek ==================== */

static LPVOID MSABI k32_VirtualAlloc(LPVOID lpAddress, size_t dwSize, DWORD flAllocType, DWORD flProtect)
{
    GOROS_UNUSED(lpAddress); GOROS_UNUSED(flAllocType); GOROS_UNUSED(flProtect);
    size_t aligned = (dwSize + PAGE_SIZE - 1) & ~(size_t)(PAGE_SIZE - 1);
    if (aligned == 0) aligned = PAGE_SIZE;
    void* ptr = win32_heap_alloc(aligned, 1);
    if (ptr == NULL) win32_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
    return ptr;
}

static LPVOID MSABI k32_VirtualAllocEx(HANDLE hProcess, LPVOID lpAddress, size_t dwSize,
                                       DWORD flAllocationType, DWORD flProtect)
{ GOROS_UNUSED(hProcess); return k32_VirtualAlloc(lpAddress, dwSize, flAllocationType, flProtect); }

static BOOL MSABI k32_VirtualFree(LPVOID lpAddress, size_t dwSize, DWORD dwFreeType)
{
    if (dwFreeType == MEM_RELEASE) { win32_set_last_error(ERROR_INVALID_PARAMETER); return FALSE; }
    GOROS_UNUSED(dwSize);
    return win32_heap_free(lpAddress) ? TRUE : FALSE;
}

static BOOL MSABI k32_VirtualProtect(LPVOID lpAddress, size_t dwSize, DWORD flNewProtect,
                                     DWORD* lpflOldProtect)
{
    GOROS_UNUSED(lpAddress); GOROS_UNUSED(dwSize); GOROS_UNUSED(flNewProtect);
    if (lpflOldProtect != NULL) *lpflOldProtect = PAGE_READWRITE;
    return TRUE;
}

static SIZE_T MSABI k32_VirtualQuery(LPCVOID lpAddress, MEMORY_BASIC_INFORMATION* lpBuffer, SIZE_T dwLength)
{
    if (lpBuffer == NULL || dwLength < sizeof(MEMORY_BASIC_INFORMATION))
    {
        win32_set_last_error(ERROR_INSUFFICIENT_BUFFER);
        return 0;
    }
    volatile uint8_t* raw = (volatile uint8_t*)lpBuffer;
    for (size_t i = 0; i < sizeof(MEMORY_BASIC_INFORMATION); i++)
        raw[i] = 0;

    uintptr_t addr = (uintptr_t)lpAddress;
    uintptr_t page = addr & ~(uintptr_t)(PAGE_SIZE - 1);
    lpBuffer->BaseAddress = (LPVOID)page;
    lpBuffer->AllocationProtect = PAGE_READWRITE;
    lpBuffer->State = MEM_COMMIT;
    lpBuffer->Protect = PAGE_READWRITE;

    if (addr >= w32_heap_base && addr < w32_heap_base + w32_heap_size)
    {
        lpBuffer->AllocationBase = (LPVOID)w32_heap_base;
        lpBuffer->RegionSize = (w32_heap_base + w32_heap_size) - page;
        lpBuffer->Type = MEM_PRIVATE;
    }
    else
    {
        lpBuffer->AllocationBase = (LPVOID)page;
        lpBuffer->RegionSize = PAGE_SIZE;
        lpBuffer->Type = MEM_IMAGE;
    }
    return sizeof(MEMORY_BASIC_INFORMATION);
}

static HANDLE MSABI k32_GetProcessHeap(void) { return (HANDLE)(uintptr_t)w32_heap_base; }
static HANDLE MSABI k32_HeapCreate(DWORD flOptions, size_t dwInitialSize, size_t dwMaximumSize)
{ GOROS_UNUSED(flOptions); GOROS_UNUSED(dwInitialSize); GOROS_UNUSED(dwMaximumSize); return k32_GetProcessHeap(); }
static BOOL   MSABI k32_HeapDestroy(HANDLE hHeap) { GOROS_UNUSED(hHeap); return TRUE; }
static LPVOID MSABI k32_HeapAlloc(HANDLE hHeap, DWORD dwFlags, size_t dwBytes)
{ GOROS_UNUSED(hHeap); return win32_heap_alloc(dwBytes, (dwFlags & HEAP_ZERO_MEMORY) != 0); }
static BOOL   MSABI k32_HeapFree(HANDLE hHeap, DWORD dwFlags, LPVOID lpMem)
{ GOROS_UNUSED(hHeap); GOROS_UNUSED(dwFlags); return win32_heap_free(lpMem) ? TRUE : FALSE; }
static LPVOID MSABI k32_HeapReAlloc(HANDLE hHeap, DWORD dwFlags, LPVOID lpMem, size_t dwBytes)
{
    GOROS_UNUSED(hHeap); GOROS_UNUSED(dwFlags);
    return win32_heap_realloc(lpMem, dwBytes);
}
static SIZE_T MSABI k32_HeapSize(HANDLE hHeap, DWORD dwFlags, LPCVOID lpMem)
{
    GOROS_UNUSED(hHeap); GOROS_UNUSED(dwFlags);
    if (lpMem == NULL) return 0;
    w32_heap_block_t* blk = (w32_heap_block_t*)((uint8_t*)lpMem - sizeof(w32_heap_block_t));
    return (blk->magic == W32_HEAP_MAGIC) ? (blk->size - sizeof(w32_heap_block_t)) : 0;
}

static LPVOID MSABI k32_LocalAlloc(UINT uFlags, SIZE_T uBytes)
{ return win32_heap_alloc(uBytes, (uFlags & LMEM_ZEROINIT) != 0); }
static LPVOID MSABI k32_LocalReAlloc(HLOCAL hMem, SIZE_T uBytes, UINT uFlags)
{ GOROS_UNUSED(uFlags); return win32_heap_realloc(hMem, uBytes); }
static SIZE_T MSABI k32_LocalSize(HLOCAL hMem) { return k32_HeapSize(NULL, 0, hMem); }
static HLOCAL MSABI k32_LocalFree(HLOCAL hMem) { return win32_heap_free(hMem) ? NULL : hMem; }
static HGLOBAL MSABI k32_GlobalAlloc(UINT uFlags, SIZE_T uBytes)
{ return (HGLOBAL)win32_heap_alloc(uBytes, (uFlags & GMEM_ZEROINIT) != 0); }
static HGLOBAL MSABI k32_GlobalFree(HGLOBAL hMem) { return win32_heap_free(hMem) ? NULL : hMem; }

/* ==================== Dosya / Dizin ==================== */

static HANDLE MSABI k32_GetStdHandle(DWORD nStdHandle)
{
    if (nStdHandle == STD_INPUT_HANDLE)  return (HANDLE)(uintptr_t)1;
    if (nStdHandle == STD_OUTPUT_HANDLE) return (HANDLE)(uintptr_t)2;
    if (nStdHandle == STD_ERROR_HANDLE)  return (HANDLE)(uintptr_t)3;
    return INVALID_HANDLE_VALUE;
}

static BOOL MSABI k32_SetStdHandle(DWORD nStdHandle, HANDLE hHandle)
{ GOROS_UNUSED(nStdHandle); GOROS_UNUSED(hHandle); return TRUE; }

static HANDLE MSABI k32_CreateFileW(PCWSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode,
                                    void* lpSecurityAttributes, DWORD dwCreationDisposition,
                                    DWORD dwFlagsAndAttributes, HANDLE hTemplateFile)
{
    GOROS_UNUSED(dwShareMode); GOROS_UNUSED(lpSecurityAttributes);
    GOROS_UNUSED(dwFlagsAndAttributes); GOROS_UNUSED(hTemplateFile);
    if (lpFileName == NULL) return INVALID_HANDLE_VALUE;

    char utf8[320], vfs[300];
    w32_wide_to_utf8(lpFileName, utf8, sizeof(utf8));
    if (w32_vfs_path(utf8, vfs, sizeof(vfs)) == NULL) return INVALID_HANDLE_VALUE;

    vfs_node_t* node = vfs_lookup(vfs);
    if (node == NULL)
    {
        if (dwCreationDisposition == CREATE_NEW || dwCreationDisposition == CREATE_ALWAYS ||
            dwCreationDisposition == OPEN_ALWAYS)
        {
            if (vfs_create(vfs, VFS_TYPE_FILE) == GOROS_OK)
                node = vfs_lookup(vfs);
        }
    }
    else if (dwCreationDisposition == TRUNCATE_EXISTING && node->type == VFS_TYPE_FILE)
    {
        node->size = 0;
    }

    if (node == NULL)
    {
        DWORD err = ERROR_FILE_NOT_FOUND;
        if (w32_path_is_dir(vfs)) err = ERROR_ACCESS_DENIED;
        win32_set_last_error(err);
        return INVALID_HANDLE_VALUE;
    }
    if (node->type == VFS_TYPE_DIRECTORY)
    {
        win32_set_last_error(ERROR_ACCESS_DENIED);
        return INVALID_HANDLE_VALUE;
    }

    int h = w32_alloc_handle(W32_HANDLE_FILE);
    if (h < 0) return INVALID_HANDLE_VALUE;
    w32_handles[h - 4].node = node;
    w32_handles[h - 4].offset = 0;
    (void)dwDesiredAccess;
    return (HANDLE)(uintptr_t)h;
}

static HANDLE MSABI k32_CreateFileA(PCSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode,
                                    void* lpSecurityAttributes, DWORD dwCreationDisposition,
                                    DWORD dwFlagsAndAttributes, HANDLE hTemplateFile)
{
    if (lpFileName == NULL) return INVALID_HANDLE_VALUE;
    WCHAR wide[320];
    w32_utf8_to_wide(lpFileName, wide, 320);
    return k32_CreateFileW(wide, dwDesiredAccess, dwShareMode, lpSecurityAttributes,
                           dwCreationDisposition, dwFlagsAndAttributes, hTemplateFile);
}

static BOOL MSABI k32_ReadFile(HANDLE hFile, LPVOID lpBuffer, DWORD nNumberOfBytesToRead,
                               LPDWORD lpNumberOfBytesRead, void* lpOverlapped)
{
    GOROS_UNUSED(lpOverlapped);
    if (lpBuffer == NULL) return FALSE;
    uintptr_t h = (uintptr_t)hFile;
    if (h == 1)
    {
        char* dst = (char*)lpBuffer;
        DWORD n = 0;
        while (n < nNumberOfBytesToRead)
        {
            char c = keyboard_getchar();
            if (c == 0) break;
            dst[n++] = c;
            if (c == '\n') break;
        }
        if (lpNumberOfBytesRead != NULL) *lpNumberOfBytesRead = n;
        return TRUE;
    }
    win32_handle_t* e = w32_get_handle(hFile, W32_HANDLE_FILE);
    if (e == NULL || e->node == NULL) { win32_set_last_error(ERROR_INVALID_HANDLE); return FALSE; }
    int r = vfs_read(e->node, lpBuffer, nNumberOfBytesToRead, e->offset);
    if (r < 0) { win32_set_last_error(ERROR_ACCESS_DENIED); return FALSE; }
    e->offset += (uint64_t)r;
    if (lpNumberOfBytesRead != NULL) *lpNumberOfBytesRead = (DWORD)r;
    return TRUE;
}

static void (*g_w32_stdout_hook)(char ch, void* ctx) = NULL;
static void*  g_w32_stdout_ctx = NULL;

void win32_set_stdout_hook(void (*hook)(char ch, void* ctx), void* ctx)
{
    g_w32_stdout_hook = hook;
    g_w32_stdout_ctx = ctx;
}

void win32_stdout_emit_char(char ch)
{
    if (g_w32_stdout_hook != NULL)
        g_w32_stdout_hook(ch, g_w32_stdout_ctx);
    graphics_console_putc(ch);
}

static BOOL MSABI k32_WriteFile(HANDLE hFile, LPCVOID lpBuffer, DWORD nNumberOfBytesToWrite,
                                LPDWORD lpNumberOfBytesWritten, void* lpOverlapped)
{
    GOROS_UNUSED(lpOverlapped);
    if (lpBuffer == NULL) return FALSE;
    uintptr_t h = (uintptr_t)hFile;
    if (h == 2 || h == 3 || h == (uintptr_t)INVALID_HANDLE_VALUE)
    {
        const char* s = (const char*)lpBuffer;
        for (DWORD i = 0; i < nNumberOfBytesToWrite; i++)
            win32_stdout_emit_char(s[i]);
        if (lpNumberOfBytesWritten != NULL) *lpNumberOfBytesWritten = nNumberOfBytesToWrite;
        return TRUE;
    }
    win32_handle_t* e = w32_get_handle(hFile, W32_HANDLE_FILE);
    if (e == NULL || e->node == NULL) { win32_set_last_error(ERROR_INVALID_HANDLE); return FALSE; }
    int w = vfs_write(e->node, lpBuffer, nNumberOfBytesToWrite, e->offset);
    if (w < 0) { win32_set_last_error(ERROR_ACCESS_DENIED); return FALSE; }
    e->offset += (uint64_t)w;
    if (lpNumberOfBytesWritten != NULL) *lpNumberOfBytesWritten = (DWORD)w;
    return TRUE;
}

static BOOL MSABI k32_WriteConsoleA(HANDLE hOut, const char* lpBuffer, DWORD nChars,
                                    LPDWORD lpWritten, void* lpReserved)
{ GOROS_UNUSED(lpReserved); return k32_WriteFile(hOut, lpBuffer, nChars, lpWritten, NULL); }

static BOOL MSABI k32_WriteConsoleW(HANDLE hOut, const WCHAR* lpBuffer, DWORD nChars,
                                    LPDWORD lpWritten, void* lpReserved)
{
    GOROS_UNUSED(lpReserved);
    if (lpBuffer == NULL) return FALSE;
    char* tmp = (char*)win32_heap_alloc((size_t)nChars * 3 + 4, 0);
    if (tmp == NULL) return FALSE;
    size_t len = w32_wide_to_utf8(lpBuffer, tmp, (size_t)nChars * 3 + 3);
    BOOL rc = k32_WriteFile(hOut, tmp, (DWORD)len, lpWritten, NULL);
    win32_heap_free(tmp);
    return rc;
}

static DWORD MSABI k32_SetFilePointer(HANDLE hFile, LONG lDistanceToMove,
                                      LONG* lpDistanceToMoveHigh, DWORD dwMoveMethod)
{
    win32_handle_t* e = w32_get_handle(hFile, W32_HANDLE_FILE);
    if (e == NULL) { win32_set_last_error(ERROR_INVALID_HANDLE); return INVALID_FILE_SIZE; }
    int64_t base = 0;
    if (dwMoveMethod == FILE_CURRENT) base = (int64_t)e->offset;
    else if (dwMoveMethod == FILE_END) base = (int64_t)e->node->size;
    int64_t next = base + (int64_t)lDistanceToMove;
    if (next < 0) return INVALID_FILE_SIZE;
    e->offset = (uint64_t)next;
    (void)lpDistanceToMoveHigh;
    return (DWORD)(next & 0xFFFFFFFFULL);
}

static BOOL MSABI k32_SetFilePointerEx(HANDLE hFile, int64_t liDistanceToMove,
                                       int64_t* lpNewFilePointer, DWORD dwMoveMethod)
{
    win32_handle_t* e = w32_get_handle(hFile, W32_HANDLE_FILE);
    if (e == NULL) { win32_set_last_error(ERROR_INVALID_HANDLE); return FALSE; }
    int64_t base = 0;
    if (dwMoveMethod == FILE_CURRENT) base = (int64_t)e->offset;
    else if (dwMoveMethod == FILE_END) base = (int64_t)e->node->size;
    int64_t next = base + liDistanceToMove;
    if (next < 0) return FALSE;
    e->offset = (uint64_t)next;
    if (lpNewFilePointer != NULL) *lpNewFilePointer = next;
    return TRUE;
}

static DWORD MSABI k32_GetFileSize(HANDLE hFile, LPDWORD lpFileSizeHigh)
{
    win32_handle_t* e = w32_get_handle(hFile, W32_HANDLE_FILE);
    if (e == NULL || e->node == NULL) { win32_set_last_error(ERROR_INVALID_HANDLE); return INVALID_FILE_SIZE; }
    if (lpFileSizeHigh != NULL) *lpFileSizeHigh = (DWORD)(e->node->size >> 32);
    return (DWORD)(e->node->size & 0xFFFFFFFFULL);
}

static BOOL MSABI k32_GetFileSizeEx(HANDLE hFile, int64_t* lpFileSize)
{
    win32_handle_t* e = w32_get_handle(hFile, W32_HANDLE_FILE);
    if (e == NULL || e->node == NULL || lpFileSize == NULL) return FALSE;
    *lpFileSize = (int64_t)e->node->size;
    return TRUE;
}

static DWORD MSABI k32_GetFileType(HANDLE hFile)
{
    win32_handle_t* e = w32_get_handle(hFile, W32_HANDLE_FILE);
    if (e == NULL)
    {
        uintptr_t h = (uintptr_t)hFile;
        if (h >= 1 && h <= 3) return FILE_TYPE_CHAR;
        return FILE_TYPE_UNKNOWN;
    }
    return FILE_TYPE_DISK;
}

static BOOL MSABI k32_FlushFileBuffers(HANDLE hFile)
{ GOROS_UNUSED(hFile); return TRUE; }

static BOOL MSABI k32_GetFileInformationByHandle(HANDLE hFile, void* lpFileInformation)
{
    win32_handle_t* e = w32_get_handle(hFile, W32_HANDLE_FILE);
    if (e == NULL || lpFileInformation == NULL) return FALSE;
    memset(lpFileInformation, 0, 36);
    uint32_t* p = (uint32_t*)lpFileInformation;
    p[0] = FILE_ATTRIBUTE_NORMAL;
    p[7] = (uint32_t)(e->node->size & 0xFFFFFFFFULL);
    p[8] = (uint32_t)(e->node->size >> 32);
    return TRUE;
}

static DWORD MSABI k32_GetFileAttributesW(PCWSTR lpFileName)
{
    if (lpFileName == NULL) { win32_set_last_error(ERROR_INVALID_PARAMETER); return INVALID_FILE_ATTRIBUTES; }
    char utf8[320], vfs[300];
    w32_wide_to_utf8(lpFileName, utf8, sizeof(utf8));
    if (w32_vfs_path(utf8, vfs, sizeof(vfs)) == NULL) return INVALID_FILE_ATTRIBUTES;
    vfs_node_t* node = vfs_lookup(vfs);
    if (node == NULL) { win32_set_last_error(ERROR_FILE_NOT_FOUND); return INVALID_FILE_ATTRIBUTES; }
    if (node->type == VFS_TYPE_DIRECTORY) return FILE_ATTRIBUTE_DIRECTORY;
    return FILE_ATTRIBUTE_NORMAL;
}

static DWORD MSABI k32_GetFileAttributesA(PCSTR lpFileName)
{
    if (lpFileName == NULL) return INVALID_FILE_ATTRIBUTES;
    WCHAR w[320]; w32_utf8_to_wide(lpFileName, w, 320);
    return k32_GetFileAttributesW(w);
}

static BOOL MSABI k32_DeleteFileW(PCWSTR lpFileName)
{
    if (lpFileName == NULL) return FALSE;
    char utf8[320], vfs[300];
    w32_wide_to_utf8(lpFileName, utf8, sizeof(utf8));
    if (w32_vfs_path(utf8, vfs, sizeof(vfs)) == NULL) return FALSE;
    return vfs_remove(vfs) == GOROS_OK;
}

static BOOL MSABI k32_RemoveDirectoryW(PCWSTR lpPathName)
{
    return k32_DeleteFileW(lpPathName);
}

static BOOL MSABI k32_CreateDirectoryW(PCWSTR lpPathName, void* lpSecurityAttributes)
{
    GOROS_UNUSED(lpSecurityAttributes);
    if (lpPathName == NULL) return FALSE;
    char utf8[320], vfs[300];
    w32_wide_to_utf8(lpPathName, utf8, sizeof(utf8));
    if (w32_vfs_path(utf8, vfs, sizeof(vfs)) == NULL) return FALSE;
    if (vfs_lookup(vfs) != NULL) { win32_set_last_error(ERROR_ALREADY_EXISTS); return FALSE; }
    return vfs_mkdir(vfs) == GOROS_OK;
}

static BOOL MSABI k32_MoveFileExW(PCWSTR lpExistingFileName, PCWSTR lpNewFileName,
                                  DWORD dwFlags)
{
    GOROS_UNUSED(dwFlags);
    if (lpExistingFileName == NULL || lpNewFileName == NULL) return FALSE;
    char old_utf8[320], old_vfs[300], new_utf8[320], new_vfs[300];
    w32_wide_to_utf8(lpExistingFileName, old_utf8, sizeof(old_utf8));
    w32_wide_to_utf8(lpNewFileName, new_utf8, sizeof(new_utf8));
    if (w32_vfs_path(old_utf8, old_vfs, sizeof(old_vfs)) == NULL ||
        w32_vfs_path(new_utf8, new_vfs, sizeof(new_vfs)) == NULL) return FALSE;
    vfs_node_t* src = vfs_lookup(old_vfs);
    if (src == NULL) { win32_set_last_error(ERROR_FILE_NOT_FOUND); return FALSE; }
    /* VFS'te rename yok: kaynaği kopyala ve sil */
    if (vfs_lookup(new_vfs) == NULL)
    {
        if (vfs_create(new_vfs, src->type) != GOROS_OK) return FALSE;
        vfs_node_t* dst = vfs_lookup(new_vfs);
        if (dst != NULL && src->size > 0 && src->data != NULL)
        {
            uint8_t* buf = (uint8_t*)kmalloc((size_t)src->size);
            if (buf != NULL)
            {
                if (vfs_read(src, buf, (size_t)src->size, 0) > 0)
                    vfs_write(dst, buf, (size_t)src->size, 0);
                kfree(buf);
            }
        }
        return vfs_remove(old_vfs) == GOROS_OK;
    }
    return FALSE;
}

static DWORD MSABI k32_GetFullPathNameW(PCWSTR lpFileName, DWORD nBufferLength,
                                        PWSTR lpBuffer, PWSTR* lpFilePart)
{
    if (lpFileName == NULL || lpBuffer == NULL) return 0;
    char utf8[320], vfs[300], winpath[320];
    w32_wide_to_utf8(lpFileName, utf8, sizeof(utf8));
    if (w32_vfs_path(utf8, vfs, sizeof(vfs)) == NULL) return 0;
    if (vfs[0] == '/' && vfs[1] && vfs[2] == '\0')
        snprintf(winpath, sizeof(winpath), "%c:\\", vfs[1]);
    else
        snprintf(winpath, sizeof(winpath), "%c:%s", vfs[1], vfs + 2);
    for (char* p = winpath; *p; p++) if (*p == '/') *p = '\\';
    DWORD need = (DWORD)(strlen(winpath) + 1);
    if (need > nBufferLength) return need;
    w32_utf8_to_wide(winpath, lpBuffer, nBufferLength);
    if (lpFilePart != NULL)
    {
        *lpFilePart = NULL;
        for (PWSTR p = lpBuffer; *p; p++) if (*p == L'\\') *lpFilePart = p + 1;
    }
    return need - 1;
}

static DWORD MSABI k32_GetTempPathW(DWORD nBufferLength, PWSTR lpBuffer)
{
    static const WCHAR tmp[] = u"C:\\Users\\GOROS\\AppData\\Local\\Temp\\";
    DWORD len = (DWORD)(w32_wide_len(tmp) + 1);
    if (nBufferLength < len) return len;
    memcpy(lpBuffer, tmp, len * sizeof(WCHAR));
    return len - 1;
}

static DWORD MSABI k32_GetModuleFileNameA(HMODULE hModule, PSTR lpFilename, DWORD nSize)
{
    if (lpFilename == NULL || nSize == 0) return 0;
    const char* name = "C:\\GorkNet\\GorkemNET.exe";
    win32_module_t* mod = NULL;
    if (hModule != NULL)
    {
        extern win32_module_t* pe64_find_module_by_base(uint64_t base);
        mod = pe64_find_module_by_base((uint64_t)(uintptr_t)hModule);
        if (mod != NULL) name = mod->path;
    }
    strncpy(lpFilename, name, nSize - 1);
    lpFilename[nSize - 1] = '\0';
    return (DWORD)strlen(lpFilename);
}

static DWORD MSABI k32_GetModuleFileNameW(HMODULE hModule, PWSTR lpFilename, DWORD nSize)
{
    char tmp[320];
    DWORD len = k32_GetModuleFileNameA(hModule, tmp, sizeof(tmp));
    if (len == 0) return 0;
    w32_utf8_to_wide(tmp, lpFilename, nSize);
    return (DWORD)w32_wide_len(lpFilename);
}

static HMODULE MSABI k32_GetModuleHandleA(PCSTR lpModuleName)
{
    if (lpModuleName == NULL)
        return (HMODULE)(uintptr_t)((w32_peb != NULL) ? w32_peb->ImageBaseAddress : 0);
    win32_module_t* mod = pe64_find_module(lpModuleName);
    if (mod != NULL) return (HMODULE)(uintptr_t)mod->base;
    if (win32_is_builtin_dll(lpModuleName))
        return (HMODULE)(uintptr_t)0x1001;
    return NULL;
}

static HMODULE MSABI k32_GetModuleHandleW(PCWSTR lpModuleName)
{
    if (lpModuleName == NULL) return k32_GetModuleHandleA(NULL);
    char name[128];
    w32_wide_to_utf8(lpModuleName, name, sizeof(name));
    return k32_GetModuleHandleA(name);
}

static BOOL MSABI k32_GetModuleHandleExA(DWORD dwFlags, PCSTR lpModuleName, HMODULE* phModule)
{
    if (phModule == NULL) return FALSE;
    *phModule = k32_GetModuleHandleA(lpModuleName);
    return *phModule != NULL;
}

static BOOL MSABI k32_GetModuleHandleExW(DWORD dwFlags, PCWSTR lpModuleName, HMODULE* phModule)
{
    if (phModule == NULL) return FALSE;
    *phModule = k32_GetModuleHandleW(lpModuleName);
    return *phModule != NULL;
}

static HMODULE MSABI k32_LoadLibraryA(PCSTR lpLibFileName)
{
    if (lpLibFileName == NULL) return NULL;
    if (win32_is_builtin_dll(lpLibFileName)) return (HMODULE)(uintptr_t)0x1001;

    char path[300];
    if (w32_vfs_path(lpLibFileName, path, sizeof(path)) == NULL) return NULL;

    win32_module_t* mod = NULL;
    if (pe64_find_module(lpLibFileName) != NULL ||
        pe64_load_module(path, 1, &mod) == GOROS_OK)
    {
        mod = pe64_find_module(lpLibFileName);
        if (mod != NULL) return (HMODULE)(uintptr_t)mod->base;
    }
    win32_set_last_error(ERROR_MOD_NOT_FOUND);
    return NULL;
}

static HMODULE MSABI k32_LoadLibraryW(PCWSTR lpLibFileName)
{
    if (lpLibFileName == NULL) return NULL;
    char name[300];
    w32_wide_to_utf8(lpLibFileName, name, sizeof(name));
    return k32_LoadLibraryA(name);
}

static HMODULE MSABI k32_LoadLibraryExA(PCSTR lpLibFileName, HANDLE hFile, DWORD dwFlags)
{ GOROS_UNUSED(hFile); GOROS_UNUSED(dwFlags); return k32_LoadLibraryA(lpLibFileName); }
static HMODULE MSABI k32_LoadLibraryExW(PCWSTR lpLibFileName, HANDLE hFile, DWORD dwFlags)
{ GOROS_UNUSED(hFile); GOROS_UNUSED(dwFlags); return k32_LoadLibraryW(lpLibFileName); }

static BOOL MSABI k32_FreeLibrary(HMODULE hLibModule)
{
    GOROS_UNUSED(hLibModule);
    return TRUE;
}

static void* MSABI k32_GetProcAddress(HMODULE hModule, PCSTR lpProcName)
{
    if (lpProcName == NULL) return NULL;
    uint64_t addr = 0;
    if ((uintptr_t)hModule >= 0x1000 && (uintptr_t)hModule <= 0x1010)
    {
        /* Yerlesik DLL tutamaci: butun shim tablolarinda ara */
        extern win32_export_t* win32_all_exports[];
        for (int i = 0; win32_all_exports[i] != NULL; i++)
        {
            addr = 0;
            for (int j = 0; win32_all_exports[i][j].name != NULL; j++)
                if (strcmp(win32_all_exports[i][j].name, lpProcName) == 0)
                { addr = win32_all_exports[i][j].addr; break; }
            if (addr != 0) return (void*)(uintptr_t)addr;
        }
    }
    else
    {
        extern win32_module_t* pe64_find_module_by_base(uint64_t base);
        win32_module_t* mod = pe64_find_module_by_base((uint64_t)(uintptr_t)hModule);
        if (mod != NULL)
            addr = pe64_get_proc(mod, lpProcName);
    }
    if (addr == 0) win32_set_last_error(ERROR_PROC_NOT_FOUND);
    return (void*)(uintptr_t)addr;
}

/* FindFirstFile / FindNextFile */
static HANDLE MSABI k32_FindFirstFileExW(PCWSTR lpFileName, int fInfoLevelId,
                                         WIN32_FIND_DATAW* lpFindFileData, int fSearchOp,
                                         void* lpSearchFilter, DWORD dwAdditionalFlags)
{
    GOROS_UNUSED(fInfoLevelId); GOROS_UNUSED(fSearchOp);
    GOROS_UNUSED(lpSearchFilter); GOROS_UNUSED(dwAdditionalFlags);
    if (lpFileName == NULL || lpFindFileData == NULL) return INVALID_HANDLE_VALUE;

    char utf8[320];
    w32_wide_to_utf8(lpFileName, utf8, sizeof(utf8));
    char* star = utf8;
    while (*star && *star != '*' && *star != '?') star++;
    if (*star == '\0') star = NULL;
    if (star != NULL) *star = '\0';
    char dir[300];
    size_t len = strlen(utf8);
    if (len > 0 && (utf8[len - 1] == '/' || utf8[len - 1] == '\\'))
        utf8[len - 1] = '\0';
    else if (star == NULL)
    {
        char* sl = NULL;
        for (char* p = utf8; *p; p++) if (*p == '/' || *p == '\\') sl = p;
        if (sl != NULL) *sl = '\0'; else utf8[0] = '\0';
    }
    if (w32_vfs_path(utf8, dir, sizeof(dir)) == NULL || dir[0] == '\0')
        strcpy(dir, "/C/GorkNet");
    vfs_node_t* parent = vfs_lookup(dir);
    if (parent == NULL || parent->type != VFS_TYPE_DIRECTORY)
    {
        win32_set_last_error(ERROR_FILE_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
    }

    vfs_node_t* list[VFS_MAX_CHILDREN];
    int count = vfs_list(dir, list, VFS_MAX_CHILDREN);
    if (count <= 0) { win32_set_last_error(ERROR_FILE_NOT_FOUND); return INVALID_HANDLE_VALUE; }

    int h = w32_alloc_handle(W32_HANDLE_FIND);
    if (h < 0) return INVALID_HANDLE_VALUE;
    w32_handles[h - 4].extra = 0;
    w32_handles[h - 4].node = parent;
    strncpy(w32_handles[h - 4].name, dir, sizeof(w32_handles[h - 4].name) - 1);

    memset(lpFindFileData, 0, sizeof(*lpFindFileData));
    vfs_node_t* first = list[0];
    lpFindFileData->dwFileAttributes = (first->type == VFS_TYPE_DIRECTORY) ?
                                       FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    lpFindFileData->nFileSizeLow = (DWORD)(first->size & 0xFFFFFFFFULL);
    lpFindFileData->nFileSizeHigh = (DWORD)(first->size >> 32);
    w32_utf8_to_wide(first->name, lpFindFileData->cFileName, MAX_PATH);
    return (HANDLE)(uintptr_t)h;
}

static BOOL MSABI k32_FindNextFileW(HANDLE hFindFile, WIN32_FIND_DATAW* lpFindFileData)
{
    win32_handle_t* e = w32_get_handle(hFindFile, W32_HANDLE_FIND);
    if (e == NULL || lpFindFileData == NULL) return FALSE;
    vfs_node_t* list[VFS_MAX_CHILDREN];
    int count = vfs_list(e->name[0] ? e->name : "/C/GorkNet",
                         list, VFS_MAX_CHILDREN);
    uint64_t idx = e->extra + 1;
    if (count <= 0 || idx >= (uint64_t)count)
    { win32_set_last_error(ERROR_NO_MORE_FILES); return FALSE; }
    e->extra = idx;
    vfs_node_t* n = list[idx];
    memset(lpFindFileData, 0, sizeof(*lpFindFileData));
    lpFindFileData->dwFileAttributes = (n->type == VFS_TYPE_DIRECTORY) ?
                                       FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    lpFindFileData->nFileSizeLow = (DWORD)(n->size & 0xFFFFFFFFULL);
    lpFindFileData->nFileSizeHigh = (DWORD)(n->size >> 32);
    w32_utf8_to_wide(n->name, lpFindFileData->cFileName, MAX_PATH);
    return TRUE;
}

static BOOL MSABI k32_FindClose(HANDLE hFindFile) { return k32_CloseHandle(hFindFile); }

/* ==================== Sistem / Dil / Zaman ==================== */

static PSTR MSABI k32_GetCommandLineA(void) { return w32_cmdline_a; }
static PWSTR MSABI k32_GetCommandLineW(void) { return w32_cmdline_w; }

static DWORD MSABI k32_GetEnvironmentVariableW(PCWSTR lpName, PWSTR lpBuffer, DWORD nSize)
{
    if (lpName == NULL) return 0;
    char value[256] = "";
    char k[64];
    w32_wide_to_utf8(lpName, k, sizeof(k));

    if (w32_wieq(k, "LOCALAPPDATA") || w32_wieq(k, "APPDATA"))
        strcpy(value, "C:\\Users\\GOROS\\AppData\\Local");
    else if (w32_wieq(k, "TEMP") || w32_wieq(k, "TMP"))
        strcpy(value, "C:\\Users\\GOROS\\AppData\\Local\\Temp");
    else if (w32_wieq(k, "USERPROFILE"))
        strcpy(value, "C:\\Users\\GOROS");
    else if (w32_wieq(k, "WINDIR") || w32_wieq(k, "SystemRoot"))
        strcpy(value, "C:\\Windows");
    else if (w32_wieq(k, "PATH"))
        strcpy(value, "C:\\GorkNet;C:\\Windows\\System32;C:\\Windows");
    else if (w32_wieq(k, "COMPUTERNAME"))
        strcpy(value, "GOROS");
    else if (w32_wieq(k, "USERNAME"))
        strcpy(value, "GOROS");
    else if (w32_wieq(k, "NUMBER_OF_PROCESSORS"))
        strcpy(value, "1");
    else if (w32_wieq(k, "PROCESSOR_ARCHITECTURE"))
        strcpy(value, "AMD64");
    else
    { win32_set_last_error(ERROR_FILE_NOT_FOUND); return 0; }

    DWORD need = (DWORD)(strlen(value) + 1);
    if (nSize == 0) return need;
    if (nSize < need) { win32_set_last_error(ERROR_INSUFFICIENT_BUFFER); return need; }
    w32_utf8_to_wide(value, lpBuffer, nSize);
    return need - 1;
}

static DWORD MSABI k32_GetEnvironmentVariableA(PCSTR lpName, PSTR lpBuffer, DWORD nSize)
{
    if (lpName == NULL) return 0;
    WCHAR wide[64], out[256];
    w32_utf8_to_wide(lpName, wide, 64);
    DWORD r = k32_GetEnvironmentVariableW(wide, out, 256);
    if (r == 0 || nSize == 0) return r;
    return (DWORD)w32_wide_to_utf8(out, lpBuffer, nSize);
}

static PWSTR MSABI k32_GetEnvironmentStringsW(void)
{
    static const WCHAR env[] =
        u"LOCALAPPDATA=C:\\Users\\GOROS\\AppData\\Local\0"
        u"TEMP=C:\\Users\\GOROS\\AppData\\Local\\Temp\0"
        u"USERPROFILE=C:\\Users\\GOROS\0"
        u"WINDIR=C:\\Windows\0"
        u"PATH=C:\\GorkNet;C:\\Windows\0\0";
    return (PWSTR)env;
}

static BOOL MSABI k32_FreeEnvironmentStringsW(PWSTR p) { GOROS_UNUSED(p); return TRUE; }

static BOOL MSABI k32_GetStartupInfoW(STARTUPINFOW* lpStartupInfo)
{
    if (lpStartupInfo == NULL) return FALSE;
    memset(lpStartupInfo, 0, sizeof(*lpStartupInfo));
    lpStartupInfo->cb = sizeof(*lpStartupInfo);
    lpStartupInfo->hStdInput  = (HANDLE)(uintptr_t)1;
    lpStartupInfo->hStdOutput = (HANDLE)(uintptr_t)2;
    lpStartupInfo->hStdError  = (HANDLE)(uintptr_t)3;
    lpStartupInfo->wShowWindow = 1;
    return TRUE;
}

static BOOL MSABI k32_GetStartupInfoA(STARTUPINFOA* lpStartupInfo)
{
    if (lpStartupInfo == NULL) return FALSE;
    memset(lpStartupInfo, 0, sizeof(*lpStartupInfo));
    lpStartupInfo->cb = sizeof(*lpStartupInfo);
    lpStartupInfo->hStdInput  = (HANDLE)(uintptr_t)1;
    lpStartupInfo->hStdOutput = (HANDLE)(uintptr_t)2;
    lpStartupInfo->hStdError  = (HANDLE)(uintptr_t)3;
    lpStartupInfo->wShowWindow = 1;
    return TRUE;
}

static void MSABI k32_GetSystemInfo(SYSTEM_INFO* lpSystemInfo)
{
    if (lpSystemInfo == NULL) return;
    memset(lpSystemInfo, 0, sizeof(*lpSystemInfo));
    lpSystemInfo->wProcessorArchitecture = 9; /* PROCESSOR_ARCHITECTURE_AMD64 */
    lpSystemInfo->dwPageSize = PAGE_SIZE;
    lpSystemInfo->lpMinimumApplicationAddress = (LPVOID)USER_VIRT_BASE;
    lpSystemInfo->lpMaximumApplicationAddress = (LPVOID)USER_STACK_TOP;
    lpSystemInfo->dwActiveProcessorMask = 1;
    lpSystemInfo->dwNumberOfProcessors = 1;
    lpSystemInfo->dwProcessorType = 8664;
    lpSystemInfo->dwAllocationGranularity = 65536;
}

static DWORD MSABI k32_GetTickCount(void) { return (DWORD)w32_ticks_ms(); }
static ULONGLONG MSABI k32_GetTickCount64(void) { return w32_ticks_ms(); }

static BOOL MSABI k32_QueryPerformanceCounter(int64_t* lpPerformanceCount)
{
    if (lpPerformanceCount != NULL) *lpPerformanceCount = (int64_t)(w32_ticks_ms() * 1000ULL);
    return TRUE;
}
static BOOL MSABI k32_QueryPerformanceFrequency(int64_t* lpFrequency)
{
    if (lpFrequency != NULL) *lpFrequency = 1000000LL;
    return TRUE;
}

static void MSABI k32_GetSystemTimeAsFileTime(FILETIME* lpSystemTimeAsFileTime)
{
    uint16_t y, mo, d, h, mi, s;
    w32_date_time(&y, &mo, &d, &h, &mi, &s);
    uint64_t days = 0;
    for (uint16_t yy = 1970; yy < y; yy++)
        days += ((yy % 4 == 0 && (yy % 100 != 0 || yy % 400 == 0)) ? 366 : 365);
    static const uint16_t mdays[12] = {31,28,31,30,31,30,31,31,30,31,30,31};
    for (uint16_t mm = 1; mm < mo; mm++)
        days += mdays[mm - 1] + ((mm == 2 && (y % 4 == 0 && (y % 100 != 0 || y % 400 == 0))) ? 1 : 0);
    uint64_t ft = (days * 86400ULL + h * 3600ULL + mi * 60ULL + s + 11644473600ULL) * 10000000ULL;
    if (lpSystemTimeAsFileTime != NULL)
    {
        lpSystemTimeAsFileTime->LowPart = (DWORD)(ft & 0xFFFFFFFFULL);
        lpSystemTimeAsFileTime->HighPart = (LONG)(ft >> 32);
    }
}

static BOOL MSABI k32_GetSystemTimeAdjustment(DWORD* lpTimeAdjustment, DWORD* lpTimeIncrement,
                                              BOOL* lpTimeAdjustmentDisabled)
{
    if (lpTimeAdjustment) *lpTimeAdjustment = 15625;
    if (lpTimeIncrement) *lpTimeIncrement = 15625;
    if (lpTimeAdjustmentDisabled) *lpTimeAdjustmentDisabled = TRUE;
    return TRUE;
}

static DWORD MSABI k32_GetTimeZoneInformation(void* lpTimeZoneInformation)
{
    if (lpTimeZoneInformation != NULL)
        memset(lpTimeZoneInformation, 0, 172);
    return 0; /* TIME_ZONE_ID_UNKNOWN */
}
static DWORD MSABI k32_GetDynamicTimeZoneInformation(void* lpTimeZoneInformation)
{ return k32_GetTimeZoneInformation(lpTimeZoneInformation); }
static BOOL MSABI k32_SetSystemTime(const void* lpSystemTime) { GOROS_UNUSED(lpSystemTime); return FALSE; }
static BOOL MSABI k32_FileTimeToSystemTime(const FILETIME* ft, void* lpSystemTime)
{
    if (ft == NULL || lpSystemTime == NULL) return FALSE;
    uint64_t t = ((uint64_t)(uint32_t)ft->HighPart << 32) | ft->LowPart;
    uint64_t sec = t / 10000000ULL - 11644473600ULL;
    uint16_t* p = (uint16_t*)lpSystemTime;
    p[0] = (uint16_t)(sec % 60); sec /= 60;
    p[1] = (uint16_t)(sec % 60); sec /= 60;
    p[2] = (uint16_t)(sec % 24); sec /= 24;
    p[4] = (uint16_t)(1970 + sec / 365);
    p[5] = 1; p[6] = 0; p[3] = 0;
    return TRUE;
}
static UINT MSABI k32_GetGeoInfoW(void* p1, void* p2, void* p3, void* p4, void* p5)
{ GOROS_UNUSED(p1); GOROS_UNUSED(p2); GOROS_UNUSED(p3); GOROS_UNUSED(p4); GOROS_UNUSED(p5); return 0; }
static int MSABI k32_GetUserGeoID(void) { return 0; }
static BOOL MSABI k32_GetDiskFreeSpaceExW(PCWSTR lpDirectoryName, int64_t* lpFreeBytesAvailable,
                                          int64_t* lpTotalNumberOfBytes, int64_t* lpTotalNumberOfFreeBytes)
{
    GOROS_UNUSED(lpDirectoryName);
    if (lpFreeBytesAvailable) *lpFreeBytesAvailable = 64ULL * 1024ULL * 1024ULL;
    if (lpTotalNumberOfBytes) *lpTotalNumberOfBytes = 128ULL * 1024ULL * 1024ULL;
    if (lpTotalNumberOfFreeBytes) *lpTotalNumberOfFreeBytes = 64ULL * 1024ULL * 1024ULL;
    return TRUE;
}
static BOOL MSABI k32_GetProcessAffinityMask(HANDLE hProcess, uint64_t* lpProcessAffinityMask,
                                             uint64_t* lpSystemAffinityMask)
{
    GOROS_UNUSED(hProcess);
    if (lpProcessAffinityMask) *lpProcessAffinityMask = 1;
    if (lpSystemAffinityMask) *lpSystemAffinityMask = 1;
    return TRUE;
}
static BOOL MSABI k32_SetProcessAffinityMask(HANDLE hProcess, uint64_t dwProcessAffinityMask)
{ GOROS_UNUSED(hProcess); GOROS_UNUSED(dwProcessAffinityMask); return TRUE; }

static UINT MSABI k32_GetACP(void) { return 1252; }
static UINT MSABI k32_GetOEMCP(void) { return 437; }
static UINT MSABI k32_GetConsoleOutputCP(void) { return 65001; }
static BOOL MSABI k32_GetCPInfo(UINT codePage, void* lpCPInfo)
{ GOROS_UNUSED(codePage); if (lpCPInfo) memset(lpCPInfo, 0, 20); return TRUE; }
static BOOL MSABI k32_IsValidCodePage(UINT codePage)
{ return codePage == 1252 || codePage == 65001 || codePage == 437 || codePage == 1200; }
static BOOL MSABI k32_GetStringTypeW(UINT uType, PCWSTR lpString, int cchString, WORD* lpType)
{
    GOROS_UNUSED(uType); GOROS_UNUSED(cchString);
    if (lpType != NULL && lpString != NULL) { lpType[0] = (lpString[0] >= L'A' && lpString[0] <= L'Z') ? 2 : 1; }
    return TRUE;
}

static int MSABI k32_MultiByteToWideChar(UINT CodePage, DWORD dwFlags,
                                         const char* lpMultiByteStr, int cbMultiByte,
                                         WCHAR* lpWideCharStr, int cchWideChar)
{
    GOROS_UNUSED(CodePage); GOROS_UNUSED(dwFlags);
    if (lpMultiByteStr == NULL) return 0;
    size_t chars = (cbMultiByte < 0) ? strlen(lpMultiByteStr) : (size_t)cbMultiByte;
    if (cchWideChar == 0) return (int)chars;
    if (lpWideCharStr == NULL || cchWideChar < 0) return 0;
    size_t n = 0;
    while (n < chars && n + 1 < (size_t)cchWideChar && lpMultiByteStr[n] != 0)
    {
        lpWideCharStr[n] = (WCHAR)(uint8_t)lpMultiByteStr[n];
        n++;
    }
    lpWideCharStr[n] = 0;
    return (int)n;
}

static int MSABI k32_WideCharToMultiByte(UINT CodePage, DWORD dwFlags,
                                         const WCHAR* lpWideCharStr, int cchWideChar,
                                         char* lpMultiByteStr, int cbMultiByte,
                                         const char* lpDefaultChar, BOOL* lpUsedDefaultChar)
{
    GOROS_UNUSED(CodePage); GOROS_UNUSED(dwFlags); GOROS_UNUSED(lpDefaultChar);
    if (lpUsedDefaultChar != NULL) *lpUsedDefaultChar = FALSE;
    if (lpWideCharStr == NULL) return 0;
    size_t chars = (cchWideChar < 0) ? w32_wide_len(lpWideCharStr) : (size_t)cchWideChar;
    if (cbMultiByte == 0) return (int)chars;
    if (lpMultiByteStr == NULL || cbMultiByte < 0) return 0;
    size_t out = 0;
    for (size_t i = 0; i < chars && out + 4 < (size_t)cbMultiByte && lpWideCharStr[i] != 0; i++)
    {
        uint32_t c = lpWideCharStr[i];
        if (c < 0x80) lpMultiByteStr[out++] = (char)c;
        else if (c < 0x800)
        { lpMultiByteStr[out++] = (char)(0xC0 | (c >> 6)); lpMultiByteStr[out++] = (char)(0x80 | (c & 0x3F)); }
        else
        { lpMultiByteStr[out++] = (char)(0xE0 | (c >> 12)); lpMultiByteStr[out++] = (char)(0x80 | ((c >> 6) & 0x3F)); lpMultiByteStr[out++] = (char)(0x80 | (c & 0x3F)); }
    }
    lpMultiByteStr[out] = '\0';
    return (int)out;
}

static int MSABI k32_LCMapStringW(UINT Locale, DWORD dwFlags, const WCHAR* lpSrcStr, int cchSrc,
                                  WCHAR* lpDestStr, int cchDest)
{
    GOROS_UNUSED(Locale); GOROS_UNUSED(dwFlags);
    if (lpDestStr != NULL && cchDest > 0)
    {
        int n = (cchSrc < 0) ? (int)w32_wide_len(lpSrcStr) : cchSrc;
        if (n >= cchDest) n = cchDest - 1;
        for (int i = 0; i < n; i++)
        {
            WCHAR c = lpSrcStr[i];
            lpDestStr[i] = (c >= L'A' && c <= L'Z') ? (WCHAR)(c - L'A' + L'a') : c;
        }
        lpDestStr[n] = 0;
        return n;
    }
    return (cchSrc < 0) ? (int)w32_wide_len(lpSrcStr) : cchSrc;
}
static int MSABI k32_LCMapStringEx(const WCHAR* lpLocaleName, DWORD dwFlags,
                                   const WCHAR* lpSrcStr, int cchSrc, WCHAR* lpDestStr,
                                   int cchDest, void* lpVersionInformation, void* lpReserved,
                                   uintptr_t sortHandle)
{
    GOROS_UNUSED(lpLocaleName); GOROS_UNUSED(lpVersionInformation);
    GOROS_UNUSED(lpReserved); GOROS_UNUSED(sortHandle);
    return k32_LCMapStringW(0, dwFlags, lpSrcStr, cchSrc, lpDestStr, cchDest);
}

static DWORD MSABI k32_FormatMessageA(DWORD dwFlags, const void* lpSource, DWORD dwMessageId,
                                      DWORD dwLanguageId, PSTR lpBuffer, DWORD nSize, void* Arguments)
{
    GOROS_UNUSED(dwFlags); GOROS_UNUSED(lpSource); GOROS_UNUSED(dwLanguageId); GOROS_UNUSED(Arguments);
    if (lpBuffer == NULL || nSize == 0) return 0;
    int r = snprintf(lpBuffer, nSize, "Windows error %lu", (unsigned long)dwMessageId);
    return (r > 0) ? (DWORD)r : 0;
}

static BOOL MSABI k32_GetConsoleMode(HANDLE hConsoleHandle, DWORD* lpMode)
{ GOROS_UNUSED(hConsoleHandle); if (lpMode) *lpMode = 0x0007; return TRUE; }
static BOOL MSABI k32_SetConsoleMode(HANDLE hConsoleHandle, DWORD dwMode)
{ GOROS_UNUSED(hConsoleHandle); GOROS_UNUSED(dwMode); return TRUE; }
static HANDLE MSABI k32_OpenProcess(DWORD dwDesiredAccess, BOOL bInheritHandle, DWORD dwProcessId)
{ GOROS_UNUSED(dwDesiredAccess); GOROS_UNUSED(bInheritHandle); GOROS_UNUSED(dwProcessId); return (HANDLE)(uintptr_t)1; }

static DWORD MSABI k32_UnhandledExceptionFilter(void* lpExceptionPointers)
{
    GOROS_UNUSED(lpExceptionPointers);
    return 1; /* EXCEPTION_CONTINUE_SEARCH */
}
static void* MSABI k32_SetUnhandledExceptionFilter(void* lpTopLevelExceptionFilter)
{ GOROS_UNUSED(lpTopLevelExceptionFilter); return NULL; }
static void MSABI k32_RaiseException(DWORD dwExceptionCode, DWORD dwExceptionFlags,
                                     DWORD nNumberOfArguments, const uint64_t* lpArguments)
{
    GOROS_UNUSED(dwExceptionCode); GOROS_UNUSED(dwExceptionFlags);
    GOROS_UNUSED(nNumberOfArguments); GOROS_UNUSED(lpArguments);
}
static void MSABI k32_OutputDebugStringA(PCSTR lpOutputString)
{ if (lpOutputString != NULL) log_info("Win32 OutputDebugString: %s", lpOutputString); }
static void MSABI k32_OutputDebugStringW(PCWSTR lpOutputString)
{
    char tmp[256];
    if (lpOutputString != NULL) { w32_wide_to_utf8(lpOutputString, tmp, sizeof(tmp)); log_info("Win32 OutputDebugString: %s", tmp); }
}
static void MSABI k32_Sleep(DWORD dwMilliseconds) { thread_sleep(dwMilliseconds); }

/* SEH / Unwind yardimcilari (libgcc_s_seh / WebView2Loader) */
static void MSABI k32_RtlCaptureContext(void* ContextRecord)
{ if (ContextRecord != NULL) memset(ContextRecord, 0, 1232); }
static uint64_t MSABI k32_RtlLookupFunctionEntry(uint64_t ControlPc, uint64_t* ImageBase,
                                                  void* HistoryTable)
{
    GOROS_UNUSED(ControlPc);
    if (ImageBase != NULL) *ImageBase = 0;
    GOROS_UNUSED(HistoryTable);
    return 0;
}
static void* MSABI k32_RtlPcToFileHeader(void* PcValue, uint64_t* PcValueBase)
{ if (PcValueBase != NULL) *PcValueBase = 0; return NULL; }
static void MSABI k32_RtlUnwindEx(void* TargetFrame, void* TargetIp, void* ExceptionRecord,
                                  void* ReturnValue, void* OriginalContext, void* HistoryTable)
{
    GOROS_UNUSED(TargetFrame); GOROS_UNUSED(TargetIp); GOROS_UNUSED(ExceptionRecord);
    GOROS_UNUSED(ReturnValue); GOROS_UNUSED(OriginalContext); GOROS_UNUSED(HistoryTable);
}
static uint64_t MSABI k32_RtlVirtualUnwind(uint32_t HandlerType, uint64_t ImageBase,
                                            uint64_t ControlPc, void* FunctionEntry,
                                            void* ContextRecord, void** HandlerData,
                                            uint64_t* EstablisherFrame, void* ContextPointers)
{
    GOROS_UNUSED(HandlerType); GOROS_UNUSED(ImageBase); GOROS_UNUSED(ControlPc);
    GOROS_UNUSED(FunctionEntry); GOROS_UNUSED(HandlerData);
    if (EstablisherFrame != NULL) *EstablisherFrame = 0;
    GOROS_UNUSED(ContextPointers);
    return 0;
}

/* ==================== kernel32.dll Export Tablosu ==================== */

/* FAT-backed VFS currently has no hard-link primitive. Fail cleanly instead
 * of leaving this common MinGW runtime import unresolved. */
static BOOL MSABI k32_CreateHardLinkW(PCWSTR new_name, PCWSTR existing_name, void* security)
{
    GOROS_UNUSED(new_name); GOROS_UNUSED(existing_name); GOROS_UNUSED(security);
    win32_set_last_error(120U); /* ERROR_CALL_NOT_IMPLEMENTED */
    return FALSE;
}

static BOOL MSABI k32_IsDBCSLeadByte(BYTE TestChar)
{
    GOROS_UNUSED(TestChar);
    return FALSE;
}

const win32_export_t win32_kernel32_exports[] = {
    { "ExitProcess",                  (uint64_t)(uintptr_t)k32_ExitProcess },
    { "IsDBCSLeadByte",               (uint64_t)(uintptr_t)k32_IsDBCSLeadByte },
    { "CreateHardLinkW",              (uint64_t)(uintptr_t)k32_CreateHardLinkW },
    { "ExitThread",                   (uint64_t)(uintptr_t)k32_ExitThread },
    { "CreateThread",                 (uint64_t)(uintptr_t)k32_CreateThread },
    { "CreateRemoteThread",           (uint64_t)(uintptr_t)k32_CreateRemoteThread },
    { "_beginthreadex",               (uint64_t)(uintptr_t)k32__beginthreadex },
    { "_endthreadex",                 (uint64_t)(uintptr_t)k32__endthreadex },
    { "TerminateProcess",             (uint64_t)(uintptr_t)k32_TerminateProcess },
    { "GetCurrentProcess",            (uint64_t)(uintptr_t)k32_GetCurrentProcess },
    { "GetCurrentThread",             (uint64_t)(uintptr_t)k32_GetCurrentThread },
    { "GetCurrentProcessId",          (uint64_t)(uintptr_t)k32_GetCurrentProcessId },
    { "GetCurrentThreadId",           (uint64_t)(uintptr_t)k32_GetCurrentThreadId },
    { "SuspendThread",                (uint64_t)(uintptr_t)k32_SuspendThread },
    { "ResumeThread",                 (uint64_t)(uintptr_t)k32_ResumeThread },
    { "GetThreadPriority",            (uint64_t)(uintptr_t)k32_GetThreadPriority },
    { "SetThreadPriority",            (uint64_t)(uintptr_t)k32_SetThreadPriority },
    { "GetThreadContext",             (uint64_t)(uintptr_t)k32_GetThreadContext },
    { "SetThreadContext",             (uint64_t)(uintptr_t)k32_SetThreadContext },
    { "GetProcessTimes",              (uint64_t)(uintptr_t)k32_GetProcessTimes },
    { "GetThreadTimes",               (uint64_t)(uintptr_t)k32_GetThreadTimes },
    { "CloseHandle",                  (uint64_t)(uintptr_t)k32_CloseHandle },
    { "DuplicateHandle",              (uint64_t)(uintptr_t)k32_DuplicateHandle },
    { "CreateEventA",                 (uint64_t)(uintptr_t)k32_CreateEventA },
    { "CreateEventW",                 (uint64_t)(uintptr_t)k32_CreateEventW },
    { "OpenEventW",                   (uint64_t)(uintptr_t)k32_OpenEventW },
    { "SetEvent",                     (uint64_t)(uintptr_t)k32_SetEvent },
    { "ResetEvent",                   (uint64_t)(uintptr_t)k32_ResetEvent },
    { "CreateSemaphoreA",             (uint64_t)(uintptr_t)k32_CreateSemaphoreA },
    { "CreateSemaphoreW",             (uint64_t)(uintptr_t)k32_CreateSemaphoreA },
    { "ReleaseSemaphore",             (uint64_t)(uintptr_t)k32_ReleaseSemaphore },
    { "WaitForSingleObject",          (uint64_t)(uintptr_t)k32_WaitForSingleObject },
    { "WaitForMultipleObjects",       (uint64_t)(uintptr_t)k32_WaitForMultipleObjects },
    { "SleepConditionVariableSRW",    (uint64_t)(uintptr_t)k32_SleepConditionVariableSRW },
    { "WakeAllConditionVariable",     (uint64_t)(uintptr_t)k32_WakeAllConditionVariable },
    { "WakeConditionVariable",        (uint64_t)(uintptr_t)k32_WakeConditionVariable },
    { "InitializeCriticalSection",    (uint64_t)(uintptr_t)k32_InitializeCriticalSection },
    { "InitializeCriticalSectionEx",  (uint64_t)(uintptr_t)k32_InitializeCriticalSectionEx },
    { "InitializeCriticalSectionAndSpinCount", (uint64_t)(uintptr_t)k32_InitializeCriticalSectionAndSpinCount },
    { "EnterCriticalSection",         (uint64_t)(uintptr_t)k32_EnterCriticalSection },
    { "TryEnterCriticalSection",      (uint64_t)(uintptr_t)k32_TryEnterCriticalSection },
    { "LeaveCriticalSection",         (uint64_t)(uintptr_t)k32_LeaveCriticalSection },
    { "DeleteCriticalSection",        (uint64_t)(uintptr_t)k32_DeleteCriticalSection },
    { "AcquireSRWLockExclusive",      (uint64_t)(uintptr_t)k32_AcquireSRWLockExclusive },
    { "AcquireSRWLockShared",         (uint64_t)(uintptr_t)k32_AcquireSRWLockShared },
    { "ReleaseSRWLockExclusive",      (uint64_t)(uintptr_t)k32_ReleaseSRWLockExclusive },
    { "ReleaseSRWLockShared",         (uint64_t)(uintptr_t)k32_ReleaseSRWLockShared },
    { "InitializeSListHead",          (uint64_t)(uintptr_t)k32_InitializeSListHead },
    { "InterlockedFlushSList",        (uint64_t)(uintptr_t)k32_InterlockedFlushSList },
    { "EncodePointer",                (uint64_t)(uintptr_t)k32_EncodePointer },
    { "DecodePointer",                (uint64_t)(uintptr_t)k32_DecodePointer },
    { "IsDebuggerPresent",            (uint64_t)(uintptr_t)k32_IsDebuggerPresent },
    { "IsProcessorFeaturePresent",    (uint64_t)(uintptr_t)k32_IsProcessorFeaturePresent },
    { "TlsAlloc",                     (uint64_t)(uintptr_t)k32_TlsAlloc },
    { "TlsFree",                      (uint64_t)(uintptr_t)k32_TlsFree },
    { "TlsGetValue",                  (uint64_t)(uintptr_t)k32_TlsGetValue },
    { "TlsSetValue",                  (uint64_t)(uintptr_t)k32_TlsSetValue },
    { "FlsAlloc",                     (uint64_t)(uintptr_t)k32_FlsAlloc },
    { "FlsFree",                      (uint64_t)(uintptr_t)k32_FlsFree },
    { "FlsGetValue",                  (uint64_t)(uintptr_t)k32_FlsGetValue },
    { "FlsSetValue",                  (uint64_t)(uintptr_t)k32_FlsSetValue },
    { "VirtualAlloc",                 (uint64_t)(uintptr_t)k32_VirtualAlloc },
    { "VirtualAllocEx",               (uint64_t)(uintptr_t)k32_VirtualAllocEx },
    { "VirtualFree",                  (uint64_t)(uintptr_t)k32_VirtualFree },
    { "VirtualFreeEx",                (uint64_t)(uintptr_t)k32_VirtualFree },
    { "VirtualProtect",               (uint64_t)(uintptr_t)k32_VirtualProtect },
    { "VirtualQuery",                 (uint64_t)(uintptr_t)k32_VirtualQuery },
    { "GetProcessHeap",               (uint64_t)(uintptr_t)k32_GetProcessHeap },
    { "HeapCreate",                   (uint64_t)(uintptr_t)k32_HeapCreate },
    { "HeapDestroy",                  (uint64_t)(uintptr_t)k32_HeapDestroy },
    { "HeapAlloc",                    (uint64_t)(uintptr_t)k32_HeapAlloc },
    { "HeapFree",                     (uint64_t)(uintptr_t)k32_HeapFree },
    { "HeapReAlloc",                  (uint64_t)(uintptr_t)k32_HeapReAlloc },
    { "HeapSize",                     (uint64_t)(uintptr_t)k32_HeapSize },
    { "LocalAlloc",                   (uint64_t)(uintptr_t)k32_LocalAlloc },
    { "LocalReAlloc",                 (uint64_t)(uintptr_t)k32_LocalReAlloc },
    { "LocalSize",                    (uint64_t)(uintptr_t)k32_LocalSize },
    { "LocalFree",                    (uint64_t)(uintptr_t)k32_LocalFree },
    { "GlobalAlloc",                  (uint64_t)(uintptr_t)k32_GlobalAlloc },
    { "GlobalFree",                   (uint64_t)(uintptr_t)k32_GlobalFree },
    { "GetStdHandle",                 (uint64_t)(uintptr_t)k32_GetStdHandle },
    { "SetStdHandle",                 (uint64_t)(uintptr_t)k32_SetStdHandle },
    { "CreateFileA",                  (uint64_t)(uintptr_t)k32_CreateFileA },
    { "CreateFileW",                  (uint64_t)(uintptr_t)k32_CreateFileW },
    { "ReadFile",                     (uint64_t)(uintptr_t)k32_ReadFile },
    { "WriteFile",                    (uint64_t)(uintptr_t)k32_WriteFile },
    { "WriteConsoleA",                (uint64_t)(uintptr_t)k32_WriteConsoleA },
    { "WriteConsoleW",                (uint64_t)(uintptr_t)k32_WriteConsoleW },
    { "SetFilePointer",               (uint64_t)(uintptr_t)k32_SetFilePointer },
    { "SetFilePointerEx",             (uint64_t)(uintptr_t)k32_SetFilePointerEx },
    { "GetFileSize",                  (uint64_t)(uintptr_t)k32_GetFileSize },
    { "GetFileSizeEx",                (uint64_t)(uintptr_t)k32_GetFileSizeEx },
    { "GetFileType",                  (uint64_t)(uintptr_t)k32_GetFileType },
    { "FlushFileBuffers",             (uint64_t)(uintptr_t)k32_FlushFileBuffers },
    { "GetFileInformationByHandle",   (uint64_t)(uintptr_t)k32_GetFileInformationByHandle },
    { "GetFileAttributesA",           (uint64_t)(uintptr_t)k32_GetFileAttributesA },
    { "GetFileAttributesW",           (uint64_t)(uintptr_t)k32_GetFileAttributesW },
    { "DeleteFileA",                  (uint64_t)(uintptr_t)k32_DeleteFileW },
    { "DeleteFileW",                  (uint64_t)(uintptr_t)k32_DeleteFileW },
    { "RemoveDirectoryW",             (uint64_t)(uintptr_t)k32_RemoveDirectoryW },
    { "CreateDirectoryW",             (uint64_t)(uintptr_t)k32_CreateDirectoryW },
    { "MoveFileExW",                  (uint64_t)(uintptr_t)k32_MoveFileExW },
    { "GetFullPathNameW",             (uint64_t)(uintptr_t)k32_GetFullPathNameW },
    { "GetTempPathW",                 (uint64_t)(uintptr_t)k32_GetTempPathW },
    { "GetModuleFileNameA",           (uint64_t)(uintptr_t)k32_GetModuleFileNameA },
    { "GetModuleFileNameW",           (uint64_t)(uintptr_t)k32_GetModuleFileNameW },
    { "GetModuleHandleA",             (uint64_t)(uintptr_t)k32_GetModuleHandleA },
    { "GetModuleHandleW",             (uint64_t)(uintptr_t)k32_GetModuleHandleW },
    { "GetModuleHandleExA",           (uint64_t)(uintptr_t)k32_GetModuleHandleExA },
    { "GetModuleHandleExW",           (uint64_t)(uintptr_t)k32_GetModuleHandleExW },
    { "LoadLibraryA",                 (uint64_t)(uintptr_t)k32_LoadLibraryA },
    { "LoadLibraryW",                 (uint64_t)(uintptr_t)k32_LoadLibraryW },
    { "LoadLibraryExA",               (uint64_t)(uintptr_t)k32_LoadLibraryExA },
    { "LoadLibraryExW",               (uint64_t)(uintptr_t)k32_LoadLibraryExW },
    { "FreeLibrary",                  (uint64_t)(uintptr_t)k32_FreeLibrary },
    { "GetProcAddress",               (uint64_t)(uintptr_t)k32_GetProcAddress },
    { "FindFirstFileExW",             (uint64_t)(uintptr_t)k32_FindFirstFileExW },
    { "FindFirstFileW",               (uint64_t)(uintptr_t)k32_FindFirstFileExW },
    { "FindNextFileW",                (uint64_t)(uintptr_t)k32_FindNextFileW },
    { "FindClose",                    (uint64_t)(uintptr_t)k32_FindClose },
    { "GetCommandLineA",              (uint64_t)(uintptr_t)k32_GetCommandLineA },
    { "GetCommandLineW",              (uint64_t)(uintptr_t)k32_GetCommandLineW },
    { "GetEnvironmentVariableA",      (uint64_t)(uintptr_t)k32_GetEnvironmentVariableA },
    { "GetEnvironmentVariableW",      (uint64_t)(uintptr_t)k32_GetEnvironmentVariableW },
    { "GetEnvironmentStringsW",       (uint64_t)(uintptr_t)k32_GetEnvironmentStringsW },
    { "FreeEnvironmentStringsW",      (uint64_t)(uintptr_t)k32_FreeEnvironmentStringsW },
    { "GetStartupInfoA",              (uint64_t)(uintptr_t)k32_GetStartupInfoA },
    { "GetStartupInfoW",              (uint64_t)(uintptr_t)k32_GetStartupInfoW },
    { "GetSystemInfo",                (uint64_t)(uintptr_t)k32_GetSystemInfo },
    { "GetTickCount",                 (uint64_t)(uintptr_t)k32_GetTickCount },
    { "GetTickCount64",               (uint64_t)(uintptr_t)k32_GetTickCount64 },
    { "QueryPerformanceCounter",      (uint64_t)(uintptr_t)k32_QueryPerformanceCounter },
    { "QueryPerformanceFrequency",    (uint64_t)(uintptr_t)k32_QueryPerformanceFrequency },
    { "GetSystemTimeAsFileTime",      (uint64_t)(uintptr_t)k32_GetSystemTimeAsFileTime },
    { "GetSystemTimeAdjustment",      (uint64_t)(uintptr_t)k32_GetSystemTimeAdjustment },
    { "GetTimeZoneInformation",       (uint64_t)(uintptr_t)k32_GetTimeZoneInformation },
    { "GetDynamicTimeZoneInformation",(uint64_t)(uintptr_t)k32_GetDynamicTimeZoneInformation },
    { "SetSystemTime",                (uint64_t)(uintptr_t)k32_SetSystemTime },
    { "FileTimeToSystemTime",         (uint64_t)(uintptr_t)k32_FileTimeToSystemTime },
    { "GetGeoInfoW",                  (uint64_t)(uintptr_t)k32_GetGeoInfoW },
    { "GetUserGeoID",                 (uint64_t)(uintptr_t)k32_GetUserGeoID },
    { "GetDiskFreeSpaceExW",          (uint64_t)(uintptr_t)k32_GetDiskFreeSpaceExW },
    { "GetProcessAffinityMask",       (uint64_t)(uintptr_t)k32_GetProcessAffinityMask },
    { "SetProcessAffinityMask",       (uint64_t)(uintptr_t)k32_SetProcessAffinityMask },
    { "GetLastError",                 (uint64_t)(uintptr_t)win32_get_last_error },
    { "SetLastError",                 (uint64_t)(uintptr_t)win32_set_last_error },
    { "GetACP",                       (uint64_t)(uintptr_t)k32_GetACP },
    { "GetOEMCP",                     (uint64_t)(uintptr_t)k32_GetOEMCP },
    { "GetConsoleOutputCP",           (uint64_t)(uintptr_t)k32_GetConsoleOutputCP },
    { "GetCPInfo",                    (uint64_t)(uintptr_t)k32_GetCPInfo },
    { "IsValidCodePage",              (uint64_t)(uintptr_t)k32_IsValidCodePage },
    { "GetStringTypeW",               (uint64_t)(uintptr_t)k32_GetStringTypeW },
    { "MultiByteToWideChar",          (uint64_t)(uintptr_t)k32_MultiByteToWideChar },
    { "WideCharToMultiByte",          (uint64_t)(uintptr_t)k32_WideCharToMultiByte },
    { "LCMapStringW",                 (uint64_t)(uintptr_t)k32_LCMapStringW },
    { "LCMapStringEx",                (uint64_t)(uintptr_t)k32_LCMapStringEx },
    { "FormatMessageA",               (uint64_t)(uintptr_t)k32_FormatMessageA },
    { "FormatMessageW",               (uint64_t)(uintptr_t)k32_FormatMessageA },
    { "GetConsoleMode",               (uint64_t)(uintptr_t)k32_GetConsoleMode },
    { "SetConsoleMode",               (uint64_t)(uintptr_t)k32_SetConsoleMode },
    { "OpenProcess",                  (uint64_t)(uintptr_t)k32_OpenProcess },
    { "UnhandledExceptionFilter",     (uint64_t)(uintptr_t)k32_UnhandledExceptionFilter },
    { "SetUnhandledExceptionFilter",  (uint64_t)(uintptr_t)k32_SetUnhandledExceptionFilter },
    { "RaiseException",               (uint64_t)(uintptr_t)k32_RaiseException },
    { "OutputDebugStringA",           (uint64_t)(uintptr_t)k32_OutputDebugStringA },
    { "OutputDebugStringW",           (uint64_t)(uintptr_t)k32_OutputDebugStringW },
    { "Sleep",                        (uint64_t)(uintptr_t)k32_Sleep },
    { "RtlCaptureContext",            (uint64_t)(uintptr_t)k32_RtlCaptureContext },
    { "RtlLookupFunctionEntry",       (uint64_t)(uintptr_t)k32_RtlLookupFunctionEntry },
    { "RtlPcToFileHeader",            (uint64_t)(uintptr_t)k32_RtlPcToFileHeader },
    { "RtlUnwindEx",                  (uint64_t)(uintptr_t)k32_RtlUnwindEx },
    { "RtlVirtualUnwind",             (uint64_t)(uintptr_t)k32_RtlVirtualUnwind },
    { NULL, 0 }
};
