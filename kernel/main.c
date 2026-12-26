
#include <stdint.h>
#include <stddef.h>

/* Kernel fonksiyonları */
extern void kernel_initialize(void);
extern void kernel_halt(void);

/* GOROS kernel ana giriş noktası */
void kernel_main(void)
{
    /*
     * GOROS 2.4 başlangıç süreci
     */

    kernel_initialize();

    /*
     * Kernel başarıyla başlatıldı.
     *
     * İleride:
     * - Ekran sistemi
     * - Bellek yöneticisi
     * - Kesinti yöneticisi
     * - Sürücü sistemi
     * - Dosya sistemi
     * - İşlem yöneticisi
     *
     * burada başlatılacak.
     */

    for (;;)
    {
        __asm__ volatile("hlt");
    }

    kernel_halt();
}
