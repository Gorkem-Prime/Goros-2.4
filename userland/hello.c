#include "user_syscall.h"

/* GOROS 2.4 - Ornek Ring 3 Uygulamasi: hello.elf */
int main(void)
{
    u_print("Merhaba GOROS User Space (Ring 3)!\n");
    u_print("PID: ");
    u_print_uint((uint64_t)sys_getpid());
    u_print(" | Calisma suresi (ms): ");
    u_print_uint(sys_uptime());
    u_print("\n");
    return 0;
}
