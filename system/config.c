#include "kernel.h"

/* GOROS Sistem Yapılandırması (Anahtar-Değer) */

#define CONFIG_MAX_ENTRIES 64
#define CONFIG_KEY_MAX     64
#define CONFIG_VALUE_MAX   128

typedef struct
{
    char key[CONFIG_KEY_MAX];
    char value[CONFIG_VALUE_MAX];
    int used;
} config_entry_t;

static config_entry_t config_entries[CONFIG_MAX_ENTRIES];
static uint32_t config_entry_count = 0;

static int config_find_index(const char* key)
{
    if (key == NULL)
        return -1;

    for (uint32_t i = 0; i < CONFIG_MAX_ENTRIES; i++)
    {
        if (config_entries[i].used && strcmp(config_entries[i].key, key) == 0)
            return (int)i;
    }

    return -1;
}

/* Yapılandırmayı başlat */

void config_initialize(void)
{
    memset(config_entries, 0, sizeof(config_entries));
    config_entry_count = 0;

    config_set("kernel.name", GOROS_KERNEL_NAME);
    config_set("kernel.version", GOROS_KERNEL_VERSION);
    config_set("kernel.arch", GOROS_KERNEL_ARCH);
    config_set("system.hostname", "goros");
    config_set("system.loglevel", "info");
    config_set("system.theme", "light");
    config_set("system.locale", "tr_TR");
    config_set("scheduler.hz", "1000");
    config_set("memory.heap_kb", "4096");
    config_set("display.width", "1024");
    config_set("display.height", "768");
    config_set("display.scale", "100");
    config_set("display.bpp", "32");
    config_set("display.address", "0");
    config_set("gui.taskbar_height", "36");
}

/* Değer yaz */

int config_set(const char* key, const char* value)
{
    if (key == NULL || value == NULL || key[0] == '\0')
        return GOROS_ERR_INVALID;

    int index = config_find_index(key);

    if (index >= 0)
    {
        strncpy(config_entries[index].value, value, CONFIG_VALUE_MAX - 1);
        config_entries[index].value[CONFIG_VALUE_MAX - 1] = '\0';
        return GOROS_OK;
    }

    if (config_entry_count >= CONFIG_MAX_ENTRIES)
        return GOROS_ERR_FULL;

    for (uint32_t i = 0; i < CONFIG_MAX_ENTRIES; i++)
    {
        if (!config_entries[i].used)
        {
            config_entries[i].used = 1;
            strncpy(config_entries[i].key, key, CONFIG_KEY_MAX - 1);
            config_entries[i].key[CONFIG_KEY_MAX - 1] = '\0';
            strncpy(config_entries[i].value, value, CONFIG_VALUE_MAX - 1);
            config_entries[i].value[CONFIG_VALUE_MAX - 1] = '\0';
            config_entry_count++;
            return GOROS_OK;
        }
    }

    return GOROS_ERR_FULL;
}


#define DISPLAY_CONFIG_MAGIC 0x47444346U
#define DISPLAY_CONFIG_VERSION 1U

typedef struct
{
    uint32_t magic;
    uint32_t version;
    uint32_t width;
    uint32_t height;
    uint32_t scale;
} display_config_file_t;

static const char* display_config_path(void)
{
    return vfs_lookup("/C/Users/GOROS") != NULL
               ? "/C/Users/GOROS/.goros_display"
               : "/Home/.goros_display";
}

static int display_config_valid(const display_config_file_t* saved)
{
    if (saved == NULL || saved->magic != DISPLAY_CONFIG_MAGIC ||
        saved->version != DISPLAY_CONFIG_VERSION)
        return 0;

    int mode_ok = (saved->width == 640 && saved->height == 480) ||
                  (saved->width == 800 && saved->height == 600) ||
                  (saved->width == 1024 && saved->height == 768) ||
                  (saved->width == 1280 && saved->height == 720) ||
                  (saved->width == 1280 && saved->height == 800) ||
                  (saved->width == 1366 && saved->height == 768) ||
                  (saved->width == 1440 && saved->height == 900) ||
                  (saved->width == 1600 && saved->height == 900) ||
                  (saved->width == 1680 && saved->height == 1050) ||
                  (saved->width == 1920 && saved->height == 1080);
    return mode_ok && (saved->scale == 100 || saved->scale == 125 || saved->scale == 150);
}

void config_load_persisted(void)
{
    const char* path = display_config_path();
    vfs_node_t* file = vfs_lookup(path);
    if (file == NULL || file->type != VFS_TYPE_FILE ||
        file->size < sizeof(display_config_file_t))
        return;

    display_config_file_t saved;
    memset(&saved, 0, sizeof(saved));
    if (vfs_read(file, &saved, sizeof(saved), 0) != (int)sizeof(saved) ||
        !display_config_valid(&saved))
        return;

    char value[16];
    snprintf(value, sizeof(value), "%u", saved.width);
    config_set("display.width", value);
    snprintf(value, sizeof(value), "%u", saved.height);
    config_set("display.height", value);
    snprintf(value, sizeof(value), "%u", saved.scale);
    config_set("display.scale", value);
    log_info("Goruntu ayarlari diskten yuklendi: %ux%u, olcek %u%%",
             saved.width, saved.height, saved.scale);
}

void config_save_persisted(void)
{
    display_config_file_t saved =
    {
        DISPLAY_CONFIG_MAGIC,
        DISPLAY_CONFIG_VERSION,
        (uint32_t)config_get_int("display.width", 1024),
        (uint32_t)config_get_int("display.height", 768),
        (uint32_t)config_get_int("display.scale", 100)
    };
    if (!display_config_valid(&saved))
        return;

    const char* path = display_config_path();
    vfs_node_t* file = vfs_lookup(path);
    if (file == NULL)
    {
        if (vfs_touch(path) != GOROS_OK)
            return;
        file = vfs_lookup(path);
    }
    if (file != NULL && vfs_write(file, &saved, sizeof(saved), 0) == (int)sizeof(saved))
        log_info("Goruntu ayarlari diske kaydedildi");
}

/* Değer oku */

const char* config_get(const char* key, const char* default_value)
{
    int index = config_find_index(key);

    if (index < 0)
        return default_value;

    return config_entries[index].value;
}

int config_get_int(const char* key, int default_value)
{
    const char* value = config_get(key, NULL);

    if (value == NULL || value[0] == '\0')
        return default_value;

    int sign = 1;
    int result = 0;
    const char* p = value;

    if (*p == '-')
    {
        sign = -1;
        p++;
    }
    else if (*p == '+')
    {
        p++;
    }

    int digits = 0;

    while (*p >= '0' && *p <= '9')
    {
        result = result * 10 + (*p - '0');
        p++;
        digits++;
    }

    return (digits > 0) ? sign * result : default_value;
}

int config_get_bool(const char* key, int default_value)
{
    const char* value = config_get(key, NULL);

    if (value == NULL)
        return default_value;

    if (strcmp(value, "1") == 0 || strcmp(value, "true") == 0 ||
        strcmp(value, "yes") == 0 || strcmp(value, "on") == 0)
        return 1;

    if (strcmp(value, "0") == 0 || strcmp(value, "false") == 0 ||
        strcmp(value, "no") == 0 || strcmp(value, "off") == 0)
        return 0;

    return default_value;
}

uint32_t config_get_count(void)
{
    return config_entry_count;
}

const char* config_get_key(uint32_t index)
{
    uint32_t current = 0;

    for (uint32_t i = 0; i < CONFIG_MAX_ENTRIES; i++)
    {
        if (!config_entries[i].used)
            continue;

        if (current == index)
            return config_entries[i].key;

        current++;
    }

    return NULL;
}

const char* config_get_value(uint32_t index)
{
    uint32_t current = 0;

    for (uint32_t i = 0; i < CONFIG_MAX_ENTRIES; i++)
    {
        if (!config_entries[i].used)
            continue;

        if (current == index)
            return config_entries[i].value;

        current++;
    }

    return NULL;
}
