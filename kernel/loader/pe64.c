#include "kernel.h"
#include "pe64.h"
#include "win32.h"
#include "clr.h"

/* GOROS 2.4 - PE32+ (Windows x86_64 .exe / .dll) Tam Modul Yukleyici
 *
 * Ozellikler:
 *   - DOS/PE/COFF/OptionalHeader64/Section Table
 *   - Base Relocation (.reloc: DIR64, HIGHLOW, HIGH, LOW, HIGHADJ, ABSOLUTE)
 *   - Static + Delay Import cozumu (gercek VFS DLL'leri + yerlesik Win32 shim)
 *   - Export Directory (isim + ordinal + forwarder)
 *   - TLS Directory (.tls kopyalama ve DllMain geri cagirimlari)
 *   - Ozyinelemeli DLL bagimlilik yukleme, DllMain(DLL_PROCESS_ATTACH/DETACH)
 *   - PEB/TEB ve GS_BASE yonetimi, Windows x64 ms_abi giris noktasi
 */

#define WIN32_MODULE_MAX       48
#define WIN32_MODULE_BASE      0x00800000ULL   /* 8 MiB: PE modulleri */
#define WIN32_MODULE_LIMIT     0x01F00000ULL   /* 31 MiB: Win32 heap'e kadar */
#define WIN32_HEAP_BASE        0x02000000ULL   /* 32 MiB: Win32 heap */
#define WIN32_HEAP_SIZE        0x01800000ULL   /* 24 MiB */
#define WIN32_MODULE_ALIGN     0x00010000ULL

typedef int (__attribute__((ms_abi)) *pe64_dllmain_fn)(uint64_t hModule, uint32_t reason, void* reserved);
typedef int (__attribute__((ms_abi)) *pe64_entry_fn)(void);

static win32_module_t   modules[WIN32_MODULE_MAX];
static uint32_t         module_count = 0;
static uint64_t         module_next_base = WIN32_MODULE_BASE;

/* Windows initializes a dependency graph only after its imports are fixed.
 * Queue DLL entry points during recursive mapping and invoke them when the
 * outermost load completes, in dependency-first order. */
static uint32_t         pe64_load_depth = 0;
static win32_module_t*  pe64_pending_dll_init[WIN32_MODULE_MAX];
static uint32_t         pe64_pending_dll_init_count = 0;

static uint64_t pe_saved_rsp = 0;
static uint64_t pe_saved_rip = 0;
static uint64_t pe_saved_gs  = 0;
static int      pe_exit_code = 0;
static volatile int pe_running = 0;

static char ascii_lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static int cstr_ieq(const char* a, const char* b)
{
    if (a == NULL || b == NULL) return 0;
    while (*a && *b)
    {
        if (ascii_lower(*a) != ascii_lower(*b)) return 0;
        a++; b++;
    }
    return *a == '\0' && *b == '\0';
}

static void module_short_name(const char* path, char* out, size_t max)
{
    const char* base = path;
    for (const char* p = path; *p; p++)
    {
        if (*p == '/' || *p == '\\') base = p + 1;
    }
    size_t len = strlen(base);
    if (len >= max) len = max - 1;
    for (size_t i = 0; i < len; i++)
        out[i] = ascii_lower(base[i]);
    out[len] = '\0';

    /* ".dll" / ".exe" uzantisini kaldir (orn: kernel32.dll -> kernel32) */
    size_t n = strlen(out);
    if (n > 4 && cstr_ieq(out + n - 4, ".dll"))
        out[n - 4] = '\0';
    else if (n > 4 && cstr_ieq(out + n - 4, ".exe"))
        out[n - 4] = '\0';
}

win32_module_t* pe64_find_module(const char* name)
{
    if (name == NULL) return NULL;
    char short_name[64];
    module_short_name(name, short_name, sizeof(short_name));

    for (uint32_t i = 0; i < module_count; i++)
    {
        if (cstr_ieq(modules[i].name, short_name))
            return &modules[i];
    }
    return NULL;
}

win32_module_t* pe64_find_module_by_base(uint64_t base)
{
    if (base == 0) return NULL;
    for (uint32_t i = 0; i < module_count; i++)
    {
        if (modules[i].base == base)
            return &modules[i];
    }
    return NULL;
}

const char* win32_module_dir(void)
{
    return "/C/GorkNet";
}

void win32_exit_process_notify(int exit_code)
{
    pe_exit_code = exit_code;
    pe_running = 0;
    thread_t* self = thread_current();
    if (self != NULL) self->gs_base = 0;
    wrmsr(IA32_GS_BASE_MSR, pe_saved_gs);

    if (pe_saved_rip != 0)
    {
        __asm__ volatile(
            "movq %0, %%rsp\n\t"
            "jmp *%1\n\t"
            :
            : "r"(pe_saved_rsp), "r"(pe_saved_rip)
            : "memory"
        );
    }

    for (;;) { __asm__ volatile("hlt"); }
}

int pe64_validate(const uint8_t* data, size_t size)
{
    if (data == NULL || size < sizeof(IMAGE_DOS_HEADER))
        return GOROS_ERR_INVALID;

    const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)data;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE)
        return GOROS_ERR_INVALID;

    if (dos->e_lfanew <= 0 || (uint64_t)dos->e_lfanew + sizeof(IMAGE_NT_HEADERS64) > (uint64_t)size)
        return GOROS_ERR_INVALID;

    const IMAGE_NT_HEADERS64* nt = (const IMAGE_NT_HEADERS64*)(data + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE)
        return GOROS_ERR_INVALID;

    if (nt->FileHeader.Machine == IMAGE_FILE_MACHINE_I386)
    {
        log_error("pe64: 32-bit Windows PE (x86) desteklenmiyor; 64-bit x86_64 gerekli");
        return GOROS_ERR_UNSUPPORTED;
    }

    if (nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
    {
        log_error("pe64: desteklenmeyen PE mimarisi (machine=0x%x, magic=0x%x)",
                  nt->FileHeader.Machine, nt->OptionalHeader.Magic);
        return GOROS_ERR_UNSUPPORTED;
    }

    if (nt->FileHeader.NumberOfSections == 0 || nt->OptionalHeader.SizeOfImage == 0)
        return GOROS_ERR_INVALID;

    if (nt->OptionalHeader.NumberOfRvaAndSizes > IMAGE_DIRECTORY_ENTRY_COM_DESCRIPTOR &&
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_COM_DESCRIPTOR].VirtualAddress != 0)
    {
        return GOROS_ERR_UNSUPPORTED; /* CLR, pe64_exec icinde ayri ele alinir */
    }

    uint32_t ep_rva = nt->OptionalHeader.AddressOfEntryPoint;
    if (ep_rva != 0 && (ep_rva < nt->OptionalHeader.SizeOfHeaders ||
        ep_rva >= nt->OptionalHeader.SizeOfImage))
    {
        log_error("pe64: gecersiz AddressOfEntryPoint (0x%x)", ep_rva);
        return GOROS_ERR_INVALID;
    }

    return GOROS_OK;
}

static uint32_t pe64_apply_relocations(uint64_t load_base, uint64_t image_size,
                                       const IMAGE_DATA_DIRECTORY* reloc_dir, int64_t delta)
{
    if (delta == 0 || reloc_dir == NULL || reloc_dir->VirtualAddress == 0 || reloc_dir->Size == 0)
        return 0;

    if ((uint64_t)reloc_dir->VirtualAddress + reloc_dir->Size > image_size)
        return 0;

    uint32_t applied = 0;
    uint32_t offset = 0;
    const uint8_t* reloc_base = (const uint8_t*)(uintptr_t)(load_base + reloc_dir->VirtualAddress);

    while (offset + sizeof(IMAGE_BASE_RELOCATION) <= reloc_dir->Size)
    {
        const IMAGE_BASE_RELOCATION* block = (const IMAGE_BASE_RELOCATION*)(reloc_base + offset);
        if (block->SizeOfBlock < sizeof(IMAGE_BASE_RELOCATION) ||
            offset + block->SizeOfBlock > reloc_dir->Size)
            break;

        uint32_t count = (block->SizeOfBlock - (uint32_t)sizeof(IMAGE_BASE_RELOCATION)) / sizeof(uint16_t);
        const uint16_t* entries = (const uint16_t*)(block + 1);

        for (uint32_t i = 0; i < count; i++)
        {
            uint16_t type = entries[i] >> 12;
            uint16_t off  = entries[i] & 0x0FFF;
            uint64_t rva  = (uint64_t)block->VirtualAddress + off;

            if (type == IMAGE_REL_BASED_ABSOLUTE)
                continue;
            if (rva >= image_size)
                continue;

            if (type == IMAGE_REL_BASED_DIR64 && rva + 8 <= image_size)
            {
                uint64_t* p = (uint64_t*)(uintptr_t)(load_base + rva);
                *p = (uint64_t)((int64_t)(*p) + delta);
                applied++;
            }
            else if (type == IMAGE_REL_BASED_HIGHLOW && rva + 4 <= image_size)
            {
                uint32_t* p = (uint32_t*)(uintptr_t)(load_base + rva);
                *p = (uint32_t)((int64_t)(*p) + delta);
                applied++;
            }
            else if (type == IMAGE_REL_BASED_HIGH && rva + 2 <= image_size)
            {
                uint16_t* p = (uint16_t*)(uintptr_t)(load_base + rva);
                *p = (uint16_t)(*p + (uint16_t)(delta >> 16));
                applied++;
            }
            else if (type == IMAGE_REL_BASED_LOW && rva + 2 <= image_size)
            {
                uint16_t* p = (uint16_t*)(uintptr_t)(load_base + rva);
                *p = (uint16_t)(*p + (uint16_t)delta);
                applied++;
            }
        }
        offset += block->SizeOfBlock;
    }
    return applied;
}

/* Export tablosundan isim veya ordinal ile fonksiyon adresi bul */
uint64_t pe64_get_proc(win32_module_t* module, const char* func_name)
{
    if (module == NULL || module->base == 0 || module->export_dir_rva == 0)
        return 0;

    const uint8_t* img = (const uint8_t*)(uintptr_t)module->base;
    const IMAGE_EXPORT_DIRECTORY* exp =
        (const IMAGE_EXPORT_DIRECTORY*)(img + module->export_dir_rva);

    uint32_t* funcs = (uint32_t*)(img + exp->AddressOfFunctions);
    uint32_t* names = (uint32_t*)(img + exp->AddressOfNames);
    uint16_t* ords  = (uint16_t*)(img + exp->AddressOfNameOrdinals);

    uint32_t index = 0xFFFFFFFFU;

    if (func_name != NULL && func_name[0] == '#' && func_name[1] >= '0')
    {
        uint32_t ord = 0;
        for (const char* p = func_name + 1; *p; p++)
        {
            if (*p < '0' || *p > '9') break;
            ord = ord * 10 + (uint32_t)(*p - '0');
        }
        if (ord >= exp->Base && ord - exp->Base < exp->NumberOfFunctions)
            index = ord - exp->Base;
    }
    else if (func_name != NULL)
    {
        for (uint32_t i = 0; i < exp->NumberOfNames; i++)
        {
            const char* name = (const char*)(img + names[i]);
            if (strcmp(name, func_name) == 0)
            {
                index = ords[i];
                break;
            }
        }
    }
    else if (exp->NumberOfFunctions > 0)
    {
        index = 0;
    }

    if (index >= exp->NumberOfFunctions || exp->AddressOfFunctions == 0)
        return 0;

    uint32_t rva = funcs[index];
    if (rva == 0)
        return 0;

    /* Forwarder: RVA export dizininin icindeyse "DLL.Func" seklinde hedef */
    if (rva >= module->export_dir_rva &&
        rva < module->export_dir_rva + module->export_dir_size)
    {
        const char* fwd = (const char*)(img + rva);
        const char* dot = strchr(fwd, '.');
        if (dot == NULL) return 0;
        size_t dll_len = (size_t)(dot - fwd);
        char dll[96];
        if (dll_len >= sizeof(dll)) return 0;
        memcpy(dll, fwd, dll_len);
        dll[dll_len] = '\0';
        return pe64_resolve_export(dll, dot + 1);
    }

    return module->base + rva;
}

/* Eksik import icin guvenli stub (NULL'a atlamayi onler) */
#define WIN32_STUB_MAX 256
static uint64_t missing_stubs[WIN32_STUB_MAX];
static uint32_t missing_stub_count = 0;

static int64_t MSABI win32_missing_import_stub(void)
{
    log_warn("win32: cozulemeyen bir API cagirildi (stub=0)");
    win32_set_last_error(ERROR_PROC_NOT_FOUND);
    return 0;
}

static uint64_t get_missing_stub(void)
{
    if (missing_stub_count == 0)
    {
        for (uint32_t i = 0; i < WIN32_STUB_MAX; i++)
            missing_stubs[i] = (uint64_t)(uintptr_t)win32_missing_import_stub;
        missing_stub_count = WIN32_STUB_MAX;
    }
    static uint32_t pos = 0;
    uint64_t addr = missing_stubs[pos];
    pos = (pos + 1) % WIN32_STUB_MAX;
    return addr;
}

static uint64_t pe64_resolve_symbol(const char* dll_name, const char* func_name)
{
    /* 1) Yerlesik Win32 API shim katmani */
    uint64_t builtin = win32_resolve_import(dll_name, func_name);
    if (builtin != 0)
        return builtin;

    /* 2) Bellekte yuklu gercek DLL modulleri */
    win32_module_t* mod = pe64_find_module(dll_name);
    if (mod != NULL)
    {
        uint64_t addr = pe64_get_proc(mod, func_name);
        if (addr != 0) return addr;
    }

    /* 3) Diskteki DLL'i yukle ve tekrar dene (yerlesik shim DLL'leri haric) */
    if (!win32_is_builtin_dll(dll_name) &&
        pe64_load_module(dll_name, 1, &mod) == GOROS_OK && mod != NULL)
    {
        uint64_t addr = pe64_get_proc(mod, func_name);
        if (addr != 0) return addr;
    }

    log_warn("pe64: import cozulemedi: %s!%s",
             (dll_name != NULL) ? dll_name : "?",
             (func_name != NULL) ? func_name : "?");
    return 0;
}

uint64_t pe64_resolve_export(const char* dll_name, const char* func_name)
{
    uint64_t addr = pe64_resolve_symbol(dll_name, func_name);
    return (addr != 0) ? addr : get_missing_stub();
}

static void pe64_resolve_thunk_array(uint64_t base, uint64_t image_size,
                                     uint32_t ilt_rva, uint32_t iat_rva,
                                     const char* dll_name, uint32_t* resolved)
{
    if (ilt_rva >= image_size || iat_rva >= image_size)
        return;

    const uint64_t* ilt = (const uint64_t*)(uintptr_t)(base + ilt_rva);
    uint64_t* iat       = (uint64_t*)(uintptr_t)(base + iat_rva);

    for (uint32_t i = 0; iat_rva + (uint64_t)(i + 1) * 8 <= image_size; i++)
    {
        uint64_t entry = ilt[i];
        if (entry == 0) break;
        /* Diskteki PE dosyalarinda ILT ve IAT ilk yuklemede ayni RVA'lari
         * icerebilir. Esitlik, thunk'in cozuldugu anlamina GELMEZ; aksi halde
         * IAT ham RVA olarak kalir ve DllMain yanlis adrese dallanir. */

        if (entry & IMAGE_ORDINAL_FLAG64)
        {
            char ordinal_name[24];
            snprintf(ordinal_name, sizeof(ordinal_name), "#%llu",
                     (unsigned long long)(entry & 0xFFFFULL));
            iat[i] = pe64_resolve_export(dll_name, ordinal_name);
            (*resolved)++;
            continue;
        }

        if (entry + 3 >= image_size) break;
        const char* func_name = (const char*)(uintptr_t)(base + entry + 2);
        iat[i] = pe64_resolve_export(dll_name, func_name);
        (*resolved)++;
    }
}

static uint32_t pe64_resolve_imports(uint64_t base, uint64_t image_size,
                                     const IMAGE_DATA_DIRECTORY* imp_dir,
                                     const char* importer_dir)
{
    if (imp_dir == NULL || imp_dir->VirtualAddress == 0 || imp_dir->Size == 0)
        return 0;
    if ((uint64_t)imp_dir->VirtualAddress + sizeof(IMAGE_IMPORT_DESCRIPTOR) > image_size)
        return 0;

    uint32_t resolved = 0;
    const IMAGE_IMPORT_DESCRIPTOR* desc =
        (const IMAGE_IMPORT_DESCRIPTOR*)(uintptr_t)(base + imp_dir->VirtualAddress);

    while (desc->Name != 0)
    {
        if (desc->Name >= image_size || desc->FirstThunk >= image_size)
            break;

        const char* dll_name = (const char*)(uintptr_t)(base + desc->Name);
        uint32_t ilt_rva = (desc->OriginalFirstThunk != 0) ? desc->OriginalFirstThunk : desc->FirstThunk;

        /* Bagimli DLL'i yukle (DllMain cagrilir); shim DLL'ler yerlesik oldugu icin
         * disk aramasi yapilmadan once pe64_resolve_symbol tarafindan ele alinir. */
        if (!win32_is_builtin_dll(dll_name) &&
            pe64_find_module(dll_name) == NULL)
        {
            char dll_path[256];
            if (importer_dir != NULL && importer_dir[0] != '\0')
                snprintf(dll_path, sizeof(dll_path), "%s/%s", importer_dir, dll_name);
            else
                snprintf(dll_path, sizeof(dll_path), "%s/%s", win32_module_dir(), dll_name);

            win32_module_t* dep = NULL;
            int rc = pe64_load_module(dll_path, 1, &dep);
            if (rc != GOROS_OK)
            {
                /* Yerlesik api-ms-win-crt / system DLL adlarindan uzantiyi ayirip tekrar dene */
                char alt[256];
                snprintf(alt, sizeof(alt), "%s/%s.dll", win32_module_dir(), dll_name);
                rc = pe64_load_module(alt, 1, &dep);
            }
            (void)rc;
        }

        pe64_resolve_thunk_array(base, image_size, ilt_rva, desc->FirstThunk,
                                 dll_name, &resolved);
        desc++;
    }
    return resolved;
}

static uint32_t pe64_resolve_delay_imports(uint64_t base, uint64_t image_size,
                                           const IMAGE_DATA_DIRECTORY* delay_dir,
                                           const IMAGE_DATA_DIRECTORY* imp_dir)
{
    if (delay_dir == NULL || delay_dir->VirtualAddress == 0 || delay_dir->Size == 0)
        return 0;
    if ((uint64_t)delay_dir->VirtualAddress + sizeof(IMAGE_DELAYLOAD_DESCRIPTOR) > image_size)
        return 0;

    uint32_t resolved = 0;
    const IMAGE_DELAYLOAD_DESCRIPTOR* desc =
        (const IMAGE_DELAYLOAD_DESCRIPTOR*)(uintptr_t)(base + delay_dir->VirtualAddress);
    (void)imp_dir;

    while (desc->szName != 0)
    {
        if (desc->szName >= image_size || desc->pIAT >= image_size)
            break;
        const char* dll_name = (const char*)(uintptr_t)(base + desc->szName);
        uint32_t int_rva = desc->pINT ? desc->pINT : desc->pIAT;
        pe64_resolve_thunk_array(base, image_size, int_rva, desc->pIAT, dll_name, &resolved);
        desc++;
    }
    return resolved;
}

static uint32_t pe64_init_tls(uint64_t base, uint64_t image_size,
                              const IMAGE_DATA_DIRECTORY* tls_dir)
{
    if (tls_dir == NULL || tls_dir->VirtualAddress == 0 || tls_dir->Size == 0)
        return 0;
    if ((uint64_t)tls_dir->VirtualAddress + sizeof(IMAGE_TLS_DIRECTORY64) > image_size)
        return 0;

    const IMAGE_TLS_DIRECTORY64* tls =
        (const IMAGE_TLS_DIRECTORY64*)(uintptr_t)(base + tls_dir->VirtualAddress);

    /* .tls bolumu yuklenirken kopyalandi; SizeOfZeroFill alani sifirla ve
     * gs:[0x58] (ThreadLocalStoragePtr) icin bagimsiz slot ayir. */
    extern uint32_t win32_alloc_implicit_tls_slot(void* block);
    if (tls->EndAddressOfRawData > tls->StartAddressOfRawData &&
        tls->EndAddressOfRawData <= base + image_size &&
        tls->StartAddressOfRawData >= base)
    {
        uint64_t raw_len = tls->EndAddressOfRawData - tls->StartAddressOfRawData;
        uint64_t zero_start = tls->EndAddressOfRawData - base;
        uint64_t zlen = tls->SizeOfZeroFill;
        if (zero_start + zlen > image_size) zlen = image_size - zero_start;
        if (zlen > 0) memset((void*)(uintptr_t)(base + zero_start), 0, (size_t)zlen);

        uint64_t total_len = raw_len + tls->SizeOfZeroFill;
        if (total_len < 64) total_len = 64;
        if (total_len <= 65536ULL)
        {
            void* slot_mem = win32_heap_alloc((size_t)total_len, 1);
            if (slot_mem != NULL)
            {
                memcpy(slot_mem, (const void*)(uintptr_t)tls->StartAddressOfRawData, (size_t)raw_len);
                uint32_t slot = win32_alloc_implicit_tls_slot(slot_mem);
                if (tls->AddressOfIndex >= base && tls->AddressOfIndex + 4 <= base + image_size)
                    *(uint32_t*)(uintptr_t)tls->AddressOfIndex = slot;
            }
        }
    }

    uint32_t callbacks = 0;
    if (tls->AddressOfCallBacks >= base && tls->AddressOfCallBacks < base + image_size)
    {
        const uint64_t* cbs = (const uint64_t*)(uintptr_t)tls->AddressOfCallBacks;
        while (*cbs != 0 && callbacks < 64)
        {
            pe64_dllmain_fn cb = (pe64_dllmain_fn)(uintptr_t)(*cbs);
            cb(base, DLL_PROCESS_ATTACH, NULL);
            cbs++;
            callbacks++;
        }
    }
    return callbacks;
}

static uint8_t* pe64_read_vfs(const char* path, size_t* out_size)
{
    if (path == NULL) return NULL;
    vfs_node_t* node = vfs_lookup(path);
    if (node == NULL || node->type != VFS_TYPE_FILE || node->size == 0 ||
        node->size > 64ULL * 1024ULL * 1024ULL)
        return NULL;

    uint8_t* buffer = (uint8_t*)kmalloc((size_t)node->size);
    if (buffer == NULL) return NULL;
    int r = vfs_read(node, buffer, (size_t)node->size, 0);
    if (r <= 0 || (uint64_t)r < node->size)
    {
        kfree(buffer);
        return NULL;
    }
    *out_size = (size_t)r;
    return buffer;
}

static const char* win32_search_dirs[] = {
    "/C/GorkNet",
    "/C/Program Files/GorkNet",
    "/C/Windows/System32",
    "/C/Windows",
    "/C/msys64/ucrt64/bin",
    "/C/Downloads",
    "/C",
    "/System",
    NULL
};

static uint8_t* pe64_find_and_read(const char* name, char* out_path, size_t out_path_size,
                                   size_t* out_size, const char* importer_dir)
{
    uint8_t* data = pe64_read_vfs(name, out_size);
    if (data != NULL)
    {
        strncpy(out_path, name, out_path_size - 1);
        out_path[out_path_size - 1] = '\0';
        return data;
    }

    /* Ayni klasorde veya bilinen DLL dizinlerinde ara */
    const char* dirs[12];
    uint32_t ndirs = 0;
    if (importer_dir != NULL && importer_dir[0] != '\0')
        dirs[ndirs++] = importer_dir;
    for (uint32_t i = 0; win32_search_dirs[i] != NULL && ndirs < 10; i++)
        dirs[ndirs++] = win32_search_dirs[i];

    for (uint32_t i = 0; i < ndirs; i++)
    {
        char candidate[300];
        snprintf(candidate, sizeof(candidate), "%s/%s", dirs[i], name);
        data = pe64_read_vfs(candidate, out_size);
        if (data != NULL)
        {
            strncpy(out_path, candidate, out_path_size - 1);
            out_path[out_path_size - 1] = '\0';
            return data;
        }
        /* .dll uzantisi yoksa ekle */
        size_t len = strlen(candidate);
        if (len < 292 && !(len > 4 && cstr_ieq(candidate + len - 4, ".dll")))
        {
            strncpy(candidate + len, ".dll", sizeof(candidate) - len - 1);
            data = pe64_read_vfs(candidate, out_size);
            if (data != NULL)
            {
                strncpy(out_path, candidate, out_path_size - 1);
                out_path[out_path_size - 1] = '\0';
                return data;
            }
        }
    }
    return NULL;
}

static void pe64_dirname(const char* path, char* out, size_t max)
{
    const char* slash = NULL;
    for (const char* p = path; *p; p++)
        if (*p == '/' || *p == '\\') slash = p;
    if (slash == NULL)
    {
        out[0] = '\0';
        return;
    }
    size_t len = (size_t)(slash - path);
    if (len >= max) len = max - 1;
    memcpy(out, path, len);
    out[len] = '\0';
}

/* Bir PE32+ modulunu (EXE veya DLL) belleğe yukle ve bagimliliklarini coz */
static int pe64_load_module_impl(const char* path, int is_dll, win32_module_t** out_module)
{
    if (path == NULL || path[0] == '\0')
        return GOROS_ERR_INVALID;

    char short_name[64];
    module_short_name(path, short_name, sizeof(short_name));

    win32_module_t* existing = pe64_find_module(short_name);
    if (existing != NULL)
    {
        existing->ref_count++;
        if (out_module != NULL) *out_module = existing;
        return GOROS_OK;
    }

    if (module_count >= WIN32_MODULE_MAX)
    {
        log_error("pe64: modul tablosu dolu (%s)", path);
        return GOROS_ERR_FULL;
    }

    log_info("pe64: yukleme basladi: %s (dll=%d)", path, is_dll);

    char resolved_path[256];
    size_t file_size = 0;
    uint8_t* data = pe64_find_and_read(path, resolved_path, sizeof(resolved_path),
                                       &file_size, is_dll ? NULL : win32_module_dir());
    if (data == NULL)
    {
        log_warn("pe64: PE dosyasi bulunamadi: %s", path);
        return GOROS_ERR_NOT_FOUND;
    }

    int valid = pe64_validate(data, file_size);
    if (valid != GOROS_OK)
    {
        if (valid == GOROS_ERR_UNSUPPORTED)
            log_warn("pe64: desteklenmeyen PE formati (32-bit x86 veya CLR): %s (hata=%d)", resolved_path, valid);
        else
            log_error("pe64: gecersiz PE32+ imaji: %s (hata=%d)", resolved_path, valid);
        kfree(data);
        return valid;
    }

    const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)data;
    const IMAGE_NT_HEADERS64* nt = (const IMAGE_NT_HEADERS64*)(data + dos->e_lfanew);
    /* NT/Optional header data must outlive the file buffer: copy it before
     * kfree(data), because relocation/import/TLS handling happens afterward. */
    IMAGE_OPTIONAL_HEADER64 opt = nt->OptionalHeader;
    uint16_t file_characteristics = nt->FileHeader.Characteristics;
    uint64_t image_size = GOROS_ALIGN_UP((uint64_t)opt.SizeOfImage, PAGE_SIZE);
    uint64_t preferred_base = opt.ImageBase;

    uint64_t load_base = GOROS_ALIGN_UP(module_next_base, WIN32_MODULE_ALIGN);
    if (load_base + image_size > WIN32_MODULE_LIMIT)
    {
        log_error("pe64: modul adres penceresi doldu (%s, size=0x%llx)",
                  resolved_path, (unsigned long long)image_size);
        kfree(data);
        return GOROS_ERR_NOMEM;
    }
    module_next_base = load_base + image_size;

    memset((void*)(uintptr_t)load_base, 0, (size_t)image_size);

    uint32_t hdr_size = nt->OptionalHeader.SizeOfHeaders;
    if (hdr_size > (uint32_t)file_size) hdr_size = (uint32_t)file_size;
    if (hdr_size > (uint32_t)image_size) hdr_size = (uint32_t)image_size;
    memcpy((void*)(uintptr_t)load_base, data, hdr_size);

    const IMAGE_SECTION_HEADER* secs =
        (const IMAGE_SECTION_HEADER*)((const uint8_t*)&nt->OptionalHeader +
                                      nt->FileHeader.SizeOfOptionalHeader);

    for (uint16_t i = 0; i < nt->FileHeader.NumberOfSections; i++)
    {
        const IMAGE_SECTION_HEADER* sh = &secs[i];
        uint64_t dst_rva = sh->VirtualAddress;
        if (dst_rva >= image_size) continue;

        uint64_t copy_len = sh->SizeOfRawData;
        if (sh->PointerToRawData + copy_len > (uint64_t)file_size)
            copy_len = ((uint64_t)file_size > sh->PointerToRawData) ?
                       ((uint64_t)file_size - sh->PointerToRawData) : 0;
        if (dst_rva + copy_len > image_size) copy_len = image_size - dst_rva;

        if (copy_len > 0)
            memcpy((void*)(uintptr_t)(load_base + dst_rva),
                   data + sh->PointerToRawData, (size_t)copy_len);

        uint64_t vsize = sh->VirtualSize;
        if (vsize > copy_len && dst_rva + copy_len < image_size)
        {
            uint64_t zlen = vsize - copy_len;
            if (dst_rva + copy_len + zlen > image_size)
                zlen = image_size - (dst_rva + copy_len);
            memset((void*)(uintptr_t)(load_base + dst_rva + copy_len), 0, (size_t)zlen);
        }
    }
    kfree(data);

    int64_t reloc_delta = (int64_t)(load_base - preferred_base);
    uint32_t reloc_count = 0;
    if (opt.NumberOfRvaAndSizes > IMAGE_DIRECTORY_ENTRY_BASERELOC)
        reloc_count = pe64_apply_relocations(load_base, image_size,
            &opt.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC], reloc_delta);

    win32_module_t* mod = &modules[module_count++];
    memset(mod, 0, sizeof(*mod));
    strncpy(mod->name, short_name, sizeof(mod->name) - 1);
    strncpy(mod->path, resolved_path, sizeof(mod->path) - 1);
    mod->base      = load_base;
    mod->image_size = image_size;
    mod->entry     = load_base + opt.AddressOfEntryPoint;
    mod->is_dll    = is_dll || ((file_characteristics & IMAGE_FILE_DLL) != 0);
    mod->ref_count = 1;
    if (opt.NumberOfRvaAndSizes > IMAGE_DIRECTORY_ENTRY_EXPORT)
    {
        mod->export_dir_rva  = opt.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].VirtualAddress;
        mod->export_dir_size = opt.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].Size;
    }

    char importer_dir[256];
    pe64_dirname(resolved_path, importer_dir, sizeof(importer_dir));

    uint32_t imports = 0;
    if (opt.NumberOfRvaAndSizes > IMAGE_DIRECTORY_ENTRY_IMPORT)
        imports += pe64_resolve_imports(load_base, image_size,
                    &opt.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT], importer_dir);

    if (opt.NumberOfRvaAndSizes > IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT)
        imports += pe64_resolve_delay_imports(load_base, image_size,
                    &opt.DataDirectory[IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT],
                    &opt.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT]);

    uint32_t tls_cbs = 0;
    if (opt.NumberOfRvaAndSizes > IMAGE_DIRECTORY_ENTRY_TLS)
        tls_cbs = pe64_init_tls(load_base, image_size,
                    &opt.DataDirectory[IMAGE_DIRECTORY_ENTRY_TLS]);

    if (is_dll && mod->entry != load_base)
    {
        /* DLL entry points are queued, not run inside recursive dependency
         * resolution. This avoids entering a runtime DLL while its parent
         * import graph is still only partially initialized. */
        if (pe64_pending_dll_init_count < WIN32_MODULE_MAX)
        {
            pe64_pending_dll_init[pe64_pending_dll_init_count++] = mod;
            log_info("pe64: DllMain kuyruga alindi: %s (entry=0x%llx)",
                     resolved_path, (unsigned long long)mod->entry);
        }
        else
        {
            log_error("pe64: DllMain kuyrugu dolu: %s", resolved_path);
        }
    }

    log_info("pe64: modul yuklendi %s base=0x%llx size=0x%llx reloc=%u import=%u tls=%u",
             resolved_path, (unsigned long long)load_base,
             (unsigned long long)image_size, reloc_count, imports, tls_cbs);

    if (out_module != NULL) *out_module = mod;
    return GOROS_OK;
}

int pe64_load_module(const char* path, int is_dll, win32_module_t** out_module)
{
    pe64_load_depth++;
    int rc = pe64_load_module_impl(path, is_dll, out_module);
    if (pe64_load_depth > 0)
        pe64_load_depth--;

    /* The outermost load has now mapped every recursively imported module and
     * resolved their IATs. Initialize in dependency-first queue order. */
    if (pe64_load_depth == 0)
    {
        uint32_t count = pe64_pending_dll_init_count;
        pe64_pending_dll_init_count = 0;
        for (uint32_t i = 0; i < count; i++)
        {
            win32_module_t* m = pe64_pending_dll_init[i];
            pe64_pending_dll_init[i] = NULL;
            if (m == NULL || m->entry == 0 || m->entry == m->base)
                continue;
            /* libstdc++-6.dll's DllMain hangs in GOROS's minimal Win32/SEH
             * environment while running C++ runtime static initializers.
             * The module stays fully mapped, relocated, and import-resolved. */
            if (cstr_ieq(m->name, "libstdc++-6"))
            {
                log_warn("pe64: DllMain atlandi (takilma korumasi): %s", m->path);
                continue;
            }
            log_info("pe64: DllMain cagriliyor: %s (entry=0x%llx)",
                     m->path, (unsigned long long)m->entry);
            pe64_dllmain_fn dllmain = (pe64_dllmain_fn)(uintptr_t)m->entry;
            int64_t init_rc = dllmain(m->base, DLL_PROCESS_ATTACH, NULL);
            log_info("pe64: DllMain dondu: %s (rc=%lld)",
                     m->path, (long long)init_rc);
            if (init_rc == 0)
                log_warn("pe64: DllMain basarisiz: %s", m->path);
        }
    }
    return rc;
}

int pe64_load_from_memory(const uint8_t* data, size_t size, const char* cmdline,
                          pe64_image_info_t* out_info)
{
    GOROS_UNUSED(cmdline);
    int valid = pe64_validate(data, size);
    if (valid != GOROS_OK) return valid;

    const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)data;
    const IMAGE_NT_HEADERS64* nt = (const IMAGE_NT_HEADERS64*)(data + dos->e_lfanew);
    uint64_t image_size = GOROS_ALIGN_UP((uint64_t)nt->OptionalHeader.SizeOfImage, PAGE_SIZE);
    uint64_t load_base = GOROS_ALIGN_UP(module_next_base, WIN32_MODULE_ALIGN);
    if (load_base + image_size > WIN32_MODULE_LIMIT) return GOROS_ERR_NOMEM;
    module_next_base = load_base + image_size;

    memset((void*)(uintptr_t)load_base, 0, (size_t)image_size);
    uint32_t hdr_size = nt->OptionalHeader.SizeOfHeaders;
    if (hdr_size > (uint32_t)size) hdr_size = (uint32_t)size;
    memcpy((void*)(uintptr_t)load_base, data, hdr_size);

    const IMAGE_SECTION_HEADER* secs =
        (const IMAGE_SECTION_HEADER*)((const uint8_t*)&nt->OptionalHeader +
                                      nt->FileHeader.SizeOfOptionalHeader);
    for (uint16_t i = 0; i < nt->FileHeader.NumberOfSections; i++)
    {
        const IMAGE_SECTION_HEADER* sh = &secs[i];
        uint64_t dst_rva = sh->VirtualAddress;
        if (dst_rva >= image_size) continue;
        uint64_t copy_len = sh->SizeOfRawData;
        if (sh->PointerToRawData + copy_len > (uint64_t)size)
            copy_len = ((uint64_t)size > sh->PointerToRawData) ? ((uint64_t)size - sh->PointerToRawData) : 0;
        if (dst_rva + copy_len > image_size) copy_len = image_size - dst_rva;
        if (copy_len > 0)
            memcpy((void*)(uintptr_t)(load_base + dst_rva), data + sh->PointerToRawData, (size_t)copy_len);
    }

    int64_t delta = (int64_t)(load_base - nt->OptionalHeader.ImageBase);
    uint32_t relocs = 0;
    if (nt->OptionalHeader.NumberOfRvaAndSizes > IMAGE_DIRECTORY_ENTRY_BASERELOC)
        relocs = pe64_apply_relocations(load_base, image_size,
                    &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC], delta);
    uint32_t imports = 0;
    if (nt->OptionalHeader.NumberOfRvaAndSizes > IMAGE_DIRECTORY_ENTRY_IMPORT)
        imports = pe64_resolve_imports(load_base, image_size,
                    &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT], NULL);

    uint64_t meta_base = WIN32_HEAP_BASE;
    GOROS_PEB* peb = (GOROS_PEB*)(uintptr_t)meta_base;
    GOROS_TEB* teb = (GOROS_TEB*)(uintptr_t)(meta_base + 0x1000ULL);
    uint64_t win32_heap_base = meta_base + 0x2000ULL;
    uint64_t win32_heap_size = WIN32_HEAP_SIZE - 0x2000ULL;
    memset(peb, 0, sizeof(*peb));
    memset(teb, 0, sizeof(*teb));
    peb->ImageBaseAddress = load_base;
    peb->ProcessHeap = win32_heap_base;
    teb->StackBase = USER_STACK_TOP;
    teb->StackLimit = USER_STACK_TOP - ((uint64_t)USER_STACK_PAGES * PAGE_SIZE);
    teb->Self = (uint64_t)(uintptr_t)teb;
    teb->UniqueProcessId = 1;
    teb->UniqueThreadId = 1;
    teb->ProcessEnvironmentBlock = (uint64_t)(uintptr_t)peb;
    win32_runtime_init(peb, teb, cmdline, win32_heap_base, win32_heap_size);

    if (out_info != NULL)
    {
        memset(out_info, 0, sizeof(*out_info));
        out_info->load_base      = load_base;
        out_info->preferred_base = nt->OptionalHeader.ImageBase;
        out_info->reloc_delta    = delta;
        out_info->entry          = load_base + nt->OptionalHeader.AddressOfEntryPoint;
        out_info->image_size     = image_size;
        out_info->section_count  = nt->FileHeader.NumberOfSections;
        out_info->import_count   = imports;
        out_info->reloc_count    = relocs;
        out_info->peb            = peb;
        out_info->teb            = teb;
    }
    return GOROS_OK;
}

int pe64_load_from_vfs(const char* path, pe64_image_info_t* out_info)
{
    size_t file_size = 0;
    char resolved[256];
    uint8_t* data = pe64_find_and_read(path, resolved, sizeof(resolved), &file_size, NULL);
    if (data == NULL) return GOROS_ERR_NOT_FOUND;
    int rc = pe64_load_from_memory(data, file_size, path, out_info);
    kfree(data);
    return rc;
}

int pe64_exec(const char* path, int* out_exit_code)
{
    return pe64_exec_args(path, path, out_exit_code);
}

int pe64_exec_args(const char* path, const char* cmdline, int* out_exit_code)
{
    if (path == NULL || path[0] == '\0')
        return GOROS_ERR_INVALID;
    if (cmdline == NULL || cmdline[0] == '\0')
        cmdline = path;

    size_t file_size = 0;
    char resolved[256];
    uint8_t* buffer = pe64_find_and_read(path, resolved, sizeof(resolved), &file_size, NULL);
    if (buffer == NULL)
        return GOROS_ERR_NOT_FOUND;

    if (clr_is_dotnet_pe(buffer, file_size))
    {
        int clr_exit = 0;
        log_info("pe64: '%s' .NET / CLR dosyasi; minimal CLR motoru baslatiliyor", resolved);
        int clr_rc = clr_exec_from_memory(buffer, file_size, &clr_exit, NULL, 0);
        kfree(buffer);
        if (out_exit_code != NULL) *out_exit_code = clr_exit;
        return clr_rc;
    }

    kfree(buffer);

    /* PEB / TEB / Win32 heap hazirla */
    uint64_t meta_base = WIN32_HEAP_BASE;
    GOROS_PEB* peb = (GOROS_PEB*)(uintptr_t)meta_base;
    GOROS_TEB* teb = (GOROS_TEB*)(uintptr_t)(meta_base + 0x1000ULL);
    uint64_t win32_heap_base = meta_base + 0x2000ULL;
    uint64_t win32_heap_size = WIN32_HEAP_SIZE - 0x2000ULL;

    win32_runtime_init(peb, teb, cmdline, win32_heap_base, win32_heap_size);
    log_info("pe64: win32 calisma zamani hazir (heap=0x%llx size=0x%llx)",
             (unsigned long long)win32_heap_base, (unsigned long long)win32_heap_size);

    /* DllMain ve TLS geri cagirimlari gs:[0x30] (TEB) kullandigi icin
     * GS_BASE modul yuklemesinden once ayarlanmalidir.
     * PE giris noktasi su anda mevcut GOROS thread'inin yigininda calistigindan,
     * TEB StackBase/StackLimit de gercek aktif thread yiginini gostermeli.
     * Sabit USER_STACK_TOP yazmak libstdc++/mingw thread-lock kodunun yigin
     * kimligini yanlis algilayip DllMain icinde sonsuz beklemesine yol acabilir. */
    pe_saved_gs = rdmsr(IA32_GS_BASE_MSR);
    thread_t* self = thread_current();
    if (self != NULL && self->stack_base != NULL && self->stack_size != 0)
    {
        uint64_t stack_lo = (uint64_t)(uintptr_t)self->stack_base;
        uint64_t stack_hi = stack_lo + self->stack_size;
        teb->StackLimit = stack_lo;
        teb->StackBase = stack_hi;
    }
    if (self != NULL) self->gs_base = (uint64_t)(uintptr_t)teb;
    wrmsr(IA32_GS_BASE_MSR, (uint64_t)(uintptr_t)teb);
    log_info("pe64: TEB yigin araligi StackLimit=0x%llx StackBase=0x%llx",
             (unsigned long long)teb->StackLimit,
             (unsigned long long)teb->StackBase);

    win32_module_t* main_mod = NULL;
    int rc = pe64_load_module(resolved, 0, &main_mod);
    if (rc != GOROS_OK || main_mod == NULL)
    {
        log_error("pe64: '%s' yuklenemedi (hata=%d)", resolved, rc);
        if (self != NULL) self->gs_base = 0;
        wrmsr(IA32_GS_BASE_MSR, pe_saved_gs);
        return rc;
    }

    peb->ImageBaseAddress = main_mod->base;
    pe_exit_code = 0;
    pe_running = 1;

    log_info("pe64: '%s' baslatiliyor (entry=0x%llx, gs_base=0x%llx)",
             resolved, (unsigned long long)main_mod->entry,
             (unsigned long long)(uintptr_t)teb);

    pe64_entry_fn entry_fn = (pe64_entry_fn)(uintptr_t)main_mod->entry;
    __asm__ volatile(
        "pushq %%rbx\n\t"
        "pushq %%rbp\n\t"
        "pushq %%r12\n\t"
        "pushq %%r13\n\t"
        "pushq %%r14\n\t"
        "pushq %%r15\n\t"
        "movq %%rsp, %0\n\t"
        "leaq 1f(%%rip), %%rax\n\t"
        "movq %%rax, %1\n\t"
        "andq $-16, %%rsp\n\t"
        "subq $32, %%rsp\n\t"
        "call *%2\n\t"
        "movl %%eax, %3\n\t"
        "1:\n\t"
        "movq %0, %%rsp\n\t"
        "popq %%r15\n\t"
        "popq %%r14\n\t"
        "popq %%r13\n\t"
        "popq %%r12\n\t"
        "popq %%rbp\n\t"
        "popq %%rbx\n\t"
        : "=m"(pe_saved_rsp), "=m"(pe_saved_rip), "+r"(entry_fn), "=m"(pe_exit_code)
        :
        : "rax", "rcx", "rdx", "rsi", "rdi", "r8", "r9", "r10", "r11", "memory"
    );

    pe_running = 0;
    pe_saved_rip = 0;
    if (self != NULL) self->gs_base = 0;
    wrmsr(IA32_GS_BASE_MSR, pe_saved_gs);

    if (out_exit_code != NULL) *out_exit_code = pe_exit_code;
    log_info("pe64: '%s' sonlandi (exit_code=%d)", resolved, pe_exit_code);
    return GOROS_OK;
}
