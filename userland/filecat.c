#include "user_syscall.h"

/* GOROS 2.4 - Ornek Ring 3 Uygulamasi: filecat.elf
 * C:\README.txt (/C/README.txt) dosyasini int 0x80 uzerinden acar ve okur.
 */
int main(void)
{
    const char* path = "/C/README.txt";
    int64_t fd = sys_open(path);

    if (fd < 0)
    {
        u_print("filecat: dosya acilamadi: ");
        u_print(path);
        u_print("\n");
        return 1;
    }

    char buf[512];
    int64_t n = sys_fread((int)fd, buf, sizeof(buf) - 1);
    sys_close((int)fd);

    if (n <= 0)
    {
        u_print("filecat: dosya bos veya okunamadi.\n");
        return 2;
    }

    buf[n] = '\0';
    u_print("--- /C/README.txt ---\n");
    sys_write(1, buf, (uint64_t)n);
    u_print("\n--- SON ---\n");
    return 0;
}
