#include "userspace.h"

/* GOROS 2.4 - Kullanici Alani (Ring 3) Bellek & Calistirma Yoneticisi */

extern int userspace_exec_trampoline(uint64_t entry, uint64_t user_rsp);
extern void userspace_longjmp_exit(int exit_code) GOROS_NORETURN;

static volatile int user_mode_active = 0;
static char current_user_app[32];

/* 0x00400000..0x04000000 (60 MiB) alani linker/linker.ld ve pmm_reserve_region()
 * tarafindan cekirdekten tamamen izole edilmis olup boot/pvh.S 1 GiB kullanici
 * sayfasi icinde dogrudan kimlik eslemelidir.
 */
static int userspace_ensure_identity_kernel(void)
{
    return GOROS_OK;
}

void userspace_initialize(void)
{
    user_mode_active = 0;
    current_user_app[0] = '\0';

    tss_initialize();
    userspace_ensure_identity_kernel();
    syscall_int80_initialize();

    log_info("userspace: TSS, Ring 3 ve int 0x80 hazir (pencere: 0x%llx - 0x%llx)",
             (unsigned long long)USER_VIRT_BASE,
             (unsigned long long)USER_VIRT_LIMIT);
}

int userspace_map_page(uint64_t vaddr, uint64_t paddr, uint64_t flags)
{
    if (vaddr < USER_VIRT_BASE || vaddr >= USER_VIRT_LIMIT)
        return GOROS_ERR_PERM;

    uint64_t page_vaddr = vaddr & PAGE_MASK;
    uint64_t page_paddr = paddr & PAGE_MASK;
    return vmm_map_page(page_vaddr, page_paddr, flags | VMM_FLAG_PRESENT | VMM_FLAG_USER);
}

int userspace_prepare_stack(uint64_t* out_user_rsp)
{
    if (out_user_rsp == NULL)
        return GOROS_ERR_INVALID;

    uint64_t stack_bottom = USER_STACK_TOP - ((uint64_t)USER_STACK_PAGES * PAGE_SIZE);
    memset((void*)(uintptr_t)stack_bottom, 0, (size_t)(USER_STACK_TOP - stack_bottom));

    /* SysV x86_64 ABI: 16 bayt hizali yigin tepesi */
    *out_user_rsp = USER_STACK_TOP - 16;
    return GOROS_OK;
}

/* Kullanici alanindan gelen isaretcilerin cekirdek bellegine isaret
 * etmedigini dogrular.
 */
int user_ptr_valid(const void* ptr, size_t len)
{
    if (ptr == NULL)
        return 0;

    uint64_t start = (uint64_t)(uintptr_t)ptr;
    uint64_t end = start + (uint64_t)len;

    if (end < start) /* tasma korumasi */
        return 0;

    if (start < USER_VIRT_BASE || end > USER_VIRT_LIMIT)
        return 0;

    return 1;
}

int userspace_is_running(void)
{
    return user_mode_active;
}

void userspace_finish_current(int exit_code)
{
    user_fd_close_all();
    user_mode_active = 0;
    log_info("userspace: '%s' sonlandi (exit_code=%d)", current_user_app, exit_code);
    current_user_app[0] = '\0';
    userspace_longjmp_exit(exit_code);
}

/* Ring 3 icinde olusan CPU istisnalari (#PF, #GP, #UD, #DE vb.)
 * tum sistemi cokertmek yerine sadece hatali kullanici uygulamasini kapatir.
 */
int userspace_handle_exception(interrupt_frame_t* frame)
{
    if (frame == NULL)
        return 0;

    /* CS son 2 bit (CPL) == 3 ise hata kullanici modunda olustu */
    if (!user_mode_active || (frame->cs & 3) != 3)
        return 0;

    log_error("userspace: '%s' Ring 3 istisnasi (vector=%llu, err=0x%llx, rip=0x%llx, cr2=0x%llx)",
              current_user_app,
              (unsigned long long)frame->vector,
              (unsigned long long)frame->error_code,
              (unsigned long long)frame->rip,
              (unsigned long long)read_cr2());

    userspace_finish_current(-128 - (int)frame->vector);
    return 1;
}

int userspace_run_program(const char* name, uint64_t entry, uint64_t user_rsp, int* out_exit_code)
{
    if (entry < USER_VIRT_BASE || entry >= USER_VIRT_LIMIT)
        return GOROS_ERR_PERM;

    if (user_rsp <= USER_VIRT_BASE || user_rsp > USER_STACK_TOP)
        return GOROS_ERR_INVALID;

    if (user_mode_active)
        return GOROS_ERR_BUSY;

    user_fd_close_all();
    strncpy(current_user_app, (name != NULL) ? name : "user_app", sizeof(current_user_app) - 1);
    current_user_app[sizeof(current_user_app) - 1] = '\0';

    user_mode_active = 1;
    log_info("userspace: '%s' Ring 3'te baslatiliyor (entry=0x%llx, rsp=0x%llx)",
             current_user_app,
             (unsigned long long)entry,
             (unsigned long long)user_rsp);

    int exit_code = userspace_exec_trampoline(entry, user_rsp);
    user_mode_active = 0;

    if (out_exit_code != NULL)
        *out_exit_code = exit_code;

    return GOROS_OK;
}
