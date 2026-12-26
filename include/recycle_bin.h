#ifndef GOROS_RECYCLE_BIN_H
#define GOROS_RECYCLE_BIN_H

#include "types.h"
#include "filesystem.h"

/* GOROS 2.4 - Geri Donusum Kutusu (Recycle Bin) */

#define RECYCLE_BIN_DIR        "/C/RecycleBin"
#define RECYCLE_BIN_INDEX_PATH "/C/RecycleBin/index.db"
#define RECYCLE_BIN_MAX_ITEMS  64

typedef struct
{
    uint32_t id;
    int      used;
    char     name[VFS_NAME_MAX];
    char     orig_path[VFS_PATH_MAX];
    char     stored_name[VFS_NAME_MAX + 16];
    uint64_t size;
} recycle_entry_t;

void recycle_bin_initialize(void);
int  recycle_bin_delete_file(const char* path);
int  recycle_bin_restore(uint32_t active_index);
int  recycle_bin_delete_permanent(uint32_t active_index);
int  recycle_bin_empty(void);
uint32_t recycle_bin_get_count(void);
const recycle_entry_t* recycle_bin_get_entry(uint32_t active_index);

#endif /* GOROS_RECYCLE_BIN_H */
