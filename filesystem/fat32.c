#include "kernel.h"

/* GOROS FAT driver: FAT16/FAT32, VFAT long names, read/write. */

#define FAT_SECTOR_SIZE       512U
#define FAT_MAX_DEPTH         8
#define FAT_ATTR_DIRECTORY    0x10
#define FAT_ATTR_ARCHIVE      0x20
#define FAT_ATTR_LFN          0x0F
#define FAT_EOC16             0xFFFFU
#define FAT_EOC32             0x0FFFFFFFU
#define FAT_MAX_LFN_UNITS     260U
#define FAT_CREATE_SLOTS      8U

typedef struct GOROS_PACKED
{
    uint8_t jmp_boot[3];
    uint8_t oem_name[8];
    uint16_t bytes_per_sector;
    uint8_t sectors_per_cluster;
    uint16_t reserved_sector_count;
    uint8_t table_count;
    uint16_t root_entry_count;
    uint16_t total_sectors_16;
    uint8_t media_type;
    uint16_t table_size_16;
    uint16_t sectors_per_track;
    uint16_t head_side_count;
    uint32_t hidden_sector_count;
    uint32_t total_sectors_32;
    uint32_t table_size_32;
    uint16_t extended_flags;
    uint16_t fs_version;
    uint32_t root_cluster;
    uint16_t fs_info;
    uint16_t backup_boot_sector;
    uint8_t reserved[12];
    uint8_t drive_number;
    uint8_t reserved1;
    uint8_t boot_signature;
    uint32_t volume_id;
    uint8_t volume_label[11];
    uint8_t fs_type[8];
} fat_bpb_t;

typedef struct GOROS_PACKED
{
    uint8_t name[11];
    uint8_t attr;
    uint8_t nt_reserved;
    uint8_t create_time_tenth;
    uint16_t create_time;
    uint16_t create_date;
    uint16_t last_access_date;
    uint16_t first_cluster_high;
    uint16_t write_time;
    uint16_t write_date;
    uint16_t first_cluster_low;
    uint32_t file_size;
} fat_dir_entry_t;

typedef struct GOROS_PACKED
{
    uint8_t order;
    uint16_t name1[5];
    uint8_t attr;
    uint8_t type;
    uint8_t checksum;
    uint16_t name2[6];
    uint16_t first_cluster_low;
    uint16_t name3[2];
} fat_lfn_entry_t;

static const vfs_filesystem_t fat32_filesystem;
static int fat_remove_node(vfs_node_t* node);
static int fat32_mounted;
static uint8_t fat_bits;
static fat_bpb_t fat32_bpb;
static uint32_t fat32_base_lba;
static uint32_t fat32_fat_start;
static uint32_t fat32_fat_sectors;
static uint32_t fat32_root_dir_start;
static uint32_t fat32_root_dir_sectors;
static uint32_t fat32_data_start;
static uint32_t fat32_root_cluster;
static uint32_t fat32_cluster_size;
static uint32_t fat32_total_clusters;
static uint32_t fat32_alias_counter;
static uint8_t fat32_sector[FAT_SECTOR_SIZE] GOROS_ALIGNED(16);

static int fat_read_sector(uint32_t lba, void* buffer)
{
    if (ata_is_present())
        return ata_read_sectors(lba, 1, buffer);
    if (ahci_is_present())
        return ahci_read_sectors((uint64_t)lba, 1, buffer);
    return GOROS_ERR_IO;
}

static int fat_write_sector(uint32_t lba, const void* buffer)
{
    if (ata_is_present())
        return ata_write_sectors(lba, 1, buffer);
    if (ahci_is_present())
        return ahci_write_sectors((uint64_t)lba, 1, (void*)buffer);
    return GOROS_ERR_IO;
}

static int fat_valid_bpb(const fat_bpb_t* bpb, uint8_t* out_bits)
{
    if (bpb->bytes_per_sector != FAT_SECTOR_SIZE ||
        bpb->sectors_per_cluster == 0 ||
        (bpb->sectors_per_cluster & (bpb->sectors_per_cluster - 1)) != 0 ||
        bpb->table_count == 0)
        return 0;

    if (bpb->table_size_32 != 0 && bpb->root_entry_count == 0 && bpb->root_cluster >= 2)
    {
        *out_bits = 32;
        return 1;
    }

    if (bpb->table_size_16 != 0 && bpb->root_entry_count != 0)
    {
        *out_bits = 16;
        return 1;
    }

    return 0;
}

static uint32_t fat_total_sectors(void)
{
    return fat32_bpb.total_sectors_32 ? fat32_bpb.total_sectors_32
                                      : fat32_bpb.total_sectors_16;
}

static uint32_t fat_cluster_lba(uint32_t cluster)
{
    return fat32_data_start + (cluster - 2U) * fat32_bpb.sectors_per_cluster;
}

static uint32_t fat_end_marker(void)
{
    return fat_bits == 16 ? 0xFFFFU : 0x0FFFFFFFU;
}

static int fat_is_end(uint32_t cluster)
{
    return fat_bits == 16 ? cluster >= 0xFFF8U : cluster >= 0x0FFFFFF8U;
}

static int fat_is_bad(uint32_t cluster)
{
    return fat_bits == 16 ? cluster == 0xFFF7U : cluster == 0x0FFFFFF7U;
}

static int fat_get_entry(uint32_t cluster, uint32_t* value)
{
    if (value == NULL)
        return GOROS_ERR_INVALID;

    uint32_t byte_offset = cluster * (fat_bits / 8U);
    uint32_t sector_lba = fat32_fat_start + byte_offset / FAT_SECTOR_SIZE;
    uint32_t offset = byte_offset % FAT_SECTOR_SIZE;

    if (fat_read_sector(sector_lba, fat32_sector) != GOROS_OK)
        return GOROS_ERR_IO;

    if (fat_bits == 16)
        *value = *(uint16_t*)(fat32_sector + offset);
    else
        *value = (*(uint32_t*)(fat32_sector + offset)) & 0x0FFFFFFFU;

    return GOROS_OK;
}

static int fat_set_entry(uint32_t cluster, uint32_t value)
{
    uint32_t byte_offset = cluster * (fat_bits / 8U);
    uint32_t sector_index = byte_offset / FAT_SECTOR_SIZE;
    uint32_t offset = byte_offset % FAT_SECTOR_SIZE;

    for (uint32_t copy = 0; copy < fat32_bpb.table_count; copy++)
    {
        uint32_t lba = fat32_fat_start + copy * fat32_fat_sectors + sector_index;
        if (fat_read_sector(lba, fat32_sector) != GOROS_OK)
            return GOROS_ERR_IO;

        if (fat_bits == 16)
            *(uint16_t*)(fat32_sector + offset) = (uint16_t)value;
        else
        {
            uint32_t old = *(uint32_t*)(fat32_sector + offset);
            *(uint32_t*)(fat32_sector + offset) = (old & 0xF0000000U) |
                                                   (value & 0x0FFFFFFFU);
        }

        if (fat_write_sector(lba, fat32_sector) != GOROS_OK)
            return GOROS_ERR_IO;
    }

    return GOROS_OK;
}

static int fat_next_cluster(uint32_t cluster, uint32_t* next)
{
    return fat_get_entry(cluster, next);
}

static int fat_zero_cluster(uint32_t cluster)
{
    memset(fat32_sector, 0, sizeof(fat32_sector));
    uint32_t lba = fat_cluster_lba(cluster);
    for (uint32_t i = 0; i < fat32_bpb.sectors_per_cluster; i++)
    {
        if (fat_write_sector(lba + i, fat32_sector) != GOROS_OK)
            return GOROS_ERR_IO;
    }
    return GOROS_OK;
}

static int fat_allocate_cluster(uint32_t* out_cluster)
{
    if (out_cluster == NULL)
        return GOROS_ERR_INVALID;

    for (uint32_t cluster = 2; cluster < fat32_total_clusters + 2; cluster++)
    {
        uint32_t value = 0;
        if (fat_get_entry(cluster, &value) != GOROS_OK)
            return GOROS_ERR_IO;

        if (value == 0)
        {
            if (fat_set_entry(cluster, fat_end_marker()) != GOROS_OK)
                return GOROS_ERR_IO;
            if (fat_zero_cluster(cluster) != GOROS_OK)
            {
                fat_set_entry(cluster, 0);
                return GOROS_ERR_IO;
            }
            *out_cluster = cluster;
            return GOROS_OK;
        }
    }

    return GOROS_ERR_NOMEM;
}

static int fat_free_chain(uint32_t cluster)
{
    uint32_t guard = 0;
    while (cluster >= 2 && !fat_is_end(cluster) && !fat_is_bad(cluster) &&
           guard++ < fat32_total_clusters)
    {
        uint32_t next = 0;
        if (fat_next_cluster(cluster, &next) != GOROS_OK)
            return GOROS_ERR_IO;
        if (fat_set_entry(cluster, 0) != GOROS_OK)
            return GOROS_ERR_IO;
        cluster = next;
    }
    return GOROS_OK;
}

static uint8_t fat_short_checksum(const uint8_t short_name[11])
{
    uint8_t sum = 0;
    for (uint32_t i = 0; i < 11; i++)
        sum = (uint8_t)(((sum & 1U) ? 0x80U : 0U) + (sum >> 1) + short_name[i]);
    return sum;
}

static void fat_short_to_name(const fat_dir_entry_t* entry, char* out, size_t size)
{
    char base[9];
    char ext[4];
    size_t n = 0;
    for (uint32_t i = 0; i < 8 && entry->name[i] != ' '; i++)
        base[n++] = (char)entry->name[i];
    base[n] = '\0';

    n = 0;
    for (uint32_t i = 8; i < 11 && entry->name[i] != ' '; i++)
        ext[n++] = (char)entry->name[i];
    ext[n] = '\0';

    if (n != 0)
        snprintf(out, size, "%s.%s", base, ext);
    else
        snprintf(out, size, "%s", base);
}

static uint16_t* fat_lfn_units(fat_lfn_entry_t* entry)
{
    static uint16_t units[13];
    for (uint32_t i = 0; i < 5; i++) units[i] = entry->name1[i];
    for (uint32_t i = 0; i < 6; i++) units[5 + i] = entry->name2[i];
    for (uint32_t i = 0; i < 2; i++) units[11 + i] = entry->name3[i];
    return units;
}

static void fat_lfn_set_units(fat_lfn_entry_t* entry, const uint16_t* units)
{
    for (uint32_t i = 0; i < 5; i++) entry->name1[i] = units[i];
    for (uint32_t i = 0; i < 6; i++) entry->name2[i] = units[5 + i];
    for (uint32_t i = 0; i < 2; i++) entry->name3[i] = units[11 + i];
}

typedef struct
{
    uint16_t units[FAT_MAX_LFN_UNITS];
    uint8_t checksum;
    uint8_t parts;
    uint8_t valid;
} fat_lfn_state_t;

static void fat_lfn_reset(fat_lfn_state_t* state)
{
    memset(state, 0, sizeof(*state));
    for (uint32_t i = 0; i < FAT_MAX_LFN_UNITS; i++)
        state->units[i] = 0xFFFFU;
}

static void fat_lfn_consume(fat_lfn_state_t* state, const fat_lfn_entry_t* entry)
{
    uint8_t order = entry->order & 0x1FU;
    if (entry->order & 0x40U)
    {
        fat_lfn_reset(state);
        state->valid = 1;
        state->parts = order;
        state->checksum = entry->checksum;
    }

    if (!state->valid || order == 0 || order > 20 || entry->checksum != state->checksum)
    {
        state->valid = 0;
        return;
    }

    uint16_t* units = fat_lfn_units((fat_lfn_entry_t*)entry);
    uint32_t base = (uint32_t)(order - 1U) * 13U;
    for (uint32_t i = 0; i < 13 && base + i < FAT_MAX_LFN_UNITS; i++)
        state->units[base + i] = units[i];
}

static int fat_lfn_to_ascii(const fat_lfn_state_t* state,
                            const fat_dir_entry_t* short_entry,
                            char* out, size_t out_size)
{
    if (!state->valid || state->parts == 0 ||
        state->checksum != fat_short_checksum(short_entry->name))
        return 0;

    uint32_t max_units = (uint32_t)state->parts * 13U;
    size_t out_index = 0;
    for (uint32_t i = 0; i < max_units && out_index + 1 < out_size; i++)
    {
        uint16_t ch = state->units[i];
        if (ch == 0 || ch == 0xFFFFU)
            break;
        out[out_index++] = ch < 0x80U ? (char)ch : '?';
    }
    out[out_index] = '\0';
    return out_index != 0;
}

static int fat_load_directory_sector(vfs_node_t* parent, uint32_t lba,
                                     int depth, fat_lfn_state_t* lfn)
{
    uint8_t sector[FAT_SECTOR_SIZE] GOROS_ALIGNED(16);
    if (fat_read_sector(lba, sector) != GOROS_OK)
        return GOROS_ERR_IO;

    for (uint32_t i = 0; i < FAT_SECTOR_SIZE / sizeof(fat_dir_entry_t); i++)
    {
        fat_dir_entry_t* entry = (fat_dir_entry_t*)(sector + i * sizeof(fat_dir_entry_t));
        if (entry->name[0] == 0x00)
            return GOROS_ERR_NOT_FOUND; /* end of directory */
        if (entry->name[0] == 0xE5)
        {
            fat_lfn_reset(lfn);
            continue;
        }
        if (entry->attr == FAT_ATTR_LFN)
        {
            fat_lfn_consume(lfn, (fat_lfn_entry_t*)entry);
            continue;
        }
        if ((entry->attr & 0x08U) || entry->name[0] == '.')
        {
            fat_lfn_reset(lfn);
            continue;
        }

        char name[VFS_NAME_MAX];
        if (!fat_lfn_to_ascii(lfn, entry, name, sizeof(name)))
            fat_short_to_name(entry, name, sizeof(name));
        uint8_t lfn_parts = lfn->valid ? lfn->parts : 0;
        fat_lfn_reset(lfn);
        if (name[0] == '\0' || vfs_find_child(parent, name) != NULL)
            continue;

        uint32_t first_cluster = ((uint32_t)entry->first_cluster_high << 16) |
                                 entry->first_cluster_low;
        vfs_node_type_t type = (entry->attr & FAT_ATTR_DIRECTORY)
                                   ? VFS_TYPE_DIRECTORY : VFS_TYPE_FILE;
        vfs_node_t* node = vfs_alloc_node(name, type);
        if (node == NULL)
            continue;

        node->fs = &fat32_filesystem;
        node->inode = first_cluster;
        node->size = entry->file_size;
        node->fs_location = (uint64_t)lba * FAT_SECTOR_SIZE + i * sizeof(fat_dir_entry_t);
        node->flags = lfn_parts;

        if (vfs_add_child(parent, node) == GOROS_OK && type == VFS_TYPE_DIRECTORY &&
            first_cluster >= 2 && depth < FAT_MAX_DEPTH)
        {
            fat_lfn_state_t child_lfn;
            fat_lfn_reset(&child_lfn);
            /* Directory contents are cluster-backed for both FAT16 and FAT32. */
            uint32_t cluster = first_cluster;
            uint32_t visited = 0;
            while (cluster >= 2 && !fat_is_end(cluster) && !fat_is_bad(cluster) &&
                   visited++ < fat32_total_clusters)
            {
                uint32_t cluster_lba = fat_cluster_lba(cluster);
                int stop = 0;
                for (uint32_t si = 0; si < fat32_bpb.sectors_per_cluster; si++)
                {
                    int r = fat_load_directory_sector(node, cluster_lba + si,
                                                      depth + 1, &child_lfn);
                    if (r == GOROS_ERR_NOT_FOUND) { stop = 1; break; }
                    if (r != GOROS_OK) { stop = 1; break; }
                }
                if (stop) break;
                uint32_t next = 0;
                if (fat_next_cluster(cluster, &next) != GOROS_OK) break;
                cluster = next;
            }
        }
    }
    return GOROS_OK;
}

static int fat_load_directory(vfs_node_t* parent, uint32_t start_cluster, int depth)
{
    if (parent == NULL || depth > FAT_MAX_DEPTH)
        return GOROS_OK;

    fat_lfn_state_t lfn;
    fat_lfn_reset(&lfn);

    if (start_cluster == 0 && fat_bits == 16)
    {
        for (uint32_t i = 0; i < fat32_root_dir_sectors; i++)
        {
            int result = fat_load_directory_sector(parent, fat32_root_dir_start + i,
                                                   depth, &lfn);
            if (result == GOROS_ERR_NOT_FOUND)
                break;
            if (result != GOROS_OK)
                return result;
        }
        return GOROS_OK;
    }

    uint32_t cluster = start_cluster;
    uint32_t visited = 0;
    while (cluster >= 2 && !fat_is_end(cluster) && !fat_is_bad(cluster) &&
           visited++ < fat32_total_clusters)
    {
        uint32_t cluster_lba = fat_cluster_lba(cluster);
        int stop = 0;
        for (uint32_t si = 0; si < fat32_bpb.sectors_per_cluster; si++)
        {
            int result = fat_load_directory_sector(parent, cluster_lba + si,
                                                   depth, &lfn);
            if (result == GOROS_ERR_NOT_FOUND) { stop = 1; break; }
            if (result != GOROS_OK) return result;
        }
        if (stop) break;
        uint32_t next = 0;
        if (fat_next_cluster(cluster, &next) != GOROS_OK)
            return GOROS_ERR_IO;
        cluster = next;
    }
    return GOROS_OK;
}

static int fat32_read_file(vfs_node_t* node, void* buffer, size_t size, uint64_t offset)
{
    if (node == NULL || buffer == NULL || node->type != VFS_TYPE_FILE)
        return GOROS_ERR_INVALID;
    if (offset >= node->size || size == 0)
        return 0;
    if (node->inode < 2)
        return 0;

    size_t remaining = (size_t)GOROS_MIN((uint64_t)size, node->size - offset);
    size_t total_read = 0;
    uint8_t* destination = (uint8_t*)buffer;
    uint32_t cluster = (uint32_t)node->inode;
    uint64_t skip = offset;

    while (skip >= fat32_cluster_size)
    {
        uint32_t next = 0;
        if (fat_next_cluster(cluster, &next) != GOROS_OK ||
            fat_is_end(next) || fat_is_bad(next))
            return GOROS_ERR_IO;
        cluster = next;
        skip -= fat32_cluster_size;
    }

    while (remaining > 0)
    {
        uint32_t lba = fat_cluster_lba(cluster) + (uint32_t)(skip / FAT_SECTOR_SIZE);
        uint32_t within = (uint32_t)(skip % FAT_SECTOR_SIZE);
        if (fat_read_sector(lba, fat32_sector) != GOROS_OK)
            return total_read ? (int)total_read : GOROS_ERR_IO;

        size_t chunk = GOROS_MIN(remaining, (size_t)(FAT_SECTOR_SIZE - within));
        memcpy(destination, fat32_sector + within, chunk);
        destination += chunk;
        total_read += chunk;
        remaining -= chunk;
        skip += chunk;

        if (skip >= fat32_cluster_size && remaining > 0)
        {
            uint32_t next = 0;
            if (fat_next_cluster(cluster, &next) != GOROS_OK ||
                fat_is_end(next) || fat_is_bad(next))
                break;
            cluster = next;
            skip -= fat32_cluster_size;
        }
    }
    return (int)total_read;
}

static int fat32_write_file(vfs_node_t* node, const void* buffer, size_t size, uint64_t offset)
{
    if (node == NULL || buffer == NULL || node->type != VFS_TYPE_FILE || !fat32_mounted)
        return GOROS_ERR_INVALID;
    if (size == 0)
        return 0;
    if (offset > 0xFFFFFFFFULL || size > 0xFFFFFFFFULL - offset)
        return GOROS_ERR_INVALID;

    uint64_t required = offset + size;
    uint32_t needed_clusters = (uint32_t)((required + fat32_cluster_size - 1) /
                                          fat32_cluster_size);
    if (node->inode < 2)
    {
        uint32_t first = 0;
        int result = fat_allocate_cluster(&first);
        if (result != GOROS_OK)
            return result;
        node->inode = first;
    }

    uint32_t cluster = (uint32_t)node->inode;
    for (uint32_t i = 1; i < needed_clusters; i++)
    {
        uint32_t next = 0;
        if (fat_next_cluster(cluster, &next) != GOROS_OK)
            return GOROS_ERR_IO;
        if (fat_is_end(next))
        {
            int result = fat_allocate_cluster(&next);
            if (result != GOROS_OK)
                return result;
            if (fat_set_entry(cluster, next) != GOROS_OK)
                return GOROS_ERR_IO;
        }
        cluster = next;
    }

    const uint8_t* source = (const uint8_t*)buffer;
    size_t remaining = size;
    uint64_t position = offset;
    cluster = (uint32_t)node->inode;

    uint32_t cluster_index = (uint32_t)(position / fat32_cluster_size);
    for (uint32_t i = 0; i < cluster_index; i++)
    {
        uint32_t next = 0;
        if (fat_next_cluster(cluster, &next) != GOROS_OK || fat_is_end(next))
            return GOROS_ERR_IO;
        cluster = next;
    }
    position %= fat32_cluster_size;

    while (remaining > 0)
    {
        uint32_t sector_index = (uint32_t)(position / FAT_SECTOR_SIZE);
        uint32_t within = (uint32_t)(position % FAT_SECTOR_SIZE);
        uint32_t lba = fat_cluster_lba(cluster) + sector_index;
        size_t chunk = GOROS_MIN(remaining, (size_t)(FAT_SECTOR_SIZE - within));

        if (within != 0 || chunk != FAT_SECTOR_SIZE)
        {
            if (fat_read_sector(lba, fat32_sector) != GOROS_OK)
                return GOROS_ERR_IO;
        }
        else
            memset(fat32_sector, 0, sizeof(fat32_sector));

        memcpy(fat32_sector + within, source, chunk);
        if (fat_write_sector(lba, fat32_sector) != GOROS_OK)
            return GOROS_ERR_IO;

        source += chunk;
        remaining -= chunk;
        position += chunk;
        if (position >= fat32_cluster_size && remaining > 0)
        {
            position -= fat32_cluster_size;
            uint32_t next = 0;
            if (fat_next_cluster(cluster, &next) != GOROS_OK || fat_is_end(next))
                return GOROS_ERR_IO;
            cluster = next;
        }
    }

    if (required > node->size)
        node->size = required;

    /* Update the on-disk short directory entry's file size and first cluster. */
    uint32_t entry_lba = (uint32_t)(node->fs_location / FAT_SECTOR_SIZE);
    uint32_t entry_offset = (uint32_t)(node->fs_location % FAT_SECTOR_SIZE);
    if (fat_read_sector(entry_lba, fat32_sector) != GOROS_OK)
        return GOROS_ERR_IO;
    fat_dir_entry_t* entry = (fat_dir_entry_t*)(fat32_sector + entry_offset);
    entry->first_cluster_high = (uint16_t)(node->inode >> 16);
    entry->first_cluster_low = (uint16_t)(node->inode & 0xFFFFU);
    entry->file_size = (uint32_t)node->size;
    if (fat_write_sector(entry_lba, fat32_sector) != GOROS_OK)
        return GOROS_ERR_IO;

    return (int)size;
}

static int fat_parent_directory_slots(vfs_node_t* parent, uint64_t* slots,
                                      uint32_t requested, uint32_t* found)
{
    *found = 0;
    if (parent == NULL || parent->type != VFS_TYPE_DIRECTORY || requested == 0)
        return GOROS_ERR_INVALID;

    /* LFN + kisa giris daima ardisik (contiguous) olmak zorundadir.
     * QEMU vvfat icin ayrica mumkunse hepsini ayni 512B sektore yerlestir. */
    if (parent->inode == 0 && fat_bits == 16)
    {
        for (int same_sector_only = 1; same_sector_only >= 0; same_sector_only--)
        {
            *found = 0;
            for (uint32_t si = 0; si < fat32_root_dir_sectors; si++)
            {
                uint32_t lba = fat32_root_dir_start + si;
                if (fat_read_sector(lba, fat32_sector) != GOROS_OK)
                    return GOROS_ERR_IO;
                if (same_sector_only) *found = 0;
                for (uint32_t ei = 0; ei < 16; ei++)
                {
                    uint8_t first = fat32_sector[ei * 32];
                    if (first == 0x00 || first == 0xE5)
                    {
                        slots[(*found)++] = (uint64_t)lba * 512 + ei * 32;
                        if (*found == requested)
                            return GOROS_OK;
                    }
                    else
                    {
                        *found = 0;
                    }
                }
            }
        }
        return GOROS_ERR_FULL;
    }

    uint32_t start_cluster = (uint32_t)parent->inode;
    if (start_cluster < 2)
        return GOROS_ERR_INVALID;

    uint32_t last_cluster = start_cluster;
    for (int same_sector_only = 1; same_sector_only >= 0; same_sector_only--)
    {
        *found = 0;
        uint32_t cluster = start_cluster;
        uint32_t visited = 0;
        while (cluster >= 2 && !fat_is_end(cluster) && !fat_is_bad(cluster) &&
               visited++ < fat32_total_clusters)
        {
            last_cluster = cluster;
            uint32_t base = fat_cluster_lba(cluster);
            for (uint32_t si = 0; si < fat32_bpb.sectors_per_cluster; si++)
            {
                uint32_t lba = base + si;
                if (fat_read_sector(lba, fat32_sector) != GOROS_OK)
                    return GOROS_ERR_IO;
                if (same_sector_only) *found = 0;
                for (uint32_t ei = 0; ei < 16; ei++)
                {
                    uint8_t first = fat32_sector[ei * 32];
                    if (first == 0x00 || first == 0xE5)
                    {
                        slots[(*found)++] = (uint64_t)lba * 512 + ei * 32;
                        if (*found == requested)
                            return GOROS_OK;
                    }
                    else
                    {
                        *found = 0;
                    }
                }
            }
            uint32_t next = 0;
            if (fat_next_cluster(cluster, &next) != GOROS_OK)
                return GOROS_ERR_IO;
            if (fat_is_end(next))
                break;
            cluster = next;
        }
    }

    /* Grow a non-root directory by one zeroed cluster when no contiguous run remains. */
    uint32_t new_cluster = 0;
    int result = fat_allocate_cluster(&new_cluster);
    if (result != GOROS_OK)
        return result;

    uint32_t base = fat_cluster_lba(new_cluster);
    memset(fat32_sector, 0, sizeof(fat32_sector));
    for (uint32_t si = 0; si < fat32_bpb.sectors_per_cluster; si++)
    {
        if (fat_write_sector(base + si, fat32_sector) != GOROS_OK)
        {
            fat_free_chain(new_cluster);
            return GOROS_ERR_IO;
        }
    }

    if (fat_set_entry(last_cluster, new_cluster) != GOROS_OK)
    {
        fat_free_chain(new_cluster);
        return GOROS_ERR_IO;
    }

    *found = 0;
    for (uint32_t si = 0; si < fat32_bpb.sectors_per_cluster && *found < requested; si++)
    {
        uint32_t lba = base + si;
        for (uint32_t ei = 0; ei < 16 && *found < requested; ei++)
            slots[(*found)++] = (uint64_t)lba * 512 + ei * 32;
    }
    return *found == requested ? GOROS_OK : GOROS_ERR_FULL;
}

static void fat_make_short_name(const char* name, uint8_t out[11])
{
    memset(out, ' ', 11);
    const char* dot = strrchr(name, '.');
    size_t ext_len = 0;
    if (dot != NULL)
    {
        for (size_t i = 0; i < 3 && dot[1 + i] != '\0'; i++)
        {
            char c = dot[1 + i];
            out[8 + i] = (uint8_t)(c >= 'a' && c <= 'z' ? c - 32 : c);
            ext_len++;
        }
    }
    GOROS_UNUSED(ext_len);

    uint32_t seq = ++fat32_alias_counter;
    for (const char* p = name; *p != '\0'; p++)
        seq = (seq * 33U) ^ (uint8_t)*p;
    seq = (seq + fat32_alias_counter) & 0xFFFFU;
    if (seq == 0) seq = 1;
    out[0] = 'G'; out[1] = 'O'; out[2] = 'R';
    static const char hex[] = "0123456789ABCDEF";
    out[3] = hex[(seq >> 12) & 0xF];
    out[4] = hex[(seq >> 8) & 0xF];
    out[5] = hex[(seq >> 4) & 0xF];
    out[6] = hex[seq & 0xF];
    out[7] = 'X';
}

static void fat_write_lfn_record(fat_lfn_entry_t* entry, const char* name,
                                 uint32_t order, uint32_t parts, uint8_t checksum)
{
    memset(entry, 0xFF, sizeof(*entry));
    entry->order = (uint8_t)order | (order == parts ? 0x40U : 0U);
    entry->attr = FAT_ATTR_LFN;
    entry->type = 0;
    entry->checksum = checksum;
    entry->first_cluster_low = 0;

    uint16_t units[13];
    size_t length = strlen(name);
    uint32_t base = (order - 1U) * 13U;
    for (uint32_t i = 0; i < 13; i++)
    {
        size_t index = base + i;
        if (index < length)
            units[i] = (uint8_t)name[index];
        else if (index == length)
            units[i] = 0;
        else
            units[i] = 0xFFFFU;
    }
    fat_lfn_set_units(entry, units);
}

static void fat_initialize_directory_cluster(uint32_t cluster, uint32_t parent_cluster)
{
    uint8_t sector[FAT_SECTOR_SIZE] GOROS_ALIGNED(16);
    memset(sector, 0, sizeof(sector));
    fat_dir_entry_t* dot = (fat_dir_entry_t*)sector;
    memset(dot->name, ' ', 11);
    dot->name[0] = '.';
    dot->attr = FAT_ATTR_DIRECTORY;
    dot->first_cluster_high = (uint16_t)(cluster >> 16);
    dot->first_cluster_low = (uint16_t)cluster;

    fat_dir_entry_t* dotdot = (fat_dir_entry_t*)(sector + 32);
    memset(dotdot->name, ' ', 11);
    dotdot->name[0] = '.'; dotdot->name[1] = '.';
    dotdot->attr = FAT_ATTR_DIRECTORY;
    dotdot->first_cluster_high = (uint16_t)(parent_cluster >> 16);
    dotdot->first_cluster_low = (uint16_t)parent_cluster;

    uint32_t lba = fat_cluster_lba(cluster);
    if (fat_write_sector(lba, sector) != GOROS_OK)
        return;
    memset(sector, 0, sizeof(sector));
    for (uint32_t i = 1; i < fat32_bpb.sectors_per_cluster; i++)
        fat_write_sector(lba + i, sector);
}

static int fat_create_node(vfs_node_t* parent, const char* name, vfs_node_type_t type)
{
    if (!fat32_mounted || parent == NULL || name == NULL || name[0] == '\0' ||
        strlen(name) >= VFS_NAME_MAX || strchr(name, '/') != NULL ||
        strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
        return GOROS_ERR_INVALID;
    if (vfs_find_child(parent, name) != NULL)
        return GOROS_ERR_EXISTS;

    uint32_t length = (uint32_t)strlen(name);
    uint32_t lfn_parts = (length + 1U + 12U) / 13U;
    uint32_t total_slots = lfn_parts + 1U;
    if (total_slots > FAT_CREATE_SLOTS)
        return GOROS_ERR_INVALID;

    uint64_t slots[FAT_CREATE_SLOTS];
    uint32_t found = 0;
    int result = fat_parent_directory_slots(parent, slots, total_slots, &found);
    if (result != GOROS_OK)
        return result;

    uint32_t first_cluster = 0;
    if (type == VFS_TYPE_DIRECTORY)
    {
        result = fat_allocate_cluster(&first_cluster);
        if (result != GOROS_OK)
            return result;
        fat_initialize_directory_cluster(first_cluster, (uint32_t)parent->inode);
    }

    uint8_t short_name[11];
    fat_make_short_name(name, short_name);
    uint8_t checksum = fat_short_checksum(short_name);

    fat_dir_entry_t entry;
    memset(&entry, 0, sizeof(entry));
    memcpy(entry.name, short_name, 11);
    entry.attr = type == VFS_TYPE_DIRECTORY ? FAT_ATTR_DIRECTORY : FAT_ATTR_ARCHIVE;
    entry.first_cluster_high = (uint16_t)(first_cluster >> 16);
    entry.first_cluster_low = (uint16_t)first_cluster;
    entry.file_size = 0;

    /* Ayni 512B sektordeki tum LFN + kisa giris kayitlarini tek seferde yaz
     * (QEMU vvfat yarim kalmis LFN zincirinde 'Error handling renames (-2)' ile coker). */
    uint32_t cur_lba = 0xFFFFFFFFU;
    int sector_dirty = 0;
    for (uint32_t slot = 0; slot < total_slots; slot++)
    {
        uint32_t lba = (uint32_t)(slots[slot] / FAT_SECTOR_SIZE);
        uint32_t offset = (uint32_t)(slots[slot] % FAT_SECTOR_SIZE);
        if (offset > FAT_SECTOR_SIZE - 32)
        {
            if (first_cluster >= 2) fat_free_chain(first_cluster);
            return GOROS_ERR_INVALID;
        }
        if (lba != cur_lba)
        {
            if (sector_dirty)
            {
                result = fat_write_sector(cur_lba, fat32_sector);
                if (result != GOROS_OK)
                {
                    if (first_cluster >= 2) fat_free_chain(first_cluster);
                    return result;
                }
                sector_dirty = 0;
            }
            result = fat_read_sector(lba, fat32_sector);
            if (result != GOROS_OK)
            {
                if (first_cluster >= 2) fat_free_chain(first_cluster);
                return result;
            }
            cur_lba = lba;
        }
        if (slot < lfn_parts)
        {
            uint32_t order = lfn_parts - slot;
            fat_lfn_entry_t lfn;
            fat_write_lfn_record(&lfn, name, order, lfn_parts, checksum);
            memcpy(fat32_sector + offset, &lfn, 32);
        }
        else
        {
            memcpy(fat32_sector + offset, &entry, 32);
        }
        sector_dirty = 1;
    }
    if (sector_dirty)
    {
        result = fat_write_sector(cur_lba, fat32_sector);
        if (result != GOROS_OK)
        {
            if (first_cluster >= 2) fat_free_chain(first_cluster);
            return result;
        }
    }

    vfs_node_t* node = vfs_alloc_node(name, type);
    if (node == NULL)
        return GOROS_ERR_NOMEM;
    node->fs = &fat32_filesystem;
    node->inode = first_cluster;
    node->size = 0;
    node->fs_location = slots[lfn_parts];
    node->flags = lfn_parts;
    result = vfs_add_child(parent, node);
    if (result != GOROS_OK)
    {
        fat_remove_node(node);
        kfree(node);
    }
    return result;
}

static int fat_remove_node(vfs_node_t* node)
{
    if (node == NULL || node->fs_location == 0)
        return GOROS_ERR_INVALID;

    uint64_t short_location = node->fs_location;
    uint32_t lfn_count = node->flags & 0xFFU;

    for (uint32_t i = 0; i <= lfn_count; i++)
    {
        uint64_t location = short_location - (uint64_t)i * 32U;
        uint32_t lba = (uint32_t)(location / FAT_SECTOR_SIZE);
        uint32_t offset = (uint32_t)(location % FAT_SECTOR_SIZE);
        if (fat_read_sector(lba, fat32_sector) != GOROS_OK)
            return GOROS_ERR_IO;
        fat32_sector[offset] = 0xE5;
        if (fat_write_sector(lba, fat32_sector) != GOROS_OK)
            return GOROS_ERR_IO;
    }

    if (node->inode >= 2)
        return fat_free_chain((uint32_t)node->inode);
    return GOROS_OK;
}

static const vfs_filesystem_t fat32_filesystem =
{
    "fat32",
    fat32_mount,
    fat32_unmount,
    fat32_read_file,
    fat32_write_file,
    fat_create_node,
    fat_remove_node
};

int fat32_mount(const char* device, const char* mountpoint)
{
    GOROS_UNUSED(device);
    if (mountpoint == NULL)
        return GOROS_ERR_INVALID;

    vfs_node_t* mount_node = vfs_lookup(mountpoint);
    if (mount_node == NULL || mount_node->type != VFS_TYPE_DIRECTORY)
        return GOROS_ERR_NOT_FOUND;

    uint8_t boot_sector[FAT_SECTOR_SIZE] GOROS_ALIGNED(16);
    if (fat_read_sector(0, boot_sector) != GOROS_OK)
        return GOROS_ERR_IO;
    if (boot_sector[510] != 0x55 || boot_sector[511] != 0xAA)
        return GOROS_ERR_INVALID;

    memcpy(&fat32_bpb, boot_sector, sizeof(fat32_bpb));
    fat32_base_lba = 0;
    if (!fat_valid_bpb(&fat32_bpb, &fat_bits))
    {
        uint32_t partition_lba = *(uint32_t*)(boot_sector + 446 + 8);
        if (partition_lba == 0 || fat_read_sector(partition_lba, boot_sector) != GOROS_OK)
            return GOROS_ERR_INVALID;
        memcpy(&fat32_bpb, boot_sector, sizeof(fat32_bpb));
        fat32_base_lba = partition_lba;
        if (!fat_valid_bpb(&fat32_bpb, &fat_bits))
            return GOROS_ERR_UNSUPPORTED;
    }

    fat32_fat_start = fat32_base_lba + fat32_bpb.reserved_sector_count;
    fat32_fat_sectors = fat_bits == 16 ? fat32_bpb.table_size_16
                                        : fat32_bpb.table_size_32;
    fat32_root_dir_sectors = ((uint32_t)fat32_bpb.root_entry_count * 32U + 511U) / 512U;
    fat32_root_dir_start = fat32_fat_start +
                           (uint32_t)fat32_bpb.table_count * fat32_fat_sectors;
    fat32_data_start = fat32_root_dir_start + fat32_root_dir_sectors;
    fat32_root_cluster = fat_bits == 32 ? fat32_bpb.root_cluster : 0;
    fat32_cluster_size = (uint32_t)fat32_bpb.sectors_per_cluster * FAT_SECTOR_SIZE;

    uint32_t total_sectors = fat_total_sectors();
    uint32_t data_start_relative = fat32_data_start - fat32_base_lba;
    if (total_sectors <= data_start_relative || fat32_cluster_size == 0)
        return GOROS_ERR_INVALID;
    fat32_total_clusters = (total_sectors - data_start_relative) /
                           fat32_bpb.sectors_per_cluster;
    if (fat32_total_clusters < 4085)
        return GOROS_ERR_UNSUPPORTED; /* FAT12 is deliberately not mounted. */

    mount_node->fs = &fat32_filesystem;
    mount_node->inode = fat32_root_cluster;
    mount_node->fs_location = 0;
    fat32_mounted = 1;
    fat32_alias_counter = (uint32_t)(scheduler_get_ticks() & 0xFFFFU);

    int result = fat_load_directory(mount_node, fat32_root_cluster, 0);
    if (result != GOROS_OK)
    {
        mount_node->fs = NULL;
        mount_node->inode = 0;
        fat32_mounted = 0;
        return result;
    }

    log_info("%u-bit FAT baglandi: %s, %u sektor, %u cluster",
             fat_bits, mountpoint, total_sectors, fat32_total_clusters);
    return GOROS_OK;
}

int fat32_unmount(const char* mountpoint)
{
    vfs_node_t* node = vfs_lookup(mountpoint);
    if (node != NULL)
        node->fs = NULL;
    fat32_mounted = 0;
    return GOROS_OK;
}

const vfs_filesystem_t* fat32_get_filesystem(void)
{
    return &fat32_filesystem;
}

int fat32_initialize(void)
{
    fat32_mounted = 0;
    fat_bits = 0;
    fat32_alias_counter = 0;
    memset(&fat32_bpb, 0, sizeof(fat32_bpb));
    return GOROS_OK;
}
