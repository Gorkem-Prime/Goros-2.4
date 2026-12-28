#include "kernel.h"

/* GOROS Framebuffer Sürücüsü */

static framebuffer_info_t fb_info;

/* QEMU RAMFB icin arka tampon: masaustu once RAM'de tamamlanir, sonra tek kare kopyalanir. */
#define FB_BACKBUFFER_MAX_WIDTH  1920
#define FB_BACKBUFFER_MAX_HEIGHT 1080
static uint32_t fb_backbuffer[FB_BACKBUFFER_MAX_WIDTH * FB_BACKBUFFER_MAX_HEIGHT]
    GOROS_ALIGNED(64);
static uint32_t fb_background_cache[FB_BACKBUFFER_MAX_WIDTH * FB_BACKBUFFER_MAX_HEIGHT]
    GOROS_ALIGNED(64);
/* Pencere/gorev cubugu cizilmis, fakat fare imleci olmayan kare. */
static uint32_t fb_composed_cache[FB_BACKBUFFER_MAX_WIDTH * FB_BACKBUFFER_MAX_HEIGHT]
    GOROS_ALIGNED(64);
static int fb_backbuffer_enabled;
static int fb_background_valid;
static int fb_composed_valid;

/* Framebuffer başlat */

int framebuffer_initialize(uint64_t address, uint32_t width, uint32_t height,
                           uint32_t pitch, uint32_t bpp)
{
    memset(&fb_info, 0, sizeof(fb_info));

    if (address == 0 || width == 0 || height == 0)
        return GOROS_ERR_INVALID;

    if (bpp != 16 && bpp != 24 && bpp != 32)
        return GOROS_ERR_UNSUPPORTED;

    uint32_t minimum_pitch = (uint32_t)(((uint64_t)width * bpp + 7) / 8);

    if (pitch < minimum_pitch)
        pitch = minimum_pitch;

    fb_info.address = address;
    fb_info.width = width;
    fb_info.height = height;
    fb_info.pitch = pitch;
    fb_info.bpp = bpp;
    fb_info.size = (uint64_t)pitch * height;
    fb_info.ready = 1;

    fb_backbuffer_enabled = (bpp == 32 && pitch == width * 4 &&
                             width <= FB_BACKBUFFER_MAX_WIDTH &&
                             height <= FB_BACKBUFFER_MAX_HEIGHT);
    fb_background_valid = 0;
    fb_composed_valid = 0;
    if (fb_backbuffer_enabled)
        memset(fb_backbuffer, 0, (size_t)width * height * sizeof(uint32_t));

    return GOROS_OK;
}

/* QEMU / Bochs VBE (stdvga) algılama ve 1024x768x32 LFB kurulumu */

#define VBE_INDEX_PORT      0x01CE
#define VBE_DATA_PORT       0x01CF
#define VBE_INDEX_ENABLE    0x04
#define VBE_INDEX_XRES      0x01
#define VBE_INDEX_YRES      0x02
#define VBE_INDEX_BPP       0x03
#define VBE_INDEX_VIRT_WIDTH  0x06
#define VBE_INDEX_VIRT_HEIGHT 0x07
#define VBE_INDEX_X_OFFSET  0x08

#define VBE_ENABLED         0x01
#define VBE_LFB_ENABLED     0x40
#define QEMU_VBE_LFB_BASE   0xFD000000U

static void vbe_write(uint16_t index, uint16_t value)
{
    outw(VBE_INDEX_PORT, index);
    outw(VBE_DATA_PORT, value);
}

static uint16_t vbe_read(uint16_t index)
{
    outw(VBE_INDEX_PORT, index);
    return inw(VBE_DATA_PORT);
}

/* VMware SVGA II (PCI 15AD:0405) native LFB + FIFO */
#define VMWARE_SVGA_VENDOR_ID       0x15AD
#define VMWARE_SVGA_DEVICE_ID       0x0405
#define VMWARE_SVGA_ID_2            0x90000002U
#define VMWARE_SVGA_REG_ID          0
#define VMWARE_SVGA_REG_ENABLE      1
#define VMWARE_SVGA_REG_WIDTH       2
#define VMWARE_SVGA_REG_HEIGHT      3
#define VMWARE_SVGA_REG_MAX_WIDTH   4
#define VMWARE_SVGA_REG_MAX_HEIGHT  5
#define VMWARE_SVGA_REG_BPP         7
#define VMWARE_SVGA_REG_BYTES_LINE  12
#define VMWARE_SVGA_REG_FB_START    13
#define VMWARE_SVGA_REG_FB_OFFSET   14
#define VMWARE_SVGA_REG_VRAM_SIZE   15
#define VMWARE_SVGA_REG_FB_SIZE     16
#define VMWARE_SVGA_REG_FIFO_START  18
#define VMWARE_SVGA_REG_FIFO_SIZE   19
#define VMWARE_SVGA_REG_CONFIG_DONE 20
#define VMWARE_SVGA_REG_SYNC        21
#define VMWARE_SVGA_REG_BUSY        22

#define VMWARE_SVGA_FIFO_MIN        0
#define VMWARE_SVGA_FIFO_MAX        1
#define VMWARE_SVGA_FIFO_NEXT_CMD   2
#define VMWARE_SVGA_FIFO_STOP       3
#define VMWARE_SVGA_FIFO_NUM_REGS   293
#define VMWARE_SVGA_CMD_UPDATE      1

static int vmware_svga_active = 0;
static uint16_t vmware_svga_io_base = 0;
static uint32_t vmware_svga_fb_addr = 0;
static volatile uint32_t* vmware_svga_fifo = NULL;
static uint32_t vmware_svga_fifo_size = 0;

static int vbe_std_active = 0;
static uint64_t vbe_std_fb_addr = 0;
static uint64_t vbe_std_aperture_size = 0;

static uint32_t vmware_svga_read(uint16_t io_base, uint32_t reg)
{
    outl(io_base + 0, reg);
    return inl(io_base + 1);
}

static void vmware_svga_write(uint16_t io_base, uint32_t reg, uint32_t val)
{
    outl(io_base + 0, reg);
    outl(io_base + 1, val);
}

static void vmware_svga_sync(void)
{
    if (!vmware_svga_active || vmware_svga_io_base == 0)
        return;
    vmware_svga_write(vmware_svga_io_base, VMWARE_SVGA_REG_SYNC, 1);
    for (uint32_t i = 0; i < 100000; i++)
    {
        if (vmware_svga_read(vmware_svga_io_base, VMWARE_SVGA_REG_BUSY) == 0)
            break;
    }
}

static void vmware_svga_update_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h)
{
    if (!vmware_svga_active || vmware_svga_fifo == NULL || w == 0 || h == 0)
        return;

    uint32_t min_off = vmware_svga_fifo[VMWARE_SVGA_FIFO_MIN];
    uint32_t max_off = vmware_svga_fifo[VMWARE_SVGA_FIFO_MAX];
    if (max_off <= min_off || (max_off - min_off) < 32U)
        return;

    uint32_t next_cmd = vmware_svga_fifo[VMWARE_SVGA_FIFO_NEXT_CMD];
    uint32_t stop_off = vmware_svga_fifo[VMWARE_SVGA_FIFO_STOP];
    if (next_cmd < min_off || next_cmd >= max_off ||
        stop_off < min_off || stop_off >= max_off)
        return;

    uint32_t free_bytes = (next_cmd >= stop_off)
                              ? (max_off - next_cmd) + (stop_off - min_off)
                              : (stop_off - next_cmd);
    if (free_bytes <= 24U)
    {
        vmware_svga_sync();
        next_cmd = vmware_svga_fifo[VMWARE_SVGA_FIFO_NEXT_CMD];
    }

    /* Tüm komut kelimelerini önce halka tampona yaz, NEXT_CMD'yi tek seferde ilerlet. */
    uint32_t words[5] = { VMWARE_SVGA_CMD_UPDATE, x, y, w, h };
    uint32_t cursor = next_cmd;
    for (uint32_t i = 0; i < 5U; i++)
    {
        vmware_svga_fifo[cursor / 4U] = words[i];
        cursor += 4U;
        if (cursor >= max_off)
            cursor = min_off;
    }
    __asm__ volatile("sfence" ::: "memory");
    vmware_svga_fifo[VMWARE_SVGA_FIFO_NEXT_CMD] = cursor;
    __asm__ volatile("sfence; mfence" ::: "memory");
}

static int framebuffer_initialize_vmware_svga(const pci_device_t* vga)
{
    vmware_svga_active = 0;
    vmware_svga_fifo = NULL;
    vmware_svga_fifo_size = 0;
    vmware_svga_io_base = 0;

    pci_enable_io_space(vga);
    pci_enable_memory_space(vga);
    pci_enable_bus_master(vga);

    uint32_t raw_bar0 = pci_read32(vga->bus, vga->slot, vga->function, 0x10);
    if ((raw_bar0 & 1U) == 0)
        return GOROS_ERR_UNSUPPORTED;

    uint16_t io_base = (uint16_t)(raw_bar0 & ~0x3U);
    if (io_base == 0)
        return GOROS_ERR_UNSUPPORTED;

    /* SVGA_ID_2 el sıkışması (0x90000002) */
    vmware_svga_write(io_base, VMWARE_SVGA_REG_ID, VMWARE_SVGA_ID_2);
    uint32_t negotiated_id = vmware_svga_read(io_base, VMWARE_SVGA_REG_ID);
    if (negotiated_id != VMWARE_SVGA_ID_2)
        return GOROS_ERR_UNSUPPORTED;

    uint32_t max_w = vmware_svga_read(io_base, VMWARE_SVGA_REG_MAX_WIDTH);
    uint32_t max_h = vmware_svga_read(io_base, VMWARE_SVGA_REG_MAX_HEIGHT);
    uint32_t vram_size = vmware_svga_read(io_base, VMWARE_SVGA_REG_VRAM_SIZE);
    uint32_t fb_addr = vmware_svga_read(io_base, VMWARE_SVGA_REG_FB_START);
    uint32_t fifo_addr = vmware_svga_read(io_base, VMWARE_SVGA_REG_FIFO_START);
    uint32_t fifo_size = vmware_svga_read(io_base, VMWARE_SVGA_REG_FIFO_SIZE);

    uint32_t width = 1024;
    uint32_t height = 768;
    uint32_t bpp = 32;

    if (max_w > 0 && width > max_w) width = max_w;
    if (max_h > 0 && height > max_h) height = max_h;
    /* 3 MiB VRAM sınırına tam dayalı modda taşmayı önle; sığmıyorsa 800x600'e düş. */
    if (vram_size > 0 && (uint64_t)width * height * 4ULL > (uint64_t)vram_size)
    {
        width = 800;
        height = 600;
    }
    if (vram_size > 0 && vram_size <= (3U * 1024U * 1024U) && width == 1024 && height == 768)
    {
        width = 800;
        height = 600;
    }

    vmware_svga_write(io_base, VMWARE_SVGA_REG_ENABLE, 0);
    vmware_svga_write(io_base, VMWARE_SVGA_REG_WIDTH, width);
    vmware_svga_write(io_base, VMWARE_SVGA_REG_HEIGHT, height);
    vmware_svga_write(io_base, VMWARE_SVGA_REG_BPP, bpp);
    vmware_svga_write(io_base, VMWARE_SVGA_REG_ENABLE, 1);

    /* FIFO'yu ENABLE=1 sonrasında kur ve CONFIG_DONE=1 yap */
    if (fifo_addr != 0 && fifo_size > (VMWARE_SVGA_FIFO_NUM_REGS * 4U + 64U))
    {
        volatile uint32_t* fifo = (volatile uint32_t*)(uintptr_t)fifo_addr;
        uint32_t fifo_min = VMWARE_SVGA_FIFO_NUM_REGS * 4U;
        fifo[VMWARE_SVGA_FIFO_MIN] = fifo_min;
        fifo[VMWARE_SVGA_FIFO_MAX] = fifo_size;
        fifo[VMWARE_SVGA_FIFO_NEXT_CMD] = fifo_min;
        fifo[VMWARE_SVGA_FIFO_STOP] = fifo_min;
        __asm__ volatile("sfence; mfence" ::: "memory");
        vmware_svga_fifo = fifo;
        vmware_svga_fifo_size = fifo_size;
        vmware_svga_write(io_base, VMWARE_SVGA_REG_CONFIG_DONE, 1);
    }

    uint32_t fb_offset = vmware_svga_read(io_base, VMWARE_SVGA_REG_FB_OFFSET);
    uint32_t pitch = vmware_svga_read(io_base, VMWARE_SVGA_REG_BYTES_LINE);
    uint32_t fb_size = vmware_svga_read(io_base, VMWARE_SVGA_REG_FB_SIZE);
    uint32_t actual_w = vmware_svga_read(io_base, VMWARE_SVGA_REG_WIDTH);
    uint32_t actual_h = vmware_svga_read(io_base, VMWARE_SVGA_REG_HEIGHT);
    uint32_t actual_bpp = vmware_svga_read(io_base, VMWARE_SVGA_REG_BPP);

    if (fb_addr == 0)
        fb_addr = pci_get_bar(vga, 1) & ~0x0FU;

    uint64_t visible_fb = (uint64_t)fb_addr + (uint64_t)fb_offset;
    uint64_t required_bytes = (uint64_t)pitch * (uint64_t)actual_h;

    log_info("VMware SVGA II: io=0x%x id=0x%x %ux%u bpp=%u pitch=%u vram=%u fb_size=%u fb=0x%llx fifo=0x%x(%u)",
             io_base, negotiated_id, actual_w, actual_h, actual_bpp, pitch,
             vram_size, fb_size, visible_fb, fifo_addr, fifo_size);

    if (fb_addr == 0 || actual_w == 0 || actual_h == 0 ||
        (actual_bpp != 24 && actual_bpp != 32) ||
        pitch < actual_w * (actual_bpp / 8U) ||
        (vram_size > 0 && (uint64_t)fb_offset + required_bytes > (uint64_t)vram_size))
    {
        vmware_svga_write(io_base, VMWARE_SVGA_REG_ENABLE, 0);
        vmware_svga_fifo = NULL;
        vmware_svga_fifo_size = 0;
        return GOROS_ERR_UNSUPPORTED;
    }

    int result = framebuffer_initialize(visible_fb, actual_w, actual_h,
                                        pitch, actual_bpp);
    if (result == GOROS_OK)
    {
        vmware_svga_io_base = io_base;
        vmware_svga_fb_addr = fb_addr;
        vmware_svga_active = 1;
        /* İlk açılışta ekranın siyah kalmaması için hemen temiz bir koyu arka plan gönder */
        framebuffer_clear(0x001E293B);
        framebuffer_flush();
    }
    return result;
}

int framebuffer_initialize_qemu(void)
{
    pci_device_t vga;

    if (!pci_find_class(0x03, 0xFF, 0xFF, &vga))
        return GOROS_ERR_NOT_FOUND;

    /* VMware SVGA II (BAR0 = I/O port, BAR1 = framebuffer). BAR0'a 0xFFFFFFFF yazma! */
    if (vga.vendor_id == VMWARE_SVGA_VENDOR_ID && vga.device_id == VMWARE_SVGA_DEVICE_ID)
        return framebuffer_initialize_vmware_svga(&vga);

    /* Mevcut BIOS BAR0 adresini koru (VirtualBox: 0xE0000000); bossa QEMU varsayilanini ata. */
    uint8_t bar_offset = 0x10;
    uint32_t existing_bar = pci_read32(vga.bus, vga.slot, vga.function, bar_offset) & ~0x0FU;

    pci_write32(vga.bus, vga.slot, vga.function, bar_offset, 0xFFFFFFFFU);
    uint32_t raw_mask = pci_read32(vga.bus, vga.slot, vga.function, bar_offset);
    uint32_t size_mask = raw_mask & ~0x0FU;
    uint32_t target_bar = (existing_bar != 0 && existing_bar != 0xFFFFFFF0U)
                              ? existing_bar
                              : QEMU_VBE_LFB_BASE;
    pci_write32(vga.bus, vga.slot, vga.function, bar_offset, target_bar);
    /* VBE register'lari I/O portlarindan, LFB ise PCI memory BAR'dan erisir. */
    pci_enable_io_space(&vga);
    pci_enable_memory_space(&vga);

    uint32_t width = 1024;
    uint32_t height = 768;
    uint32_t bpp = 32;

    /* QEMU/Bochs/VirtualBox VBE: önce kapat, modu ayarla, LFB ile etkinleştir */
    vbe_write(VBE_INDEX_ENABLE, 0);
    vbe_write(VBE_INDEX_XRES, (uint16_t)width);
    vbe_write(VBE_INDEX_YRES, (uint16_t)height);
    vbe_write(VBE_INDEX_BPP, (uint16_t)bpp);
    vbe_write(VBE_INDEX_VIRT_WIDTH, (uint16_t)width);
    vbe_write(VBE_INDEX_VIRT_HEIGHT, (uint16_t)height);
    vbe_write(VBE_INDEX_X_OFFSET, 0);
    vbe_write(VBE_INDEX_ENABLE, VBE_ENABLED | VBE_LFB_ENABLED);

    log_info("VBE: ID=0x%04x %ux%u bpp=%u enable=0x%04x",
             vbe_read(0x00), vbe_read(VBE_INDEX_XRES), vbe_read(VBE_INDEX_YRES),
             vbe_read(VBE_INDEX_BPP), vbe_read(VBE_INDEX_ENABLE));

    uint64_t address = pci_get_bar(&vga, 0) & ~0x0FULL;
    uint64_t aperture_size = (size_mask != 0) ? (uint64_t)(~size_mask + 1U) : 0ULL;

    log_info("VGA PCI BAR0: 0x%llx, framebuffer boyutu: %llu MiB",
             address, aperture_size / (1024 * 1024));

    if (address == 0 || aperture_size < (uint64_t)width * height * 4)
    {
        log_error("VGA framebuffer BAR gecersiz (adres=0x%llx boyut=%llu)",
                  address, aperture_size);
        return GOROS_ERR_UNSUPPORTED;
    }

    int result = framebuffer_initialize(address, width, height,
                                        width * (bpp / 8), bpp);
    if (result == GOROS_OK)
    {
        vbe_std_active = 1;
        vbe_std_fb_addr = address;
        vbe_std_aperture_size = aperture_size;
        log_info("QEMU VGA framebuffer etkin: %ux%u, pitch=%u, bpp=%u",
                 width, height, width * (bpp / 8), bpp);
    }

    return result;
}

/* QEMU ramfb: fw_cfg DMA ile bildirilen düz bellek framebuffer'ı */

#define FW_CFG_SELECTOR_PORT 0x510
#define FW_CFG_DATA_PORT     0x511

#define FW_CFG_SIGNATURE     0x0000
#define FW_CFG_ID            0x0001
#define FW_CFG_FILE_DIR      0x0019

#define RAMFB_DEFAULT_WIDTH  1024
#define RAMFB_DEFAULT_HEIGHT 768
#define RAMFB_MAX_WIDTH      1920
#define RAMFB_MAX_HEIGHT     1080
#define RAMFB_FOURCC         0x34325258U   /* DRM_FORMAT_XRGB8888 ("XR24") */
#define RAMFB_STRIDE_FOR(w)  ((w) * 4)
typedef struct GOROS_PACKED
{
    uint32_t control;
    uint32_t length;
    uint64_t address;
} fw_cfg_dma_access_t;

typedef struct GOROS_PACKED
{
    uint64_t address;
    uint32_t fourcc;
    uint32_t flags;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
} ramfb_config_t;

/* RAMFB yüzeyi gerçek konuk RAM'idir; sayfa hizası DMA ve kirli-sayfa takibi için güvenlidir. */
static uint8_t ramfb_surface[RAMFB_STRIDE_FOR(RAMFB_MAX_WIDTH) * RAMFB_MAX_HEIGHT] GOROS_ALIGNED(4096);
static ramfb_config_t ramfb_config GOROS_ALIGNED(16);
static uint16_t ramfb_selector;
static uint32_t ramfb_current_width = RAMFB_DEFAULT_WIDTH;
static uint32_t ramfb_current_height = RAMFB_DEFAULT_HEIGHT;
static int ramfb_available;
/* QEMU DMA motoru bu alanı CPU dışında günceller: her okumada yeniden yüklenmeli. */
static volatile fw_cfg_dma_access_t fw_cfg_dma GOROS_ALIGNED(16);
static uint8_t fw_cfg_directory[4 + 60 * 64] GOROS_ALIGNED(16);

static uint32_t fw_be32(uint32_t value)
{
    return __builtin_bswap32(value);
}

static uint64_t fw_be64(uint64_t value)
{
    return __builtin_bswap64(value);
}

static void fw_cfg_read(uint16_t selector, void* buffer, size_t size)
{
    uint8_t* out = (uint8_t*)buffer;

    outw(FW_CFG_SELECTOR_PORT, selector);

    for (size_t i = 0; i < size; i++)
        out[i] = inb(FW_CFG_DATA_PORT);
}

static int fw_cfg_find_file(const char* name, uint16_t* selector)
{
    uint8_t header[4];
    fw_cfg_read(FW_CFG_FILE_DIR, header, sizeof(header));

    uint32_t count = ((uint32_t)header[0] << 24) |
                     ((uint32_t)header[1] << 16) |
                     ((uint32_t)header[2] << 8) |
                     (uint32_t)header[3];

    size_t total = 4 + (size_t)count * 64;

    if (total > sizeof(fw_cfg_directory))
        total = sizeof(fw_cfg_directory);

    fw_cfg_read(FW_CFG_FILE_DIR, fw_cfg_directory, total);

    for (uint32_t i = 0; i < count && 4 + (size_t)(i + 1) * 64 <= total; i++)
    {
        uint8_t* entry = fw_cfg_directory + 4 + i * 64;
        entry[8 + 55] = '\0';

        if (strcmp((const char*)&entry[8], name) == 0)
        {
            *selector = (uint16_t)(((uint16_t)entry[4] << 8) | entry[5]);
            return GOROS_OK;
        }
    }

    return GOROS_ERR_NOT_FOUND;
}

static int fw_cfg_dma_write(uint16_t selector, uint64_t source, uint32_t length)
{
    /* Bit 3 = Select, Bit 4 = Write, üst 16 bit = selector */
    fw_cfg_dma.control = fw_be32((uint32_t)selector << 16 | (1U << 3) | (1U << 4));
    fw_cfg_dma.length = fw_be32(length);
    fw_cfg_dma.address = fw_be64(source);

    uint64_t dma_physical = (uint64_t)(uintptr_t)&fw_cfg_dma;

    log_info("FW_CFG DMA port imza: 0x%08x 0x%08x hedef=0x%llx",
             inl(0x514), inl(0x518), dma_physical);

    /*
     * fw_cfg DMA tanımlayıcısı ve DMA adres kaydı big-endian'dır.
     * Önce yüksek 32 bit, sonra düşük 32 bit yazılır; ikinci yazım işlemi başlatır.
     * MFENCE tanımlayıcının aygıt tarafından okunmadan önce RAM'e ulaşmasını sağlar.
     */
    __asm__ volatile("mfence" ::: "memory");
    outl(0x514, fw_be32((uint32_t)(dma_physical >> 32)));
    outl(0x518, fw_be32((uint32_t)(dma_physical & 0xFFFFFFFFU)));

    for (uint32_t i = 0; i < 1000000; i++)
    {
        /* fw_cfg DMA aygıtı bu alanı temizler; volatile her turda gerçek RAM'i okur. */
        uint32_t control = fw_be32(fw_cfg_dma.control);

        if (control & 1)
        {
            __asm__ volatile("mfence" ::: "memory");
            return GOROS_ERR_IO;
        }

        if (control == 0)
        {
            __asm__ volatile("mfence" ::: "memory");
            return GOROS_OK;
        }
    }

    return GOROS_ERR_TIMEOUT;
}

static int framebuffer_try_vbe_handoff(void)
{
    typedef struct GOROS_PACKED
    {
        uint32_t magic;
        uint32_t address;
        uint32_t width;
        uint32_t height;
        uint32_t pitch;
        uint32_t bpp;
    } goros_vbe_handoff_t;

    const goros_vbe_handoff_t* vbe = (const goros_vbe_handoff_t*)(uintptr_t)0x8000U;
    if (vbe->magic == 0x32454256U && vbe->address != 0 &&
        vbe->width >= 640 && vbe->height >= 480 &&
        (vbe->bpp == 32 || vbe->bpp == 24) && vbe->pitch >= vbe->width * (vbe->bpp / 8U))
    {
        log_info("VBE framebuffer bulundu (VMware/BIOS): %ux%u %u bpp @ 0x%x",
                 vbe->width, vbe->height, vbe->bpp, vbe->address);
        return framebuffer_initialize((uint64_t)vbe->address, vbe->width, vbe->height,
                                      vbe->pitch, (uint8_t)vbe->bpp);
    }
    return GOROS_ERR_NOT_FOUND;
}

int framebuffer_initialize_ramfb(void)
{
    char signature[4];
    fw_cfg_read(FW_CFG_SIGNATURE, signature, sizeof(signature));
    log_info("FW_CFG imza: %.4s", signature);

    if (memcmp(signature, "QEMU", 4) != 0)
        return framebuffer_try_vbe_handoff();

    uint8_t id[4];
    fw_cfg_read(FW_CFG_ID, id, sizeof(id));
    log_info("FW_CFG ID: %02x %02x %02x %02x", id[0], id[1], id[2], id[3]);

    if ((id[0] & 0x02) == 0)
        return framebuffer_try_vbe_handoff();

    uint16_t selector = 0;

    if (fw_cfg_find_file("etc/ramfb", &selector) != GOROS_OK)
    {
        if (framebuffer_try_vbe_handoff() == GOROS_OK)
            return GOROS_OK;
        log_info("FW_CFG: etc/ramfb bulunamadi ve VBE handoff yok");
        return GOROS_ERR_NOT_FOUND;
    }

    log_info("FW_CFG: etc/ramfb selector=0x%04x", selector);

    uint64_t surface_address = (uint64_t)(uintptr_t)&ramfb_surface[0];
    uint64_t config_address = (uint64_t)(uintptr_t)&ramfb_config;
    uint64_t dma_address = (uint64_t)(uintptr_t)&fw_cfg_dma;

    /* PVH girişinde çekirdek kimlik eşlemesi kullanır; RAMFB fiziksel adresleri 32-bit RAM'de olmalı. */
    if (surface_address == 0 || surface_address + sizeof(ramfb_surface) > 0x100000000ULL ||
        config_address == 0 || dma_address == 0 || dma_address > 0xFFFFFFFFULL)
    {
        log_error("RAMFB: DMA/RAM adresi kimlik eslemesi disinda (surface=0x%llx config=0x%llx dma=0x%llx)",
                  surface_address, config_address, dma_address);
        return GOROS_ERR_UNSUPPORTED;
    }

    ramfb_selector = selector;
    ramfb_current_width = RAMFB_DEFAULT_WIDTH;
    ramfb_current_height = RAMFB_DEFAULT_HEIGHT;
    ramfb_config.address = fw_be64(surface_address);
    ramfb_config.fourcc = fw_be32(RAMFB_FOURCC);
    ramfb_config.flags = 0;
    ramfb_config.width = fw_be32(ramfb_current_width);
    ramfb_config.height = fw_be32(ramfb_current_height);
    ramfb_config.stride = fw_be32(RAMFB_STRIDE_FOR(ramfb_current_width));

    log_info("RAMFB: yuzey=0x%llx boyut=%ux%u stride=%u", surface_address,
             ramfb_current_width, ramfb_current_height, RAMFB_STRIDE_FOR(ramfb_current_width));

    int result = fw_cfg_dma_write(selector, config_address, sizeof(ramfb_config));

    log_info("FW_CFG DMA sonuc: %d (control=0x%08x)", result,
             fw_be32(fw_cfg_dma.control));

    if (result != GOROS_OK)
        return result;

    ramfb_available = 1;
    return framebuffer_initialize((uint64_t)(uintptr_t)&ramfb_surface[0],
                                  ramfb_current_width, ramfb_current_height,
                                  RAMFB_STRIDE_FOR(ramfb_current_width), 32);
}

const char* framebuffer_get_backend_name(void)
{
    if (vmware_svga_active) return "VMware SVGA II";
    if (ramfb_available)    return "QEMU ramfb";
    if (vbe_std_active)     return "VBE / Bochs";
    if (fb_info.ready)      return "BIOS VBE";
    return "None";
}

int framebuffer_can_set_mode(uint32_t width, uint32_t height)
{
    if (width < 640 || height < 480 ||
        width > FB_BACKBUFFER_MAX_WIDTH || height > FB_BACKBUFFER_MAX_HEIGHT)
        return 0;

    if (vmware_svga_active && vmware_svga_io_base != 0)
    {
        uint32_t max_w = vmware_svga_read(vmware_svga_io_base, VMWARE_SVGA_REG_MAX_WIDTH);
        uint32_t max_h = vmware_svga_read(vmware_svga_io_base, VMWARE_SVGA_REG_MAX_HEIGHT);
        uint32_t vram_size = vmware_svga_read(vmware_svga_io_base, VMWARE_SVGA_REG_VRAM_SIZE);
        if (max_w > 0 && width > max_w) return 0;
        if (max_h > 0 && height > max_h) return 0;
        if (vram_size > 0 && (uint64_t)width * height * 4ULL > (uint64_t)vram_size) return 0;
        /* VMware 26.5'te 3 MiB VRAM sinirina tam dayali modlari guvenli tarafta engelle */
        if (vram_size > 0 && vram_size <= (3U * 1024U * 1024U) &&
            (uint64_t)width * height * 4ULL >= (uint64_t)vram_size)
            return 0;
        return 1;
    }

    if (ramfb_available)
        return 1;

    if (vbe_std_active && vbe_std_fb_addr != 0)
        return ((uint64_t)width * height * 4ULL <= vbe_std_aperture_size) ? 1 : 0;

    return 0;
}

int framebuffer_set_mode(uint32_t width, uint32_t height)
{
    if (!framebuffer_can_set_mode(width, height))
        return GOROS_ERR_UNSUPPORTED;

    if (vmware_svga_active && vmware_svga_io_base != 0)
    {
        uint16_t io = vmware_svga_io_base;
        uint32_t vram_size = vmware_svga_read(io, VMWARE_SVGA_REG_VRAM_SIZE);

        vmware_svga_write(io, VMWARE_SVGA_REG_SYNC, 1);
        for (uint32_t i = 0; i < 100000; i++)
        {
            if (vmware_svga_read(io, VMWARE_SVGA_REG_BUSY) == 0)
                break;
        }

        vmware_svga_write(io, VMWARE_SVGA_REG_ENABLE, 0);
        vmware_svga_write(io, VMWARE_SVGA_REG_WIDTH, width);
        vmware_svga_write(io, VMWARE_SVGA_REG_HEIGHT, height);
        vmware_svga_write(io, VMWARE_SVGA_REG_BPP, 32);
        if (vmware_svga_fifo != NULL)
            vmware_svga_write(io, VMWARE_SVGA_REG_CONFIG_DONE, 1);
        vmware_svga_write(io, VMWARE_SVGA_REG_ENABLE, 1);

        uint32_t fb_offset = vmware_svga_read(io, VMWARE_SVGA_REG_FB_OFFSET);
        uint32_t pitch = vmware_svga_read(io, VMWARE_SVGA_REG_BYTES_LINE);
        uint32_t actual_w = vmware_svga_read(io, VMWARE_SVGA_REG_WIDTH);
        uint32_t actual_h = vmware_svga_read(io, VMWARE_SVGA_REG_HEIGHT);
        uint32_t actual_bpp = vmware_svga_read(io, VMWARE_SVGA_REG_BPP);
        uint32_t fb_addr = vmware_svga_fb_addr ? vmware_svga_fb_addr
                                               : vmware_svga_read(io, VMWARE_SVGA_REG_FB_START);
        uint64_t visible_fb = (uint64_t)fb_addr + (uint64_t)fb_offset;
        uint64_t req = (uint64_t)pitch * (uint64_t)actual_h;

        if (fb_addr == 0 || actual_w == 0 || actual_h == 0 ||
            (actual_bpp != 24 && actual_bpp != 32) ||
            (vram_size > 0 && (uint64_t)fb_offset + req > (uint64_t)vram_size))
            return GOROS_ERR_UNSUPPORTED;

        int result = framebuffer_initialize(visible_fb, actual_w, actual_h, pitch, actual_bpp);
        if (result == GOROS_OK)
        {
            vmware_svga_active = 1;
            framebuffer_flush();
            log_info("VMware SVGA cozunurlugu degisti: %ux%u", actual_w, actual_h);
        }
        return result;
    }

    if (vbe_std_active && vbe_std_fb_addr != 0)
    {
        vbe_write(VBE_INDEX_ENABLE, 0);
        vbe_write(VBE_INDEX_XRES, (uint16_t)width);
        vbe_write(VBE_INDEX_YRES, (uint16_t)height);
        vbe_write(VBE_INDEX_BPP, 32);
        vbe_write(VBE_INDEX_VIRT_WIDTH, (uint16_t)width);
        vbe_write(VBE_INDEX_VIRT_HEIGHT, (uint16_t)height);
        vbe_write(VBE_INDEX_X_OFFSET, 0);
        vbe_write(VBE_INDEX_ENABLE, VBE_ENABLED | VBE_LFB_ENABLED);

        uint16_t actual_w = vbe_read(VBE_INDEX_XRES);
        uint16_t actual_h = vbe_read(VBE_INDEX_YRES);
        if (actual_w != width || actual_h != height)
            return GOROS_ERR_UNSUPPORTED;

        int result = framebuffer_initialize(vbe_std_fb_addr, width, height, width * 4U, 32);
        if (result == GOROS_OK)
        {
            framebuffer_flush();
            log_info("VBE cozunurlugu degisti: %ux%u", width, height);
        }
        return result;
    }

    if (!ramfb_available)
        return GOROS_ERR_UNSUPPORTED;

    uint64_t surface_address = (uint64_t)(uintptr_t)&ramfb_surface[0];
    ramfb_config.address = fw_be64(surface_address);
    ramfb_config.fourcc = fw_be32(RAMFB_FOURCC);
    ramfb_config.flags = 0;
    ramfb_config.width = fw_be32(width);
    ramfb_config.height = fw_be32(height);
    ramfb_config.stride = fw_be32(RAMFB_STRIDE_FOR(width));

    int result = fw_cfg_dma_write(ramfb_selector,
                                  (uint64_t)(uintptr_t)&ramfb_config,
                                  sizeof(ramfb_config));
    if (result != GOROS_OK)
        return result;

    ramfb_current_width = width;
    ramfb_current_height = height;
    result = framebuffer_initialize(surface_address, width, height,
                                     RAMFB_STRIDE_FOR(width), 32);
    if (result == GOROS_OK)
    {
        memset(ramfb_surface, 0, (size_t)RAMFB_STRIDE_FOR(width) * height);
        framebuffer_flush();
        log_info("RAMFB cozunurlugu degisti: %ux%u", width, height);
    }
    return result;
}

int framebuffer_is_ready(void)
{
    return fb_info.ready != 0;
}

const framebuffer_info_t* framebuffer_get_info(void)
{
    return &fb_info;
}

/* Tek piksel yaz */

void framebuffer_put_pixel(uint32_t x, uint32_t y, uint32_t color)
{
    if (!fb_info.ready || x >= fb_info.width || y >= fb_info.height)
        return;

    if (fb_backbuffer_enabled)
    {
        fb_backbuffer[(uint64_t)y * fb_info.width + x] = color;
        return;
    }

    volatile uint8_t* base = (volatile uint8_t*)(uintptr_t)fb_info.address;
    volatile uint8_t* pixel = base + (uint64_t)y * fb_info.pitch +
                              (uint64_t)x * (fb_info.bpp / 8);

    if (fb_info.bpp == 32)
    {
        *(volatile uint32_t*)pixel = color;
    }
    else if (fb_info.bpp == 24)
    {
        pixel[0] = (uint8_t)(color & 0xFF);
        pixel[1] = (uint8_t)((color >> 8) & 0xFF);
        pixel[2] = (uint8_t)((color >> 16) & 0xFF);
    }
    else if (fb_info.bpp == 16)
    {
        uint16_t r = (uint16_t)((color >> 19) & 0x1F);
        uint16_t g = (uint16_t)((color >> 10) & 0x3F);
        uint16_t b = (uint16_t)((color >> 3) & 0x1F);
        uint16_t rgb565 = (uint16_t)((r << 11) | (g << 5) | b);

        *(volatile uint16_t*)pixel = rgb565;
    }
}

/* Tek piksel oku */

uint32_t framebuffer_get_pixel(uint32_t x, uint32_t y)
{
    if (!fb_info.ready || x >= fb_info.width || y >= fb_info.height)
        return 0;

    if (fb_backbuffer_enabled)
        return fb_backbuffer[(uint64_t)y * fb_info.width + x];

    uint8_t* base = (uint8_t*)(uintptr_t)fb_info.address;
    uint8_t* pixel = base + (uint64_t)y * fb_info.pitch + (uint64_t)x * (fb_info.bpp / 8);

    if (fb_info.bpp == 32)
        return *(uint32_t*)pixel;

    if (fb_info.bpp == 24)
        return (uint32_t)pixel[0] | ((uint32_t)pixel[1] << 8) | ((uint32_t)pixel[2] << 16);

    uint16_t rgb565 = *(uint16_t*)pixel;
    uint32_t r = (rgb565 >> 12) & 0xF;
    uint32_t g = (rgb565 >> 7) & 0x3F;
    uint32_t b = rgb565 & 0x1F;

    return ((r << 20) | (g << 12) | (b << 4)) | 0xFF000000U;
}

/* Tüm ekranı temizle */

void framebuffer_clear(uint32_t color)
{
    if (!fb_info.ready)
        return;

    framebuffer_fill_rect(0, 0, fb_info.width, fb_info.height, color);
}

/* Dikdörtgen doldur */

void framebuffer_fill_rect(uint32_t x, uint32_t y, uint32_t width,
                           uint32_t height, uint32_t color)
{
    if (!fb_info.ready || width == 0 || height == 0)
        return;

    if (x >= fb_info.width || y >= fb_info.height)
        return;

    if (x + width > fb_info.width)
        width = fb_info.width - x;

    if (y + height > fb_info.height)
        height = fb_info.height - y;

    if (fb_backbuffer_enabled)
    {
        for (uint32_t row = 0; row < height; row++)
        {
            uint32_t* line = &fb_backbuffer[(uint64_t)(y + row) * fb_info.width + x];
            for (uint32_t column = 0; column < width; column++)
                line[column] = color;
        }
        return;
    }

    for (uint32_t row = 0; row < height; row++)
    {
        for (uint32_t column = 0; column < width; column++)
            framebuffer_put_pixel(x + column, y + row, color);
    }
}

void framebuffer_flush(void)
{
    if (fb_backbuffer_enabled)
    {
        size_t pixels = (size_t)fb_info.width * fb_info.height;
        if (vmware_svga_active)
        {
            volatile uint32_t* dst = (volatile uint32_t*)(uintptr_t)fb_info.address;
            for (size_t i = 0; i < pixels; i++)
                dst[i] = fb_backbuffer[i];
        }
        else
        {
            memcpy((void*)(uintptr_t)fb_info.address, fb_backbuffer, pixels * sizeof(uint32_t));
        }
    }

    /* Kare kopyasi tamamlanmadan RAMFB/SVGA aygiti guncel sayfayi taramasin. */
    __asm__ volatile("sfence; mfence" ::: "memory");
    if (vmware_svga_active)
    {
        vmware_svga_update_rect(0, 0, fb_info.width, fb_info.height);
        vmware_svga_sync();
    }
}

void framebuffer_flush_rect(int32_t x, int32_t y, uint32_t width, uint32_t height)
{
    if (!fb_info.ready || width == 0 || height == 0)
        return;
    if (x < 0) { width -= (uint32_t)(-x < (int32_t)width ? -x : (int32_t)width); x = 0; }
    if (y < 0) { height -= (uint32_t)(-y < (int32_t)height ? -y : (int32_t)height); y = 0; }
    if ((uint32_t)x >= fb_info.width || (uint32_t)y >= fb_info.height || width == 0 || height == 0)
        return;
    if (width > fb_info.width - (uint32_t)x) width = fb_info.width - (uint32_t)x;
    if (height > fb_info.height - (uint32_t)y) height = fb_info.height - (uint32_t)y;

    if (fb_backbuffer_enabled)
    {
        volatile uint32_t* dst = (volatile uint32_t*)(uintptr_t)fb_info.address;
        for (uint32_t row = 0; row < height; row++)
        {
            size_t offset = (size_t)(y + (int32_t)row) * fb_info.width + (uint32_t)x;
            if (vmware_svga_active)
            {
                for (uint32_t col = 0; col < width; col++)
                    dst[offset + col] = fb_backbuffer[offset + col];
            }
            else
            {
                memcpy((void*)(uintptr_t)&dst[offset], &fb_backbuffer[offset], (size_t)width * sizeof(uint32_t));
            }
        }
    }
    else
    {
        /* Backbuffer olmayan modda imlec katmani guvenle kismi kopyalanamaz. */
        framebuffer_flush();
        return;
    }
    __asm__ volatile("sfence; mfence" ::: "memory");
    if (vmware_svga_active)
    {
        vmware_svga_update_rect((uint32_t)x, (uint32_t)y, width, height);
        vmware_svga_sync();
    }
}

void framebuffer_capture_background(void)
{
    if (!fb_backbuffer_enabled)
        return;
    size_t pixels = (size_t)fb_info.width * fb_info.height;
    memcpy(fb_background_cache, fb_backbuffer, pixels * sizeof(uint32_t));
    fb_background_valid = 1;
}

int framebuffer_restore_background(void)
{
    if (!fb_backbuffer_enabled || !fb_background_valid)
        return 0;
    size_t pixels = (size_t)fb_info.width * fb_info.height;
    memcpy(fb_backbuffer, fb_background_cache, pixels * sizeof(uint32_t));
    return 1;
}

void framebuffer_invalidate_background(void)
{
    fb_background_valid = 0;
    fb_composed_valid = 0;
}

void framebuffer_capture_composed(void)
{
    if (!fb_backbuffer_enabled)
        return;
    size_t pixels = (size_t)fb_info.width * fb_info.height;
    memcpy(fb_composed_cache, fb_backbuffer, pixels * sizeof(uint32_t));
    fb_composed_valid = 1;
}

int framebuffer_restore_composed(void)
{
    if (!fb_backbuffer_enabled || !fb_composed_valid)
        return 0;
    size_t pixels = (size_t)fb_info.width * fb_info.height;
    memcpy(fb_backbuffer, fb_composed_cache, pixels * sizeof(uint32_t));
    return 1;
}

int framebuffer_restore_composed_rect(int32_t x, int32_t y, uint32_t width, uint32_t height)
{
    if (!fb_backbuffer_enabled || !fb_composed_valid || width == 0 || height == 0)
        return 0;
    if (x < 0) { width -= (uint32_t)(-x < (int32_t)width ? -x : (int32_t)width); x = 0; }
    if (y < 0) { height -= (uint32_t)(-y < (int32_t)height ? -y : (int32_t)height); y = 0; }
    if ((uint32_t)x >= fb_info.width || (uint32_t)y >= fb_info.height || width == 0 || height == 0)
        return 1;
    if (width > fb_info.width - (uint32_t)x) width = fb_info.width - (uint32_t)x;
    if (height > fb_info.height - (uint32_t)y) height = fb_info.height - (uint32_t)y;
    for (uint32_t row = 0; row < height; row++)
    {
        size_t offset = (size_t)(y + (int32_t)row) * fb_info.width + (uint32_t)x;
        memcpy(&fb_backbuffer[offset], &fb_composed_cache[offset], (size_t)width * sizeof(uint32_t));
    }
    return 1;
}
