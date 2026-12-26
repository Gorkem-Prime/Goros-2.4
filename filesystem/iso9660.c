#include "kernel.h"

/* GOROS ISO 9660 (CD-ROM) Dosya Sistemi - Salt okunur */

#define ISO_SECTOR_SIZE     2048
#define ISO_PVD_LBA         16
#define ISO_MAX_DEPTH       8

typedef struct GOROS_PACKED
{
    uint8_t length;
    uint8_t ext_attr_length;
    uint32_t extent_lba_le;
    uint32_t extent_lba_be;
    uint32_t data_length_le;
    uint32_t data_length_be;
    uint8_t recording_date[7];
    uint8_t flags;
    uint8_t file_unit_size;
    uint8_t interleave_gap;
    uint16_t volume_seq_le;
    uint16_t volume_seq_be;
    uint8_t file_id_length;
    uint8_t file_id[1];
} iso_dir_record_t;

typedef struct GOROS_PACKED
{
    uint8_t type;
    char id[5];
    uint8_t version;
    uint8_t unused0;
    char system_id[32];
    char volume_id[32];
    uint8_t unused1[8];
    uint32_t volume_space_size_le;
    uint32_t volume_space_size_be;
    uint8_t escape_sequences[32];
    uint16_t volume_set_size_le;
    uint16_t volume_set_size_be;
    uint16_t volume_seq_le;
    uint16_t volume_seq_be;
    uint16_t logical_block_size_le;
    uint16_t logical_block_size_be;
    uint32_t path_table_size_le;
    uint32_t path_table_size_be;
    uint32_t l_path_table;
    uint32_t opt_l_path_table;
    uint32_t m_path_table;
    uint32_t opt_m_path_table;
    uint8_t root_directory_record[34];
    uint8_t volume_set_id[128];
    uint8_t publisher_id[128];
    uint8_t preparer_id[128];
    uint8_t application_id[128];
} iso_pvd_t;

static const vfs_filesystem_t iso_filesystem;

static int iso_mounted = 0;
static uint8_t iso_sector_buffer[ISO_SECTOR_SIZE] GOROS_ALIGNED(16);

static int iso_read_sector(uint32_t lba)
{
    uint64_t ata_lba = (uint64_t)lba * (ISO_SECTOR_SIZE / 512);

    if (ata_is_present())
        return ata_read_sectors((uint32_t)ata_lba, ISO_SECTOR_SIZE / 512, iso_sector_buffer);

    if (ahci_is_present())
        return ahci_read_sectors(ata_lba, ISO_SECTOR_SIZE / 512, iso_sector_buffer);

    return GOROS_ERR_IO;
}

static int iso_read_file(vfs_node_t* node, void* buffer, size_t size, uint64_t offset)
{
    if (node == NULL || buffer == NULL)
        return GOROS_ERR_INVALID;

    if (offset >= node->size)
        return 0;

    size_t remaining = (size_t)GOROS_MIN((uint64_t)size, node->size - offset);
    size_t total_read = 0;
    uint8_t* destination = (uint8_t*)buffer;

    while (remaining > 0)
    {
        uint32_t block = (uint32_t)(node->inode + offset / ISO_SECTOR_SIZE);
        uint32_t within = (uint32_t)(offset % ISO_SECTOR_SIZE);

        if (iso_read_sector(block) != GOROS_OK)
            return GOROS_ERR_IO;

        size_t chunk = GOROS_MIN(remaining, (size_t)(ISO_SECTOR_SIZE - within));

        memcpy(destination, iso_sector_buffer + within, chunk);
        destination += chunk;
        offset += chunk;
        remaining -= chunk;
        total_read += chunk;
    }

    return (int)total_read;
}

static void iso_format_name(const uint8_t* raw, uint8_t length, char* out, size_t out_size)
{
    size_t j = 0;

    for (uint8_t i = 0; i < length && j + 1 < out_size; i++)
    {
        char c = (char)raw[i];

        if (c == ';')
            break;

        if (c == '.' && i + 1 == length)
            break;

        out[j++] = (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
    }

    out[j] = '\0';
}

static int iso_load_directory(vfs_node_t* parent, uint32_t extent, uint32_t size, int depth)
{
    if (depth > ISO_MAX_DEPTH || parent == NULL)
        return GOROS_OK;

    uint32_t blocks = (size + ISO_SECTOR_SIZE - 1) / ISO_SECTOR_SIZE;

    for (uint32_t block = 0; block < blocks; block++)
    {
        if (iso_read_sector(extent + block) != GOROS_OK)
            return GOROS_ERR_IO;

        uint32_t offset = 0;

        while (offset < ISO_SECTOR_SIZE)
        {
            iso_dir_record_t* record = (iso_dir_record_t*)(iso_sector_buffer + offset);

            if (record->length == 0)
                break;

            if (record->length < 33 || offset + record->length > ISO_SECTOR_SIZE)
                break;

            uint8_t id_length = record->file_id_length;

            if (id_length > 0 &&
                !(id_length == 1 && (record->file_id[0] == 0 || record->file_id[0] == 1)))
            {
                char name[VFS_NAME_MAX];
                iso_format_name(record->file_id, id_length, name, sizeof(name));

                if (name[0] != '\0')
                {
                    vfs_node_type_t type = (record->flags & 0x02) ? VFS_TYPE_DIRECTORY : VFS_TYPE_FILE;
                    vfs_node_t* node = vfs_alloc_node(name, type);

                    if (node != NULL)
                    {
                        node->fs = &iso_filesystem;
                        node->inode = record->extent_lba_le;
                        node->size = record->data_length_le;

                        if (vfs_add_child(parent, node) == GOROS_OK && type == VFS_TYPE_DIRECTORY)
                            iso_load_directory(node, record->extent_lba_le,
                                               record->data_length_le, depth + 1);
                    }
                }
            }

            offset += record->length;
        }
    }

    return GOROS_OK;
}

static const vfs_filesystem_t iso_filesystem =
{
    "iso9660",
    iso9660_mount,
    iso9660_unmount,
    iso_read_file,
    NULL,
    NULL,
    NULL
};

/* ISO 9660 bağla */

int iso9660_mount(const char* device, const char* mountpoint)
{
    GOROS_UNUSED(device);

    if (mountpoint == NULL)
        return GOROS_ERR_INVALID;

    vfs_node_t* mount_node = vfs_lookup(mountpoint);

    if (mount_node == NULL || mount_node->type != VFS_TYPE_DIRECTORY)
        return GOROS_ERR_NOT_FOUND;

    if (iso_read_sector(ISO_PVD_LBA) != GOROS_OK)
        return GOROS_ERR_IO;

    iso_pvd_t* pvd = (iso_pvd_t*)iso_sector_buffer;

    if (pvd->type != 1 || memcmp(pvd->id, "CD001", 5) != 0)
        return GOROS_ERR_INVALID;

    iso_dir_record_t* root = (iso_dir_record_t*)pvd->root_directory_record;
    uint32_t root_extent = root->extent_lba_le;
    uint32_t root_size = root->data_length_le;

    iso_mounted = 1;
    return iso_load_directory(mount_node, root_extent, root_size, 0);
}

int iso9660_unmount(const char* mountpoint)
{
    GOROS_UNUSED(mountpoint);

    iso_mounted = 0;
    return GOROS_OK;
}

const vfs_filesystem_t* iso9660_get_filesystem(void)
{
    return &iso_filesystem;
}

int iso9660_initialize(void)
{
    iso_mounted = 0;
    return GOROS_OK;
}
