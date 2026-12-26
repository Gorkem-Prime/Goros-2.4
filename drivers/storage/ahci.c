#include "kernel.h"

/* GOROS AHCI (SATA) Sürücüsü - tek portlu, polling tabanlı */

#define AHCI_PCI_CLASS    0x01
#define AHCI_PCI_SUBCLASS 0x06
#define AHCI_PCI_PROGIF   0x01

#define AHCI_GHC_AE       (1U << 31)
#define AHCI_PxCMD_ST     (1U << 0)
#define AHCI_PxCMD_SUD    (1U << 1)
#define AHCI_PxCMD_POD    (1U << 2)
#define AHCI_PxCMD_FRE    (1U << 4)
#define AHCI_PxCMD_FR     (1U << 14)
#define AHCI_PxCMD_CR     (1U << 15)

#define AHCI_SIG_ATA      0x00000101
#define AHCI_SSTS_DET_3   0x00000003

#define AHCI_CMD_READ_DMA_EXT  0x25
#define AHCI_CMD_WRITE_DMA_EXT 0x35
#define AHCI_CMD_IDENTIFY      0xEC

#define AHCI_CMD_SLOTS 32

typedef struct
{
    volatile uint32_t cap;
    volatile uint32_t ghc;
    volatile uint32_t is;
    volatile uint32_t pi;
    volatile uint32_t vs;
    volatile uint32_t ccc_ctl;
    volatile uint32_t ccc_pts;
    volatile uint32_t em_loc;
    volatile uint32_t em_ctl;
    volatile uint32_t cap2;
    volatile uint32_t bohc;
} ahci_hba_t;

typedef struct
{
    volatile uint32_t clb;
    volatile uint32_t clbu;
    volatile uint32_t fb;
    volatile uint32_t fbu;
    volatile uint32_t is;
    volatile uint32_t ie;
    volatile uint32_t cmd;
    volatile uint32_t rsv0;
    volatile uint32_t tfd;
    volatile uint32_t sig;
    volatile uint32_t ssts;
    volatile uint32_t sctl;
    volatile uint32_t serr;
    volatile uint32_t sact;
    volatile uint32_t ci;
    volatile uint32_t sntf;
    volatile uint32_t fbs;
    volatile uint32_t rsv1[11];
    volatile uint32_t vendor[4];
} ahci_port_t;

typedef struct GOROS_PACKED
{
    uint16_t flags;
    uint16_t prdt_length;
    uint32_t prdbc;
    uint32_t ctba;
    uint32_t ctbau;
    uint32_t reserved[4];
} ahci_cmd_header_t;

typedef struct GOROS_PACKED
{
    uint32_t dba;
    uint32_t dbau;
    uint32_t reserved;
    uint32_t dbc;
} ahci_prdt_entry_t;

typedef struct GOROS_PACKED
{
    uint8_t cfis[64];
    uint8_t acmd[16];
    uint8_t reserved[48];
    ahci_prdt_entry_t prdt[8];
} ahci_cmd_table_t;

typedef struct GOROS_PACKED
{
    uint8_t fis_type;
    uint8_t pmport_c;
    uint8_t command;
    uint8_t feature_low;
    uint8_t lba0, lba1, lba2;
    uint8_t device;
    uint8_t lba3, lba4, lba5;
    uint8_t feature_high;
    uint8_t count_low, count_high;
    uint8_t icc;
    uint8_t control;
    uint32_t reserved;
} ahci_fis_h2d_t;

static ahci_hba_t* ahci_hba = NULL;
static ahci_port_t* ahci_port = NULL;
static uint32_t ahci_sector_count = 0;
static int ahci_present = 0;

static ahci_cmd_header_t ahci_cmd_list[AHCI_CMD_SLOTS] GOROS_ALIGNED(1024);
static ahci_cmd_table_t ahci_cmd_table GOROS_ALIGNED(128);
static uint8_t ahci_fis_buffer[256] GOROS_ALIGNED(256);
static uint16_t ahci_identify_buffer[256] GOROS_ALIGNED(16);

static int ahci_port_stop(ahci_port_t* port)
{
    uint32_t cmd = port->cmd;

    cmd &= ~(AHCI_PxCMD_ST | AHCI_PxCMD_FRE);
    port->cmd = cmd;

    for (uint32_t i = 0; i < 1000000; i++)
    {
        if ((port->cmd & (AHCI_PxCMD_FR | AHCI_PxCMD_CR)) == 0)
            return 1;
    }

    return 0;
}

static void ahci_port_start(ahci_port_t* port)
{
    uint32_t cmd = port->cmd;

    cmd &= ~(AHCI_PxCMD_ST | AHCI_PxCMD_SUD | AHCI_PxCMD_POD | AHCI_PxCMD_FRE);
    port->cmd = cmd;

    for (uint32_t i = 0; i < 1000000; i++)
    {
        if ((port->cmd & AHCI_PxCMD_CR) == 0)
            break;
    }

    cmd |= AHCI_PxCMD_SUD | AHCI_PxCMD_POD | AHCI_PxCMD_FRE;
    port->cmd = cmd;

    cmd |= AHCI_PxCMD_ST;
    port->cmd = cmd;
}

static void ahci_port_rebase(ahci_port_t* port)
{
    uint64_t clb = (uint64_t)(uintptr_t)&ahci_cmd_list[0];
    uint64_t fb = (uint64_t)(uintptr_t)&ahci_fis_buffer[0];

    port->clb = (uint32_t)(clb & 0xFFFFFFFF);
    port->clbu = (uint32_t)(clb >> 32);
    port->fb = (uint32_t)(fb & 0xFFFFFFFF);
    port->fbu = (uint32_t)(fb >> 32);

    memset(ahci_cmd_list, 0, sizeof(ahci_cmd_list));
    memset(ahci_fis_buffer, 0, sizeof(ahci_fis_buffer));
}

static int ahci_issue_command(uint8_t command, uint64_t lba, uint8_t count,
                              void* buffer, uint32_t byte_count)
{
    if (!ahci_present || ahci_port == NULL || buffer == NULL)
        return GOROS_ERR_INVALID;

    uint32_t slot = AHCI_CMD_SLOTS;

    for (uint32_t i = 0; i < AHCI_CMD_SLOTS; i++)
    {
        if ((ahci_port->sact & (1U << i)) == 0 && (ahci_port->ci & (1U << i)) == 0)
        {
            slot = i;
            break;
        }
    }

    if (slot == AHCI_CMD_SLOTS)
        return GOROS_ERR_BUSY;

    memset(&ahci_cmd_table, 0, sizeof(ahci_cmd_table));

    ahci_cmd_header_t* header = &ahci_cmd_list[slot];
    uint64_t table_address = (uint64_t)(uintptr_t)&ahci_cmd_table;

    header->flags = (uint16_t)(5 | ((command == AHCI_CMD_WRITE_DMA_EXT) ? (1 << 6) : 0));
    header->prdt_length = 1;
    header->prdbc = 0;
    header->ctba = (uint32_t)(table_address & 0xFFFFFFFF);
    header->ctbau = (uint32_t)(table_address >> 32);

    ahci_fis_h2d_t* fis = (ahci_fis_h2d_t*)&ahci_cmd_table.cfis[0];

    fis->fis_type = 0x27;
    fis->pmport_c = 0x80;
    fis->command = command;
    fis->feature_low = 0;
    fis->lba0 = (uint8_t)(lba & 0xFF);
    fis->lba1 = (uint8_t)((lba >> 8) & 0xFF);
    fis->lba2 = (uint8_t)((lba >> 16) & 0xFF);
    fis->device = 0x40;
    fis->lba3 = (uint8_t)((lba >> 24) & 0xFF);
    fis->lba4 = (uint8_t)((lba >> 32) & 0xFF);
    fis->lba5 = (uint8_t)((lba >> 40) & 0xFF);
    fis->feature_high = 0;
    fis->count_low = count;
    fis->count_high = 0;
    fis->icc = 0;
    fis->control = 0;

    uint64_t buffer_address = (uint64_t)(uintptr_t)buffer;

    ahci_cmd_table.prdt[0].dba = (uint32_t)(buffer_address & 0xFFFFFFFF);
    ahci_cmd_table.prdt[0].dbau = (uint32_t)(buffer_address >> 32);
    ahci_cmd_table.prdt[0].reserved = 0;
    ahci_cmd_table.prdt[0].dbc = (byte_count - 1) | (1U << 31);

    __asm__ volatile("" ::: "memory");

    ahci_port->is = 0xFFFFFFFF;
    ahci_port->ci = (1U << slot);

    for (uint32_t i = 0; i < 100000000; i++)
    {
        if ((ahci_port->ci & (1U << slot)) == 0)
        {
            ahci_port->is = 0xFFFFFFFF;
            return GOROS_OK;
        }

        if (ahci_port->is & (1U << 30))
            return GOROS_ERR_IO;

        cpu_relax();
    }

    return GOROS_ERR_TIMEOUT;
}

/* AHCI denetleyicisini başlat */

int ahci_initialize(void)
{
    ahci_present = 0;
    ahci_hba = NULL;
    ahci_port = NULL;
    ahci_sector_count = 0;

    pci_device_t device;

    if (!pci_find_class(AHCI_PCI_CLASS, AHCI_PCI_SUBCLASS, AHCI_PCI_PROGIF, &device))
        return GOROS_ERR_NOT_FOUND;

    pci_enable_bus_master(&device);
    pci_enable_memory_space(&device);

    uint64_t abar = pci_get_bar64(&device, 5);

    if (abar == 0)
        return GOROS_ERR_INVALID;

    ahci_hba = (ahci_hba_t*)(uintptr_t)abar;
    ahci_hba->ghc |= AHCI_GHC_AE;

    uint32_t implemented_ports = ahci_hba->pi;

    for (uint32_t index = 0; index < 32; index++)
    {
        if ((implemented_ports & (1U << index)) == 0)
            continue;

        ahci_port_t* port = (ahci_port_t*)((uint8_t*)ahci_hba + 0x100 + index * 0x80);

        if ((port->ssts & 0x0F) != AHCI_SSTS_DET_3)
            continue;

        if (!ahci_port_stop(port))
            continue;

        ahci_port_rebase(port);
        ahci_port_start(port);

        if (port->sig != AHCI_SIG_ATA)
            continue;

        ahci_port = port;
        ahci_present = 1;

        memset(ahci_identify_buffer, 0, sizeof(ahci_identify_buffer));

        if (ahci_issue_command(AHCI_CMD_IDENTIFY, 0, 1, ahci_identify_buffer, 512) == GOROS_OK)
        {
            uint64_t sectors = (uint64_t)ahci_identify_buffer[60] |
                               ((uint64_t)ahci_identify_buffer[61] << 16);

            uint64_t lba48 = (uint64_t)ahci_identify_buffer[100] |
                             ((uint64_t)ahci_identify_buffer[101] << 16) |
                             ((uint64_t)ahci_identify_buffer[102] << 32) |
                             ((uint64_t)ahci_identify_buffer[103] << 48);

            if (lba48 != 0)
                sectors = lba48;

            ahci_sector_count = (sectors > 0xFFFFFFFFULL) ? 0xFFFFFFFFU : (uint32_t)sectors;
        }

        return GOROS_OK;
    }

    return GOROS_ERR_NOT_FOUND;
}

int ahci_is_present(void)
{
    return ahci_present;
}

uint32_t ahci_get_sector_count(void)
{
    return ahci_sector_count;
}

int ahci_read_sectors(uint64_t lba, uint32_t count, void* buffer)
{
    if (!ahci_present || buffer == NULL || count == 0)
        return GOROS_ERR_INVALID;

    uint8_t* destination = (uint8_t*)buffer;

    for (uint32_t i = 0; i < count; i++)
    {
        int result = ahci_issue_command(AHCI_CMD_READ_DMA_EXT, lba + i, 1,
                                        destination + (uint64_t)i * 512, 512);

        if (result != GOROS_OK)
            return result;
    }

    return GOROS_OK;
}

int ahci_write_sectors(uint64_t lba, uint32_t count, const void* buffer)
{
    if (!ahci_present || buffer == NULL || count == 0)
        return GOROS_ERR_INVALID;

    const uint8_t* source = (const uint8_t*)buffer;

    for (uint32_t i = 0; i < count; i++)
    {
        int result = ahci_issue_command(AHCI_CMD_WRITE_DMA_EXT, lba + i, 1,
                                        (void*)(source + (uint64_t)i * 512), 512);

        if (result != GOROS_OK)
            return result;
    }

    return GOROS_OK;
}
