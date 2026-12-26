#include "kernel.h"

/* GOROS File System (GFS) - Bellek tabanlı basit dosya sistemi */

static int gfs_mounted = 0;
static char gfs_mountpoint[VFS_PATH_MAX] = "/gfs";

static int gfs_create_directory(const char* base, const char* name)
{
    char path[VFS_PATH_MAX];

    snprintf(path, sizeof(path), "%s/%s", base, name);

    if (vfs_lookup(path) != NULL)
        return GOROS_OK;

    return vfs_create(path, VFS_TYPE_DIRECTORY);
}

static int gfs_create_file(const char* base, const char* name, const char* content)
{
    char path[VFS_PATH_MAX];

    snprintf(path, sizeof(path), "%s/%s", base, name);

    vfs_node_t* node = vfs_lookup(path);

    if (node == NULL)
    {
        int result = vfs_create(path, VFS_TYPE_FILE);

        if (result != GOROS_OK)
            return result;

        node = vfs_lookup(path);
    }

    if (node == NULL)
        return GOROS_ERR_NOT_FOUND;

    return vfs_write(node, content, strlen(content), 0) < 0 ? GOROS_ERR_IO : GOROS_OK;
}

/* GFS bağla */

int gfs_mount(const char* device, const char* mountpoint)
{
    GOROS_UNUSED(device);

    if (mountpoint == NULL)
        return GOROS_ERR_INVALID;

    vfs_node_t* node = vfs_lookup(mountpoint);

    if (node == NULL || node->type != VFS_TYPE_DIRECTORY)
        return GOROS_ERR_NOT_FOUND;

    strncpy(gfs_mountpoint, mountpoint, VFS_PATH_MAX - 1);
    gfs_mountpoint[VFS_PATH_MAX - 1] = '\0';

    gfs_create_directory(gfs_mountpoint, "system");
    gfs_create_directory(gfs_mountpoint, "home");
    gfs_create_directory(gfs_mountpoint, "tmp");

    char system_path[VFS_PATH_MAX];
    snprintf(system_path, sizeof(system_path), "%s/system", gfs_mountpoint);
    gfs_create_file(system_path, "VERSION", "GOROS 2.4\n");
    gfs_create_file(system_path, "README", "GOROS bellek tabanli dosya sistemi (GFS).\n");

    gfs_mounted = 1;
    return GOROS_OK;
}

int gfs_unmount(const char* mountpoint)
{
    GOROS_UNUSED(mountpoint);

    gfs_mounted = 0;
    return GOROS_OK;
}

static const vfs_filesystem_t gfs_filesystem =
{
    "gfs",
    gfs_mount,
    gfs_unmount,
    NULL,   /* Okuma/yazma VFS bellek düğümleri tarafından yapılır */
    NULL,
    NULL,
    NULL
};

const vfs_filesystem_t* gfs_get_filesystem(void)
{
    return &gfs_filesystem;
}

int gfs_initialize(void)
{
    gfs_mounted = 0;
    return GOROS_OK;
}
