#include "kernel.h"

/* GOROS ATA PIO Sürücüsü (LBA28) */

#define ATA_PRIMARY_IO      0x1F0
#define ATA_PRIMARY_CONTROL 0x3F6

#define ATA_REG_DATA        0
#define ATA_REG_ERROR       1
#define ATA_REG_SECTOR_COUNT 2
#define ATA_REG_LBA0        3
#define ATA_REG_LBA1        4
#define ATA_REG_LBA2        5
#define ATA_REG_DEVICE      6
#define ATA_REG_STATUS      7
#define ATA_REG_COMMAND     7
#define ATA_REG_ALT_STATUS  0

#define ATA_SR_BSY          0x80
#define ATA_SR_DRDY         0x40
#define ATA_SR_DF           0x20
#define ATA_SR_DRQ          0x08
#define ATA_SR_ERR          0x01

#define ATA_CMD_READ_PIO    0x20
#define ATA_CMD_WRITE_PIO   0x30
#define ATA_CMD_IDENTIFY    0xEC

static int ata_present = 0;
static uint32_t ata_sector_count = 0;
static uint16_t ata_identify_data[256];

static void ata_delay(void)
{
    inb(ATA_PRIMARY_CONTROL + ATA_REG_ALT_STATUS);
    inb(ATA_PRIMARY_CONTROL + ATA_REG_ALT_STATUS);
    inb(ATA_PRIMARY_CONTROL + ATA_REG_ALT_STATUS);
    inb(ATA_PRIMARY_CONTROL + ATA_REG_ALT_STATUS);
}

static int ata_wait_not_busy(void)
{
    for (uint32_t i = 0; i < 1000000; i++)
    {
        uint8_t status = inb(ATA_PRIMARY_IO + ATA_REG_STATUS);

        if ((status & ATA_SR_BSY) == 0)
            return 1;
    }

    return 0;
}

static int ata_wait_drq(void)
{
    for (uint32_t i = 0; i < 1000000; i++)
    {
        uint8_t status = inb(ATA_PRIMARY_IO + ATA_REG_STATUS);

        if (status & ATA_SR_ERR)
            return 0;

        if ((status & ATA_SR_BSY) == 0 && (status & ATA_SR_DRQ) != 0)
            return 1;
    }

    return 0;
}

/* ATA sürücüsünü başlat */

int ata_initialize(void)
{
    ata_present = 0;
    ata_sector_count = 0;

    outb(ATA_PRIMARY_IO + ATA_REG_DEVICE, 0xA0);
    ata_delay();

    outb(ATA_PRIMARY_IO + ATA_REG_SECTOR_COUNT, 0);
    outb(ATA_PRIMARY_IO + ATA_REG_LBA0, 0);
    outb(ATA_PRIMARY_IO + ATA_REG_LBA1, 0);
    outb(ATA_PRIMARY_IO + ATA_REG_LBA2, 0);

    outb(ATA_PRIMARY_IO + ATA_REG_COMMAND, ATA_CMD_IDENTIFY);
    ata_delay();

    uint8_t status = inb(ATA_PRIMARY_IO + ATA_REG_STATUS);

    if (status == 0)
        return GOROS_ERR_NOT_FOUND;

    if (!ata_wait_not_busy())
        return GOROS_ERR_TIMEOUT;

    uint8_t lba1 = inb(ATA_PRIMARY_IO + ATA_REG_LBA1);
    uint8_t lba2 = inb(ATA_PRIMARY_IO + ATA_REG_LBA2);

    if (lba1 != 0 || lba2 != 0)
        return GOROS_ERR_UNSUPPORTED;   /* ATAPI veya SATA */

    if (!ata_wait_drq())
        return GOROS_ERR_IO;

    for (uint32_t i = 0; i < 256; i++)
        ata_identify_data[i] = inw(ATA_PRIMARY_IO + ATA_REG_DATA);

    ata_sector_count = (uint32_t)ata_identify_data[60] |
                       ((uint32_t)ata_identify_data[61] << 16);

    ata_present = 1;
    return GOROS_OK;
}

int ata_is_present(void)
{
    return ata_present;
}

uint32_t ata_get_sector_count(void)
{
    return ata_sector_count;
}

/* Sektör oku */

int ata_read_sectors(uint32_t lba, uint8_t count, void* buffer)
{
    if (!ata_present || buffer == NULL || count == 0)
        return GOROS_ERR_INVALID;

    if (lba + count > ata_sector_count)
        return GOROS_ERR_INVALID;

    if (!ata_wait_not_busy())
        return GOROS_ERR_TIMEOUT;

    outb(ATA_PRIMARY_IO + ATA_REG_DEVICE, (uint8_t)(0xE0 | ((lba >> 24) & 0x0F)));
    outb(ATA_PRIMARY_IO + ATA_REG_SECTOR_COUNT, count);
    outb(ATA_PRIMARY_IO + ATA_REG_LBA0, (uint8_t)(lba & 0xFF));
    outb(ATA_PRIMARY_IO + ATA_REG_LBA1, (uint8_t)((lba >> 8) & 0xFF));
    outb(ATA_PRIMARY_IO + ATA_REG_LBA2, (uint8_t)((lba >> 16) & 0xFF));
    outb(ATA_PRIMARY_IO + ATA_REG_COMMAND, ATA_CMD_READ_PIO);

    uint16_t* destination = (uint16_t*)buffer;

    for (uint32_t sector = 0; sector < count; sector++)
    {
        ata_delay();

        if (!ata_wait_drq())
            return GOROS_ERR_IO;

        for (uint32_t i = 0; i < 256; i++)
            destination[sector * 256 + i] = inw(ATA_PRIMARY_IO + ATA_REG_DATA);
    }

    return GOROS_OK;
}

/* Sektör yaz */

int ata_write_sectors(uint32_t lba, uint8_t count, const void* buffer)
{
    if (!ata_present || buffer == NULL || count == 0)
        return GOROS_ERR_INVALID;

    if (lba + count > ata_sector_count)
        return GOROS_ERR_INVALID;

    if (!ata_wait_not_busy())
        return GOROS_ERR_TIMEOUT;

    outb(ATA_PRIMARY_IO + ATA_REG_DEVICE, (uint8_t)(0xE0 | ((lba >> 24) & 0x0F)));
    outb(ATA_PRIMARY_IO + ATA_REG_SECTOR_COUNT, count);
    outb(ATA_PRIMARY_IO + ATA_REG_LBA0, (uint8_t)(lba & 0xFF));
    outb(ATA_PRIMARY_IO + ATA_REG_LBA1, (uint8_t)((lba >> 8) & 0xFF));
    outb(ATA_PRIMARY_IO + ATA_REG_LBA2, (uint8_t)((lba >> 16) & 0xFF));
    outb(ATA_PRIMARY_IO + ATA_REG_COMMAND, ATA_CMD_WRITE_PIO);

    const uint16_t* source = (const uint16_t*)buffer;

    for (uint32_t sector = 0; sector < count; sector++)
    {
        ata_delay();

        if (!ata_wait_drq())
            return GOROS_ERR_IO;

        for (uint32_t i = 0; i < 256; i++)
            outw(ATA_PRIMARY_IO + ATA_REG_DATA, source[sector * 256 + i]);

        /* Komut tamamlanmasını bekle */
        if (!ata_wait_not_busy())
            return GOROS_ERR_TIMEOUT;

        uint8_t status = inb(ATA_PRIMARY_IO + ATA_REG_STATUS);

        if (status & (ATA_SR_DF | ATA_SR_ERR))
            return GOROS_ERR_IO;
    }

    return GOROS_OK;
}
