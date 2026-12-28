#include "kernel.h"
#include "ipc.h"
#include "apic.h"
#include "net.h"
#include "usb.h"
#include "userspace.h"
#include "pe64.h"

/* GOROS Sistem Başlatma */

static int system_initialized = 0;
extern volatile int win32_gui_active;

static void init_thread_entry(void* argument)
{
    GOROS_UNUSED(argument);

    log_info("init: masaustu dongusu basladi");
    log_info("init: ekran boyutu %ux%u", graphics_width(), graphics_height());

    uint64_t frames = 0;
    for (;;)
    {
        usb_poll();
        net_poll();
        /* Win32 PE uygulamasi calisirken girdi/cizim dongusunu o uygulamanin
         * GetMessageW() dongusu yonetir; cakisan cizimleri onler. */
        if (!win32_gui_active)
        {
            compositor_process_input();
            taskbar_tick();
            compositor_render();
        }
        if (++frames == 1)
        {
            log_info("init: ilk masaustu karesi cizildi (pixel 8,8=0x%08x)",
                     framebuffer_get_pixel(8, 8));
            audio_play_boot_wav();
        }
        /* PE uygulamalari acilis sirasinda otomatik calistirilmaz.
         * Kullanici Dosya Yoneticisi'nden uygulamayi acmalidir. */
        thread_sleep(8);
    }
}

/* Tüm alt sistemleri sırayla başlat */

void system_initialize(void)
{
    if (system_initialized)
        return;

    serial_initialize();
    config_initialize();
    logging_initialize();
    security_initialize();

    /* Framebuffer ve grafik konsolu */
    uint64_t fb_address = (uint64_t)(uint32_t)config_get_int("display.address", 0);
    uint32_t fb_width = (uint32_t)config_get_int("display.width", 1280);
    uint32_t fb_height = (uint32_t)config_get_int("display.height", 720);
    uint32_t fb_bpp = (uint32_t)config_get_int("display.bpp", 32);
    uint32_t fb_pitch = fb_width * (fb_bpp / 8);

    if (fb_address != 0)
    {
        if (framebuffer_initialize(fb_address, fb_width, fb_height, fb_pitch, fb_bpp) != GOROS_OK)
            fb_address = 0;
    }
    else if (framebuffer_initialize_ramfb() == GOROS_OK)
    {
        const framebuffer_info_t* info = framebuffer_get_info();
        fb_address = info->address;
        log_info("QEMU RAMFB hazir: %ux%u pitch=%u bpp=%u @ 0x%llx",
                 info->width, info->height, info->pitch, info->bpp, info->address);
    }
    else if (framebuffer_initialize_qemu() == GOROS_OK)
    {
        const framebuffer_info_t* info = framebuffer_get_info();
        fb_address = info->address;
        log_info("QEMU VBE framebuffer hazir: %ux%u @ 0x%llx",
                 info->width, info->height, info->address);
    }

    int graphics_result = graphics_initialize();
    if (graphics_result == GOROS_OK)
    {
        uint32_t configured_scale = (uint32_t)config_get_int("display.scale", 100);
        if (graphics_set_scale(configured_scale) != GOROS_OK)
            graphics_set_scale(100);
        log_info("Grafik sistemi hazir: %ux%u (%u%%)",
                 graphics_width(), graphics_height(), graphics_get_scale());
    }
    else
        log_error("Grafik sistemi baslatilamadi (sonuc=%d)", graphics_result);

    log_info("GOROS %s baslatiliyor (%s)", GOROS_KERNEL_VERSION, GOROS_KERNEL_ARCH);

    if (fb_address == 0)
        log_warn("Framebuffer adresi tanimli degil; ekran ciktisi devre disi");

    /* CPU ve düşük seviye çekirdek */
    cpu_initialize();

    const goros_cpu_info_t* cpu = cpu_get_info();

    if (cpu->vendor[0] != '\0')
        log_info("CPU: %s", cpu->vendor);

    gdt_initialize();
    interrupts_initialize();

    /* Bellek yönetimi */
    heap_initialize();
    pmm_initialize(NULL, 0);

    extern char __kernel_start[];
    extern char __kernel_end[];

    pmm_reserve_region((uint64_t)(uintptr_t)__kernel_start,
                       (uint64_t)(uintptr_t)(__kernel_end - __kernel_start));
    vmm_initialize();

    log_info("Bellek: %llu MiB serbest", (pmm_get_free_pages() * PAGE_SIZE) / (1024 * 1024));

    /* Donanım soyutlama katmanı */
    hal_initialize();

    if (acpi_is_available())
        log_info("ACPI hazir, CPU sayisi: %u", acpi_get_cpu_count());
    else
        log_warn("ACPI tablolari bulunamadi");

    /* Depolama */
    int storage_ready = 0;
    if (ata_initialize() == GOROS_OK)
    {
        storage_ready = 1;
        log_info("ATA surucusu hazir (%u sektor)", ata_get_sector_count());
    }
    else if (ahci_initialize() == GOROS_OK)
    {
        storage_ready = 1;
        log_info("AHCI surucusu hazir (%u sektor)", ahci_get_sector_count());
    }
    else
        log_debug("Depolama surucusu bulunamadi");

    /* Girdi ve ses */
    keyboard_initialize();

    if (mouse_initialize() == GOROS_OK)
        log_info("Fare girisi hazir (IRQ12 + polling)");
    else
        log_warn("PS/2 fare baslatilamadi; fare girdisi devre disi");

    audio_initialize();

    /* USB (xHCI / UHCI) ve Ag (RTL8139 / Intel E1000 + TCP/IP) */
    usb_initialize();
    net_initialize();

    /* Dosya sistemi: GFS sistem alani, C: ise QEMU paylasimli FAT diski. */
    vfs_initialize();

    if (vfs_mount("gfs", "ram0", "/") != GOROS_OK)
        log_warn("GFS kok dizine baglanamadi");

    if (vfs_lookup("/C") == NULL)
        vfs_mkdir("/C");

    int disk_mounted = 0;
    if (storage_ready)
    {
        int mount_result = vfs_mount("fat32", "ide0", "/C");
        if (mount_result == GOROS_OK)
        {
            disk_mounted = 1;
            log_info("C: kalici depolama /C konumuna baglandi");
        }
        else
            log_warn("C: diski baglanamadi (sonuc=%d); RAM dosya alani kullanilacak", mount_result);
    }

    /* Ilk acilista kullanici klasor agacini hazirla. */
    static const char* user_directories[] =
    {
        "/C/Users", "/C/Users/GOROS", "/C/Users/GOROS/Desktop",
        "/C/Users/GOROS/Documents", "/C/Users/GOROS/Downloads",
        "/C/Users/GOROS/Pictures", "/C/Users/GOROS/Music"
    };
    for (uint32_t i = 0; i < GOROS_ARRAY_SIZE(user_directories); i++)
    {
        if (vfs_lookup(user_directories[i]) == NULL)
            vfs_mkdir(user_directories[i]);
    }

    if (!disk_mounted)
    {
        if (vfs_lookup("/Home") == NULL) vfs_mkdir("/Home");
        if (vfs_lookup("/Home/Desktop") == NULL) vfs_mkdir("/Home/Desktop");
        if (vfs_lookup("/Home/Documents") == NULL) vfs_mkdir("/Home/Documents");
    }

    config_load_persisted();
    uint32_t saved_width = (uint32_t)config_get_int("display.width", 1024);
    uint32_t saved_height = (uint32_t)config_get_int("display.height", 768);
    const framebuffer_info_t* active_fb = framebuffer_get_info();
    if (active_fb->ready &&
        (active_fb->width != saved_width || active_fb->height != saved_height))
    {
        if (framebuffer_set_mode(saved_width, saved_height) == GOROS_OK)
            log_info("Kayitli ekran cozunurlugu uygulandi: %ux%u", saved_width, saved_height);
    }
    uint32_t saved_scale = (uint32_t)config_get_int("display.scale", 100);
    if (graphics_set_scale(saved_scale) != GOROS_OK)
        graphics_set_scale(100);

    /* GUI */
    theme_initialize();
    window_initialize();
    desktop_initialize();
    taskbar_initialize();
    compositor_initialize();

    /* Süreç, zamanlayıcı ve sistem çağrıları */
    process_initialize();
    thread_initialize();
    ipc_initialize();
    scheduler_initialize();
    syscall_initialize();
    userspace_initialize();
    power_initialize();

    system_initialized = 1;

    int pid = process_create("init", init_thread_entry, NULL);

    if (pid < 0)
        panic("init sureci olusturulamadi");

    log_info("Sistem hazir (init PID=%d)", pid);

    scheduler_start();
}

int system_is_initialized(void)
{
    return system_initialized;
}

void system_shutdown(void)
{
    system_initialized = 0;
    power_shutdown();
}
