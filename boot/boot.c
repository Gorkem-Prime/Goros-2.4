
#include <stdint.h>
#include <stddef.h>

/* GOROS Boot Information */

#define GOROS_BOOT_MAGIC 0x474F524F

typedef struct
{
    uint32_t magic;
    uint32_t version;

    uint64_t memory_map;
    uint64_t memory_map_entries;

    uint64_t framebuffer_address;
    uint32_t framebuffer_width;
    uint32_t framebuffer_height;
    uint32_t framebuffer_pitch;
    uint32_t framebuffer_bpp;

    uint64_t kernel_address;
    uint64_t kernel_size;

} goros_boot_info_t;


/* Boot durumları */

typedef enum
{
    BOOT_STATUS_OK = 0,
    BOOT_STATUS_INVALID_INFO,
    BOOT_STATUS_NO_MEMORY_MAP,
    BOOT_STATUS_NO_FRAMEBUFFER
} goros_boot_status_t;


/* Boot bilgilerini doğrula */

goros_boot_status_t goros_boot_validate(
    const goros_boot_info_t* info)
{
    if (info == NULL)
        return BOOT_STATUS_INVALID_INFO;

    if (info->magic != GOROS_BOOT_MAGIC)
        return BOOT_STATUS_INVALID_INFO;

    if (info->version != 1)
        return BOOT_STATUS_INVALID_INFO;

    if (info->memory_map == 0 ||
        info->memory_map_entries == 0)
        return BOOT_STATUS_NO_MEMORY_MAP;

    if (info->framebuffer_address == 0)
        return BOOT_STATUS_NO_FRAMEBUFFER;

    return BOOT_STATUS_OK;
}


/* Boot bilgilerini hazırla */

goros_boot_status_t goros_boot_initialize(
    const goros_boot_info_t* info)
{
    goros_boot_status_t status;

    status = goros_boot_validate(info);

    if (status != BOOT_STATUS_OK)
        return status;

    return BOOT_STATUS_OK;
}
