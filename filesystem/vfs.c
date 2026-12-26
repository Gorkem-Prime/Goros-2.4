#include "kernel.h"

/* GOROS Sanal Dosya Sistemi (VFS) */

#define VFS_MAX_FILESYSTEMS 8

static vfs_node_t* vfs_root_node = NULL;
static const vfs_filesystem_t* vfs_filesystems[VFS_MAX_FILESYSTEMS];
static uint32_t vfs_filesystem_count = 0;

static int vfs_name_equal_casefold(const char* a, const char* b)
{
    if (a == NULL || b == NULL)
        return 0;
    while (*a != '\0' && *b != '\0')
    {
        unsigned char ca = (unsigned char)*a++;
        unsigned char cb = (unsigned char)*b++;
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca + ('a' - 'A'));
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb + ('a' - 'A'));
        if (ca != cb) return 0;
    }
    return *a == '\0' && *b == '\0';
}

static int vfs_name_valid(const char* name)
{
    if (name == NULL || name[0] == '\0')
        return 0;

    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
        return 0;

    return strchr(name, '/') == NULL;
}

/* Düğüm oluştur */

vfs_node_t* vfs_alloc_node(const char* name, vfs_node_type_t type)
{
    if (name == NULL)
        return NULL;

    vfs_node_t* node = (vfs_node_t*)kcalloc(1, sizeof(vfs_node_t));

    if (node == NULL)
        return NULL;

    strncpy(node->name, name, VFS_NAME_MAX - 1);
    node->name[VFS_NAME_MAX - 1] = '\0';
    node->type = type;
    return node;
}

vfs_node_t* vfs_find_child(vfs_node_t* parent, const char* name)
{
    if (parent == NULL || name == NULL || parent->type != VFS_TYPE_DIRECTORY)
        return NULL;

    for (vfs_node_t* child = parent->children; child != NULL; child = child->next)
    {
        if (vfs_name_equal_casefold(child->name, name))
            return child;
    }

    return NULL;
}

int vfs_add_child(vfs_node_t* parent, vfs_node_t* child)
{
    if (parent == NULL || child == NULL || parent->type != VFS_TYPE_DIRECTORY)
        return GOROS_ERR_INVALID;

    if (!vfs_name_valid(child->name))
        return GOROS_ERR_INVALID;

    if (vfs_find_child(parent, child->name) != NULL)
        return GOROS_ERR_EXISTS;

    child->parent = parent;
    child->next = NULL;

    if (parent->children == NULL)
    {
        parent->children = child;
    }
    else
    {
        vfs_node_t* last = parent->children;

        while (last->next != NULL)
            last = last->next;

        last->next = child;
    }

    return GOROS_OK;
}

/* Yol çözümleme */

vfs_node_t* vfs_lookup(const char* path)
{
    if (vfs_root_node == NULL)
        return NULL;

    if (path == NULL || path[0] == '\0' || strcmp(path, "/") == 0)
        return vfs_root_node;

    vfs_node_t* current = vfs_root_node;
    const char* cursor = path;

    while (*cursor != '\0')
    {
        while (*cursor == '/')
            cursor++;

        if (*cursor == '\0')
            break;

        char segment[VFS_NAME_MAX];
        size_t length = 0;

        while (*cursor != '\0' && *cursor != '/')
        {
            if (length + 1 < sizeof(segment))
                segment[length++] = *cursor;

            cursor++;
        }

        segment[length] = '\0';

        if (strcmp(segment, ".") == 0)
            continue;

        if (strcmp(segment, "..") == 0)
        {
            if (current->parent != NULL)
                current = current->parent;

            continue;
        }

        current = vfs_find_child(current, segment);

        if (current == NULL)
            return NULL;
    }

    return current;
}

/* Düğüm oluştur ve ekle */

int vfs_create(const char* path, vfs_node_type_t type)
{
    if (path == NULL || path[0] == '\0' || strcmp(path, "/") == 0)
        return GOROS_ERR_INVALID;

    const char* last_slash = strrchr(path, '/');
    char name[VFS_NAME_MAX];
    vfs_node_t* parent;

    if (last_slash == NULL)
    {
        parent = vfs_root_node;
        strncpy(name, path, VFS_NAME_MAX - 1);
        name[VFS_NAME_MAX - 1] = '\0';
    }
    else
    {
        strncpy(name, last_slash + 1, VFS_NAME_MAX - 1);
        name[VFS_NAME_MAX - 1] = '\0';

        if (last_slash == path)
        {
            parent = vfs_root_node;
        }
        else
        {
            char parent_path[VFS_PATH_MAX];
            size_t length = (size_t)(last_slash - path);

            if (length >= sizeof(parent_path))
                return GOROS_ERR_INVALID;

            memcpy(parent_path, path, length);
            parent_path[length] = '\0';
            parent = vfs_lookup(parent_path);
        }
    }

    if (parent == NULL || parent->type != VFS_TYPE_DIRECTORY)
        return GOROS_ERR_NOT_FOUND;

    if (!vfs_name_valid(name))
        return GOROS_ERR_INVALID;

    if (vfs_find_child(parent, name) != NULL)
        return GOROS_ERR_EXISTS;

    if (parent->fs != NULL && parent->fs->create != NULL)
        return parent->fs->create(parent, name, type);

    vfs_node_t* node = vfs_alloc_node(name, type);

    if (node == NULL)
        return GOROS_ERR_NOMEM;

    int result = vfs_add_child(parent, node);

    if (result != GOROS_OK)
        kfree(node);

    return result;
}

/* Düğüm sil */

int vfs_remove(const char* path)
{
    vfs_node_t* node = vfs_lookup(path);

    if (node == NULL)
        return GOROS_ERR_NOT_FOUND;

    if (node == vfs_root_node)
        return GOROS_ERR_INVALID;

    if (node->type == VFS_TYPE_DIRECTORY && node->children != NULL)
        return GOROS_ERR_BUSY;

    if (node->fs != NULL && node->fs->remove != NULL)
    {
        int backend_result = node->fs->remove(node);
        if (backend_result != GOROS_OK)
            return backend_result;
    }

    vfs_node_t* parent = node->parent;

    if (parent != NULL)
    {
        if (parent->children == node)
        {
            parent->children = node->next;
        }
        else
        {
            vfs_node_t* previous = parent->children;

            while (previous != NULL && previous->next != node)
                previous = previous->next;

            if (previous != NULL)
                previous->next = node->next;
        }
    }

    if (node->fs == NULL && node->data != NULL)
        kfree(node->data);

    kfree(node);
    return GOROS_OK;
}

/* Dosya oku */

int vfs_read(vfs_node_t* node, void* buffer, size_t size, uint64_t offset)
{
    if (node == NULL || buffer == NULL || node->type != VFS_TYPE_FILE)
        return GOROS_ERR_INVALID;

    if (node->fs != NULL && node->fs->read != NULL)
        return node->fs->read(node, buffer, size, offset);

    if (offset >= node->size)
        return 0;

    size_t available = (size_t)(node->size - offset);
    size_t to_read = GOROS_MIN(size, available);

    if (node->data != NULL)
        memcpy(buffer, (uint8_t*)node->data + offset, to_read);

    return (int)to_read;
}

/* Dosya yaz */

int vfs_write(vfs_node_t* node, const void* buffer, size_t size, uint64_t offset)
{
    if (node == NULL || buffer == NULL || node->type != VFS_TYPE_FILE)
        return GOROS_ERR_INVALID;

    if (node->fs != NULL && node->fs->write != NULL)
        return node->fs->write(node, buffer, size, offset);

    uint64_t required = offset + size;

    if (required > node->capacity)
    {
        uint64_t new_capacity = node->capacity * 2;

        if (new_capacity < 64)
            new_capacity = 64;

        if (new_capacity < required)
            new_capacity = required;

        uint8_t* new_data = (uint8_t*)krealloc(node->data, (size_t)new_capacity);

        if (new_data == NULL)
            return GOROS_ERR_NOMEM;

        if (new_capacity > node->capacity)
            memset(new_data + node->capacity, 0, (size_t)(new_capacity - node->capacity));

        node->data = new_data;
        node->capacity = new_capacity;
    }

    memcpy((uint8_t*)node->data + offset, buffer, size);

    if (required > node->size)
        node->size = required;

    return (int)size;
}

int vfs_mkdir(const char* path)
{
    return vfs_create(path, VFS_TYPE_DIRECTORY);
}

int vfs_touch(const char* path)
{
    return vfs_create(path, VFS_TYPE_FILE);
}

/* Dosya bilgisi */

int vfs_stat(const char* path, vfs_stat_t* stat)
{
    if (stat == NULL)
        return GOROS_ERR_INVALID;

    vfs_node_t* node = vfs_lookup(path);

    if (node == NULL)
        return GOROS_ERR_NOT_FOUND;

    memset(stat, 0, sizeof(*stat));
    strncpy(stat->name, node->name, VFS_NAME_MAX - 1);
    stat->type = node->type;
    stat->size = node->size;
    stat->flags = node->flags;
    return GOROS_OK;
}

/* Dizin listele */

int vfs_list(const char* path, vfs_node_t** out, size_t max)
{
    if (out == NULL)
        return GOROS_ERR_INVALID;

    vfs_node_t* node = vfs_lookup(path);

    if (node == NULL)
        return GOROS_ERR_NOT_FOUND;

    if (node->type != VFS_TYPE_DIRECTORY)
        return GOROS_ERR_INVALID;

    size_t count = 0;

    for (vfs_node_t* child = node->children; child != NULL && count < max; child = child->next)
        out[count++] = child;

    return (int)count;
}

/* Dosya sistemi kaydı */

int vfs_register_filesystem(const vfs_filesystem_t* fs)
{
    if (fs == NULL || fs->name == NULL || fs->mount == NULL)
        return GOROS_ERR_INVALID;

    if (vfs_find_filesystem(fs->name) != NULL)
        return GOROS_ERR_EXISTS;

    if (vfs_filesystem_count >= VFS_MAX_FILESYSTEMS)
        return GOROS_ERR_FULL;

    vfs_filesystems[vfs_filesystem_count++] = fs;
    return GOROS_OK;
}

const vfs_filesystem_t* vfs_find_filesystem(const char* name)
{
    if (name == NULL)
        return NULL;

    for (uint32_t i = 0; i < vfs_filesystem_count; i++)
    {
        if (strcmp(vfs_filesystems[i]->name, name) == 0)
            return vfs_filesystems[i];
    }

    return NULL;
}

/* Dosya sistemi bağla */

int vfs_mount(const char* fs_name, const char* device, const char* mountpoint)
{
    const vfs_filesystem_t* fs = vfs_find_filesystem(fs_name);

    if (fs == NULL)
        return GOROS_ERR_NOT_FOUND;

    if (mountpoint == NULL || mountpoint[0] != '/')
        return GOROS_ERR_INVALID;

    vfs_node_t* node = vfs_lookup(mountpoint);

    if (node == NULL)
    {
        int result = vfs_create(mountpoint, VFS_TYPE_DIRECTORY);

        if (result != GOROS_OK)
            return result;

        node = vfs_lookup(mountpoint);
    }

    if (node == NULL || node->type != VFS_TYPE_DIRECTORY)
        return GOROS_ERR_INVALID;

    return fs->mount(device, mountpoint);
}

vfs_node_t* vfs_root(void)
{
    return vfs_root_node;
}

/* VFS başlat */

void vfs_initialize(void)
{
    vfs_root_node = vfs_alloc_node("/", VFS_TYPE_DIRECTORY);
    vfs_filesystem_count = 0;
    memset(vfs_filesystems, 0, sizeof(vfs_filesystems));

    if (vfs_root_node == NULL)
        panic("VFS: kok dugumu olusturulamadi");

    const vfs_filesystem_t* fs;

    fat32_initialize();
    gfs_initialize();
    iso9660_initialize();

    fs = fat32_get_filesystem();

    if (fs != NULL)
        vfs_register_filesystem(fs);

    fs = gfs_get_filesystem();

    if (fs != NULL)
        vfs_register_filesystem(fs);

    fs = iso9660_get_filesystem();

    if (fs != NULL)
        vfs_register_filesystem(fs);
}
