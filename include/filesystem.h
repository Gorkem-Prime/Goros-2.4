#ifndef GOROS_FILESYSTEM_H
#define GOROS_FILESYSTEM_H

#include "types.h"

#define VFS_NAME_MAX     64
#define VFS_PATH_MAX     256
#define VFS_MAX_CHILDREN 128

typedef enum
{
    VFS_TYPE_UNKNOWN = 0,
    VFS_TYPE_FILE = 1,
    VFS_TYPE_DIRECTORY = 2
} vfs_node_type_t;

typedef struct vfs_filesystem vfs_filesystem_t;

typedef struct vfs_node
{
    char name[VFS_NAME_MAX];
    vfs_node_type_t type;
    uint64_t size;
    uint64_t capacity;
    uint64_t inode;
    uint32_t flags;
    uint64_t fs_location; /* FAT directory entry byte offset or backend-specific location */
    void* data;
    const vfs_filesystem_t* fs;
    struct vfs_node* parent;
    struct vfs_node* children;
    struct vfs_node* next;
} vfs_node_t;

struct vfs_filesystem
{
    const char* name;
    int (*mount)(const char* device, const char* mountpoint);
    int (*unmount)(const char* mountpoint);
    int (*read)(vfs_node_t* node, void* buffer, size_t size, uint64_t offset);
    int (*write)(vfs_node_t* node, const void* buffer, size_t size, uint64_t offset);
    int (*create)(vfs_node_t* parent, const char* name, vfs_node_type_t type);
    int (*remove)(vfs_node_t* node);
};

typedef struct
{
    char name[VFS_NAME_MAX];
    vfs_node_type_t type;
    uint64_t size;
    uint32_t flags;
} vfs_stat_t;

/* Sanal dosya sistemi */

void vfs_initialize(void);
vfs_node_t* vfs_root(void);
vfs_node_t* vfs_lookup(const char* path);
vfs_node_t* vfs_find_child(vfs_node_t* parent, const char* name);
vfs_node_t* vfs_alloc_node(const char* name, vfs_node_type_t type);
int vfs_add_child(vfs_node_t* parent, vfs_node_t* child);
int vfs_create(const char* path, vfs_node_type_t type);
int vfs_mkdir(const char* path);
int vfs_touch(const char* path);
int vfs_remove(const char* path);
int vfs_read(vfs_node_t* node, void* buffer, size_t size, uint64_t offset);
int vfs_write(vfs_node_t* node, const void* buffer, size_t size, uint64_t offset);
int vfs_stat(const char* path, vfs_stat_t* stat);
int vfs_list(const char* path, vfs_node_t** out, size_t max);
int vfs_register_filesystem(const vfs_filesystem_t* fs);
const vfs_filesystem_t* vfs_find_filesystem(const char* name);
int vfs_mount(const char* fs_name, const char* device, const char* mountpoint);

/* FAT32 */

int fat32_initialize(void);
const vfs_filesystem_t* fat32_get_filesystem(void);
int fat32_mount(const char* device, const char* mountpoint);
int fat32_unmount(const char* mountpoint);

/* GFS - GOROS File System */

int gfs_initialize(void);
const vfs_filesystem_t* gfs_get_filesystem(void);
int gfs_mount(const char* device, const char* mountpoint);
int gfs_unmount(const char* mountpoint);

/* ISO 9660 */

int iso9660_initialize(void);
const vfs_filesystem_t* iso9660_get_filesystem(void);
int iso9660_mount(const char* device, const char* mountpoint);
int iso9660_unmount(const char* mountpoint);

#endif /* GOROS_FILESYSTEM_H */
