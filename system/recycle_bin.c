#include "kernel.h"
#include "recycle_bin.h"

/* GOROS 2.4 - Geri Donusum Kutusu (Recycle Bin)
 *
 * Silinen dosyalar /C/RecycleBin altina tasinir ve index.db icinde
 * orijinal yollari saklanir.
 *
 * Duzeltmeler:
 *  - rb_save_index() artik index.db dosyasini yeniden olusturur (truncation),
 *    boylece kutu bosaltildiginda veya oge silindiginde eski kayitlar hortlamaz.
 *  - rb_copy_file() 4 KB parcali kopyalama yapar (buyuk dosyalarda OOM olmaz).
 *  - Dolu klasorler de ozyinelemeli (recursive) olarak temizlenebilir.
 *  - recycle_bin_empty() index'teki kayitlara ek olarak klasorde kalmis
 *    sahipsiz (orphan) dosyalari da temizler.
 */

#define RB_COPY_CHUNK_SIZE 4096U

static recycle_entry_t entries[RECYCLE_BIN_MAX_ITEMS];
static uint32_t next_id = 1;
static int initialized = 0;

static void rb_ensure_dir(void)
{
    if (vfs_lookup(RECYCLE_BIN_DIR) == NULL)
        (void)vfs_mkdir(RECYCLE_BIN_DIR);
}

static void rb_save_index(void)
{
    rb_ensure_dir();

    /* Eski index.db dosyasini kaldirip sifirdan olustur (uzunluk kisalmasinda eski bayt kalmasin). */
    if (vfs_lookup(RECYCLE_BIN_INDEX_PATH) != NULL)
        (void)vfs_remove(RECYCLE_BIN_INDEX_PATH);

    char buf[8192];
    size_t used = 0;
    buf[0] = '\0';

    for (uint32_t i = 0; i < RECYCLE_BIN_MAX_ITEMS; i++)
    {
        if (!entries[i].used)
            continue;
        int w = snprintf(buf + used, sizeof(buf) - used,
                         "%u|%s|%s|%s|%llu\n",
                         entries[i].id,
                         entries[i].name,
                         entries[i].orig_path,
                         entries[i].stored_name,
                         (unsigned long long)entries[i].size);
        if (w <= 0 || used + (size_t)w >= sizeof(buf))
            break;
        used += (size_t)w;
    }

    if (used == 0)
        return; /* Kutu bos: index.db temizlenmis halde kalir. */

    if (vfs_create(RECYCLE_BIN_INDEX_PATH, VFS_TYPE_FILE) != GOROS_OK)
    {
        log_error("recycle_bin: index.db olusturulamadi");
        return;
    }
    vfs_node_t* idx = vfs_lookup(RECYCLE_BIN_INDEX_PATH);
    if (idx != NULL)
        (void)vfs_write(idx, buf, used, 0);
}

static int rb_copy_file(const char* src_path, const char* dst_path, uint64_t* out_size)
{
    vfs_node_t* src = vfs_lookup(src_path);
    if (src == NULL || src->type != VFS_TYPE_FILE)
        return GOROS_ERR_NOT_FOUND;

    if (vfs_lookup(dst_path) != NULL)
    {
        int rrc = vfs_remove(dst_path);
        if (rrc != GOROS_OK)
            log_warn("recycle_bin: hedef uzerine yazmadan once silinemedi (%s, rc=%d)", dst_path, rrc);
    }

    int crc = vfs_create(dst_path, VFS_TYPE_FILE);
    if (crc != GOROS_OK)
        return crc;

    vfs_node_t* dst = vfs_lookup(dst_path);
    if (dst == NULL)
        return GOROS_ERR_IO;

    uint64_t size = src->size;
    if (size > 0)
    {
        uint8_t* chunk = (uint8_t*)kmalloc(RB_COPY_CHUNK_SIZE);
        if (chunk == NULL)
        {
            (void)vfs_remove(dst_path);
            return GOROS_ERR_NOMEM;
        }
        uint64_t offset = 0;
        while (offset < size)
        {
            size_t want = (size_t)((size - offset > RB_COPY_CHUNK_SIZE)
                                       ? RB_COPY_CHUNK_SIZE : (size - offset));
            int rd = vfs_read(src, chunk, want, offset);
            if (rd <= 0)
            {
                kfree(chunk);
                (void)vfs_remove(dst_path);
                return GOROS_ERR_IO;
            }
            int wr = vfs_write(dst, chunk, (size_t)rd, offset);
            if (wr < rd)
            {
                kfree(chunk);
                (void)vfs_remove(dst_path);
                return GOROS_ERR_IO;
            }
            offset += (uint64_t)rd;
        }
        kfree(chunk);
    }

    if (out_size != NULL)
        *out_size = size;
    return GOROS_OK;
}

static int rb_remove_recursive(const char* path, int depth)
{
    if (depth > 8) return GOROS_ERR_FULL;
    vfs_node_t* node = vfs_lookup(path);
    if (node == NULL) return GOROS_ERR_NOT_FOUND;

    if (node->type == VFS_TYPE_DIRECTORY)
    {
        vfs_node_t* children[32];
        for (;;)
        {
            int cnt = vfs_list(path, children, 32);
            if (cnt <= 0) break;
            for (int i = 0; i < cnt; i++)
            {
                char child_path[VFS_PATH_MAX];
                if (strcmp(path, "/") == 0)
                    snprintf(child_path, sizeof(child_path), "/%s", children[i]->name);
                else
                    snprintf(child_path, sizeof(child_path), "%s/%s", path, children[i]->name);
                (void)rb_remove_recursive(child_path, depth + 1);
            }
        }
    }
    return vfs_remove(path);
}

static const char* rb_basename(const char* path)
{
    const char* last = path;
    for (const char* p = path; *p != '\0'; p++)
        if (*p == '/') last = p + 1;
    return last;
}

static void rb_sanitize_name(const char* src, char* dst, size_t dst_size)
{
    size_t j = 0;
    for (size_t i = 0; src[i] != '\0' && j + 1 < dst_size; i++)
    {
        char c = src[i];
        if (c == '/' || c == '\\' || c == '|' || c == ':' || c == '*' ||
            c == '?' || c == '"' || c == '<' || c == '>')
            c = '_';
        dst[j++] = c;
    }
    dst[j] = '\0';
}

static void rb_load_index(void)
{
    vfs_node_t* idx = vfs_lookup(RECYCLE_BIN_INDEX_PATH);
    if (idx == NULL || idx->size == 0)
        return;

    size_t read_sz = (size_t)(idx->size < 8191 ? idx->size : 8191);
    char* buf = (char*)kcalloc(1, read_sz + 1);
    if (buf == NULL)
        return;

    int rd = vfs_read(idx, buf, read_sz, 0);
    if (rd <= 0) { kfree(buf); return; }
    buf[rd] = '\0';

    char* line = buf;
    uint32_t slot = 0;
    while (*line != '\0' && slot < RECYCLE_BIN_MAX_ITEMS)
    {
        char* nl = line;
        while (*nl != '\0' && *nl != '\n' && *nl != '\r') nl++;
        char saved = *nl;
        *nl = '\0';

        if (line[0] != '\0')
        {
            char* p1 = line;
            char* p2 = NULL; char* p3 = NULL; char* p4 = NULL; char* p5 = NULL;
            for (char* q = p1; *q != '\0'; q++)
            {
                if (*q == '|')
                {
                    *q = '\0';
                    if (p2 == NULL) p2 = q + 1;
                    else if (p3 == NULL) p3 = q + 1;
                    else if (p4 == NULL) p4 = q + 1;
                    else if (p5 == NULL) p5 = q + 1;
                }
            }
            if (p2 && p3 && p4 && p5 && p4[0] != '\0')
            {
                recycle_entry_t* e = &entries[slot++];
                memset(e, 0, sizeof(*e));
                e->used = 1;
                uint32_t id = 0;
                for (const char* q = p1; *q >= '0' && *q <= '9'; q++)
                    id = id * 10 + (uint32_t)(*q - '0');
                e->id = id;
                if (id >= next_id) next_id = id + 1;
                strncpy(e->name, p2, sizeof(e->name) - 1);
                strncpy(e->orig_path, p3, sizeof(e->orig_path) - 1);
                strncpy(e->stored_name, p4, sizeof(e->stored_name) - 1);
                uint64_t sz = 0;
                for (const char* q = p5; *q >= '0' && *q <= '9'; q++)
                    sz = sz * 10 + (uint64_t)(*q - '0');
                e->size = sz;
            }
        }

        if (saved == '\0') break;
        line = nl + 1;
        while (*line == '\r' || *line == '\n') line++;
    }

    kfree(buf);
}

void recycle_bin_initialize(void)
{
    if (initialized) return;
    initialized = 1;
    memset(entries, 0, sizeof(entries));
    rb_ensure_dir();
    rb_load_index();
    log_info("recycle_bin: hazir (%u oge)", recycle_bin_get_count());
}

static int rb_find_free_slot(void)
{
    for (int i = 0; i < RECYCLE_BIN_MAX_ITEMS; i++)
        if (!entries[i].used) return i;
    return -1;
}

static int rb_slot_for_active(uint32_t active_index)
{
    uint32_t seen = 0;
    for (int i = 0; i < RECYCLE_BIN_MAX_ITEMS; i++)
    {
        if (!entries[i].used) continue;
        if (seen == active_index) return i;
        seen++;
    }
    return -1;
}

int recycle_bin_delete_file(const char* path)
{
    if (!initialized) recycle_bin_initialize();
    if (path == NULL || path[0] == '\0')
        return GOROS_ERR_INVALID;

    /* Zaten geri donusum kutusundaysa direkt kalici sil */
    if (strncmp(path, RECYCLE_BIN_DIR, strlen(RECYCLE_BIN_DIR)) == 0)
        return rb_remove_recursive(path, 0);

    vfs_node_t* node = vfs_lookup(path);
    if (node == NULL)
        return GOROS_ERR_NOT_FOUND;

    if (node->type == VFS_TYPE_DIRECTORY)
        return rb_remove_recursive(path, 0);

    int slot = rb_find_free_slot();
    if (slot < 0)
        return GOROS_ERR_NOMEM;

    rb_ensure_dir();
    const char* name = rb_basename(path);
    char safe_name[VFS_NAME_MAX];
    rb_sanitize_name(name, safe_name, sizeof(safe_name));
    if (safe_name[0] == '\0') strcpy(safe_name, "dosya");

    uint32_t id = next_id++;
    char stored_name[VFS_NAME_MAX + 16];
    char stored_path[VFS_PATH_MAX];
    snprintf(stored_name, sizeof(stored_name), "rb_%u_%s", id, safe_name);
    snprintf(stored_path, sizeof(stored_path), "%s/%s", RECYCLE_BIN_DIR, stored_name);

    uint64_t size = 0;
    int rc = rb_copy_file(path, stored_path, &size);
    if (rc != GOROS_OK)
    {
        log_error("recycle_bin: kopyalama basarisiz (%s -> %s, rc=%d)", path, stored_path, rc);
        return rc;
    }

    rc = vfs_remove(path);
    if (rc != GOROS_OK)
    {
        log_error("recycle_bin: kaynak silinemedi (%s, rc=%d)", path, rc);
        (void)vfs_remove(stored_path);
        return rc;
    }

    recycle_entry_t* e = &entries[slot];
    memset(e, 0, sizeof(*e));
    e->used = 1;
    e->id = id;
    strncpy(e->name, name, sizeof(e->name) - 1);
    strncpy(e->orig_path, path, sizeof(e->orig_path) - 1);
    strncpy(e->stored_name, stored_name, sizeof(e->stored_name) - 1);
    e->size = size;

    rb_save_index();
    log_info("recycle_bin: '%s' geri donusum kutusuna tasindi", path);
    return GOROS_OK;
}

int recycle_bin_restore(uint32_t active_index)
{
    if (!initialized) recycle_bin_initialize();
    int slot = rb_slot_for_active(active_index);
    if (slot < 0)
        return GOROS_ERR_NOT_FOUND;

    recycle_entry_t* e = &entries[slot];
    char stored_path[VFS_PATH_MAX];
    snprintf(stored_path, sizeof(stored_path), "%s/%s", RECYCLE_BIN_DIR, e->stored_name);

    uint64_t size = 0;
    int rc = rb_copy_file(stored_path, e->orig_path, &size);
    if (rc != GOROS_OK)
        return rc;

    (void)vfs_remove(stored_path);
    log_info("recycle_bin: '%s' geri yuklendi", e->orig_path);
    e->used = 0;
    rb_save_index();
    return GOROS_OK;
}

int recycle_bin_delete_permanent(uint32_t active_index)
{
    if (!initialized) recycle_bin_initialize();
    int slot = rb_slot_for_active(active_index);
    if (slot < 0)
        return GOROS_ERR_NOT_FOUND;

    recycle_entry_t* e = &entries[slot];
    char stored_path[VFS_PATH_MAX];
    snprintf(stored_path, sizeof(stored_path), "%s/%s", RECYCLE_BIN_DIR, e->stored_name);

    (void)vfs_remove(stored_path);
    log_info("recycle_bin: '%s' kalici olarak silindi", e->name);
    e->used = 0;
    rb_save_index();
    return GOROS_OK;
}

int recycle_bin_empty(void)
{
    if (!initialized) recycle_bin_initialize();

    for (int i = 0; i < RECYCLE_BIN_MAX_ITEMS; i++)
    {
        if (!entries[i].used) continue;
        char stored_path[VFS_PATH_MAX];
        snprintf(stored_path, sizeof(stored_path), "%s/%s", RECYCLE_BIN_DIR, entries[i].stored_name);
        (void)rb_remove_recursive(stored_path, 0);
        entries[i].used = 0;
    }

    /* Klasorde kalmis sahipsiz dosyalari da supur */
    vfs_node_t* orphans[64];
    int cnt = vfs_list(RECYCLE_BIN_DIR, orphans, 64);
    for (int i = 0; i < cnt; i++)
    {
        char op[VFS_PATH_MAX];
        snprintf(op, sizeof(op), "%s/%s", RECYCLE_BIN_DIR, orphans[i]->name);
        (void)rb_remove_recursive(op, 0);
    }

    rb_save_index();
    log_info("recycle_bin: kutu tamamen bosaltildi");
    return GOROS_OK;
}

uint32_t recycle_bin_get_count(void)
{
    if (!initialized) recycle_bin_initialize();
    uint32_t count = 0;
    for (int i = 0; i < RECYCLE_BIN_MAX_ITEMS; i++)
        if (entries[i].used) count++;
    return count;
}

const recycle_entry_t* recycle_bin_get_entry(uint32_t active_index)
{
    if (!initialized) recycle_bin_initialize();
    int slot = rb_slot_for_active(active_index);
    if (slot < 0) return NULL;
    return &entries[slot];
}
