#include "userspace.h"

/* GOROS 2.4 - Gelismis ELF64 Yukleyici (Disk / VFS -> Ring 3 Bellek -> Calistirma)
 *
 * Desteklenen formatlar:
 *   - ELF64, Little-Endian, EM_X86_64
 *   - ET_EXEC (statik) ve ET_DYN (PIE / relocation destekli)
 *   - PT_LOAD, PT_DYNAMIC (R_X86_64_RELATIVE), PT_PHDR, PT_TLS, PT_NOTE,
 *     PT_GNU_STACK, PT_GNU_RELRO, PT_GNU_EH_FRAME
 *   - PT_INTERP tespitinde anlasilir hata mesaji
 */

static inline uint32_t elf64_r_type(Elf64_Xword info)
{
    return (uint32_t)(info & 0xFFFFFFFFULL);
}

int elf64_validate(const uint8_t* data, size_t size)
{
    if (data == NULL || size < sizeof(Elf64_Ehdr))
        return GOROS_ERR_INVALID;

    const Elf64_Ehdr* hdr = (const Elf64_Ehdr*)data;

    if (hdr->e_ident[0] != ELF_MAGIC0 ||
        hdr->e_ident[1] != ELF_MAGIC1 ||
        hdr->e_ident[2] != ELF_MAGIC2 ||
        hdr->e_ident[3] != ELF_MAGIC3)
    {
        return GOROS_ERR_INVALID;
    }

    if (hdr->e_ident[4] == ELFCLASS32)
    {
        log_error("elf64: 32-bit ELF desteklenmiyor (x86_64 ELF64 gerekli)");
        return GOROS_ERR_UNSUPPORTED;
    }

    if (hdr->e_ident[4] != ELFCLASS64 || hdr->e_ident[5] != ELFDATA2LSB)
    {
        log_error("elf64: gecersiz ELF sinifi (%u) veya byte sirasi (%u)",
                  hdr->e_ident[4], hdr->e_ident[5]);
        return GOROS_ERR_UNSUPPORTED;
    }

    if (hdr->e_ident[6] != EV_CURRENT || hdr->e_version != EV_CURRENT)
        return GOROS_ERR_INVALID;

    if (hdr->e_type != ET_EXEC && hdr->e_type != ET_DYN)
    {
        log_error("elf64: desteklenmeyen ELF tipi (%u; ET_EXEC/ET_DYN gerekli)", hdr->e_type);
        return GOROS_ERR_UNSUPPORTED;
    }

    if (hdr->e_machine != EM_X86_64)
    {
        log_error("elf64: desteklenmeyen mimari (%u; x86_64=62 gerekli)", hdr->e_machine);
        return GOROS_ERR_UNSUPPORTED;
    }

    if (hdr->e_phentsize != sizeof(Elf64_Phdr) || hdr->e_phnum == 0)
        return GOROS_ERR_INVALID;

    uint64_t ph_table_size = (uint64_t)hdr->e_phnum * sizeof(Elf64_Phdr);
    if (hdr->e_phoff > (uint64_t)size || ph_table_size > (uint64_t)size - hdr->e_phoff)
        return GOROS_ERR_INVALID;

    return GOROS_OK;
}

static int elf64_apply_dynamic_relas(const Elf64_Dyn* dyn, uint64_t dyn_count,
                                       uint64_t load_bias, uint64_t load_min, uint64_t load_max,
                                       uint32_t* out_applied)
{
    uint64_t rela_addr = 0;
    uint64_t rela_size = 0;
    uint64_t rela_ent  = sizeof(Elf64_Rela);
    uint32_t applied   = 0;

    for (uint64_t i = 0; i < dyn_count; i++)
    {
        if (dyn[i].d_tag == DT_NULL)
            break;
        if (dyn[i].d_tag == DT_RELA)
            rela_addr = dyn[i].d_un.d_ptr;
        else if (dyn[i].d_tag == DT_RELASZ)
            rela_size = dyn[i].d_un.d_val;
        else if (dyn[i].d_tag == DT_RELAENT)
            rela_ent = dyn[i].d_un.d_val;
    }

    if (rela_addr == 0 || rela_size == 0)
    {
        if (out_applied != NULL)
            *out_applied = 0;
        return GOROS_OK;
    }

    if (rela_ent < sizeof(Elf64_Rela))
        return GOROS_ERR_INVALID;

    uint64_t table_vaddr = rela_addr;
    if (table_vaddr < load_min || table_vaddr >= load_max)
        table_vaddr += load_bias;

    if (table_vaddr < USER_VIRT_BASE || table_vaddr + rela_size > USER_VIRT_LIMIT)
        return GOROS_ERR_PERM;

    uint64_t count = rela_size / rela_ent;
    for (uint64_t i = 0; i < count; i++)
    {
        const Elf64_Rela* r = (const Elf64_Rela*)(uintptr_t)(table_vaddr + i * rela_ent);
        uint32_t type = elf64_r_type(r->r_info);
        if (type == R_X86_64_NONE)
            continue;

        if (type == R_X86_64_RELATIVE)
        {
            uint64_t target = load_bias + r->r_offset;
            if (target < USER_VIRT_BASE || target + sizeof(uint64_t) > USER_VIRT_LIMIT)
                return GOROS_ERR_PERM;
            uint64_t* slot = (uint64_t*)(uintptr_t)target;
            *slot = (uint64_t)((int64_t)load_bias + r->r_addend);
            applied++;
        }
    }

    if (out_applied != NULL)
        *out_applied = applied;
    return GOROS_OK;
}

int elf64_load_from_memory(const uint8_t* data, size_t size, elf64_image_info_t* out_info)
{
    int valid = elf64_validate(data, size);
    if (valid != GOROS_OK)
        return valid;

    const Elf64_Ehdr* hdr = (const Elf64_Ehdr*)data;
    const Elf64_Phdr* phdrs = (const Elf64_Phdr*)(data + hdr->e_phoff);
    uint64_t stack_bottom = USER_STACK_TOP - ((uint64_t)USER_STACK_PAGES * PAGE_SIZE);

    /* Ilk gecis: PT_INTERP kontrolu ve minimum/maksimum sanal adres hesapla */
    uint64_t raw_min = ~0ULL;
    uint64_t raw_max = 0;
    uint32_t load_segments = 0;
    int has_dynamic = 0;
    Elf64_Phdr dyn_phdr;
    memset(&dyn_phdr, 0, sizeof(dyn_phdr));

    for (Elf64_Half i = 0; i < hdr->e_phnum; i++)
    {
        const Elf64_Phdr* ph = &phdrs[i];
        if (ph->p_type == PT_INTERP)
        {
            log_warn("elf64: dinamik baglayici (PT_INTERP) tespit edildi; desteklenmiyor");
            return GOROS_ERR_UNSUPPORTED;
        }
        if (ph->p_type == PT_DYNAMIC)
        {
            has_dynamic = 1;
            dyn_phdr = *ph;
            continue;
        }
        if (ph->p_type != PT_LOAD || ph->p_memsz == 0)
            continue;

        if (ph->p_filesz > ph->p_memsz)
            return GOROS_ERR_INVALID;
        if (ph->p_offset > (uint64_t)size || ph->p_filesz > (uint64_t)size - ph->p_offset)
            return GOROS_ERR_INVALID;

        uint64_t seg_end = ph->p_vaddr + ph->p_memsz;
        if (seg_end < ph->p_vaddr)
            return GOROS_ERR_INVALID;

        if (ph->p_vaddr < raw_min) raw_min = ph->p_vaddr;
        if (seg_end > raw_max)     raw_max = seg_end;
        load_segments++;
    }

    if (load_segments == 0)
        return GOROS_ERR_INVALID;

    /* ET_DYN (PIE) dosyalari USER_VIRT_BASE'e yerlestir */
    int is_pie = (hdr->e_type == ET_DYN);
    uint64_t load_bias = 0;
    if (is_pie)
    {
        uint64_t aligned_min = GOROS_ALIGN_DOWN(raw_min, PAGE_SIZE);
        load_bias = USER_VIRT_BASE - aligned_min;
    }

    uint64_t load_min = raw_min + load_bias;
    uint64_t load_max = raw_max + load_bias;

    if (load_max < load_min || load_min < USER_VIRT_BASE || load_max > stack_bottom)
    {
        log_error("elf64: adres araligi kullanici penceresi disinda (0x%llx..0x%llx, limit=0x%llx)",
                  (unsigned long long)load_min,
                  (unsigned long long)load_max,
                  (unsigned long long)stack_bottom);
        return GOROS_ERR_PERM;
    }

    uint64_t entry = hdr->e_entry + load_bias;
    if (entry < USER_VIRT_BASE || entry >= stack_bottom)
    {
        log_error("elf64: giris noktasi kullanici penceresi disinda (entry=0x%llx)",
                  (unsigned long long)entry);
        return GOROS_ERR_PERM;
    }

    /* Onceki calistirmadan kalan artik veriyi guvenle temizle */
    uint64_t clear_start = GOROS_ALIGN_DOWN(load_min, PAGE_SIZE);
    uint64_t clear_end   = GOROS_ALIGN_UP(load_max, PAGE_SIZE);
    if (clear_end > stack_bottom)
        clear_end = stack_bottom;
    memset((void*)(uintptr_t)clear_start, 0, (size_t)(clear_end - clear_start));

    /* Ikinci gecis: PT_LOAD segmentlerini yukle (identity-mapped izole pencere) */
    uint32_t loaded = 0;
    uint64_t phdr_vaddr = 0;

    for (Elf64_Half i = 0; i < hdr->e_phnum; i++)
    {
        const Elf64_Phdr* ph = &phdrs[i];
        if (ph->p_type == PT_PHDR)
        {
            phdr_vaddr = ph->p_vaddr + load_bias;
            continue;
        }
        if (ph->p_type != PT_LOAD || ph->p_memsz == 0)
            continue;

        uint64_t seg_start = ph->p_vaddr + load_bias;

        if (ph->p_filesz > 0)
        {
            memcpy((void*)(uintptr_t)seg_start, data + ph->p_offset, (size_t)ph->p_filesz);
        }
        if (ph->p_memsz > ph->p_filesz)
        {
            memset((void*)(uintptr_t)(seg_start + ph->p_filesz), 0,
                   (size_t)(ph->p_memsz - ph->p_filesz));
        }

        if (phdr_vaddr == 0 && ph->p_offset <= hdr->e_phoff &&
            hdr->e_phoff < ph->p_offset + ph->p_filesz)
        {
            phdr_vaddr = seg_start + (hdr->e_phoff - ph->p_offset);
        }
        loaded++;
    }

    /* PIE / ET_DYN icin R_X86_64_RELATIVE relocation uygula */
    uint32_t rela_count = 0;
    if (has_dynamic && dyn_phdr.p_memsz >= sizeof(Elf64_Dyn))
    {
        uint64_t dyn_vaddr = dyn_phdr.p_vaddr + load_bias;
        if (dyn_vaddr >= USER_VIRT_BASE && dyn_vaddr + dyn_phdr.p_memsz <= stack_bottom)
        {
            uint64_t dyn_count = dyn_phdr.p_memsz / sizeof(Elf64_Dyn);
            int rrc = elf64_apply_dynamic_relas((const Elf64_Dyn*)(uintptr_t)dyn_vaddr,
                                                  dyn_count, load_bias, load_min, load_max,
                                                  &rela_count);
            if (rrc != GOROS_OK)
                return rrc;
        }
    }

    /* Kullanici yiginini temizle ve 16-bayt hizali tepe adresini hazirla */
    uint64_t user_rsp = 0;
    int rc = userspace_prepare_stack(&user_rsp);
    if (rc != GOROS_OK)
        return rc;

    if (out_info != NULL)
    {
        out_info->entry = entry;
        out_info->load_base = load_min;
        out_info->load_bias = load_bias;
        out_info->load_min = load_min;
        out_info->load_max = load_max;
        out_info->phdr_vaddr = phdr_vaddr;
        out_info->phnum = hdr->e_phnum;
        out_info->phentsize = hdr->e_phentsize;
        out_info->user_stack_top = user_rsp;
        out_info->segment_count = loaded;
        out_info->rela_count = rela_count;
        out_info->is_pie = is_pie;
    }

    log_info("elf64: %u PT_LOAD segment yuklendi (%s, entry=0x%llx, 0x%llx..0x%llx, rel=%u)",
             loaded,
             is_pie ? "PIE/ET_DYN" : "ET_EXEC",
             (unsigned long long)entry,
             (unsigned long long)load_min,
             (unsigned long long)load_max,
             rela_count);
    return GOROS_OK;
}

int elf64_load_from_vfs(const char* path, elf64_image_info_t* out_info)
{
    if (path == NULL || path[0] == '\0')
        return GOROS_ERR_INVALID;

    vfs_node_t* node = vfs_lookup(path);
    if (node == NULL)
        return GOROS_ERR_NOT_FOUND;

    if (node->type != VFS_TYPE_FILE || node->size < sizeof(Elf64_Ehdr))
        return GOROS_ERR_INVALID;

    uint8_t* buffer = (uint8_t*)kmalloc((size_t)node->size);
    if (buffer == NULL)
        return GOROS_ERR_NOMEM;

    int bytes_read = vfs_read(node, buffer, (size_t)node->size, 0);
    if (bytes_read <= 0 || (uint64_t)bytes_read < node->size)
    {
        kfree(buffer);
        return GOROS_ERR_IO;
    }

    int rc = elf64_load_from_memory(buffer, (size_t)bytes_read, out_info);
    kfree(buffer);
    return rc;
}

int elf64_exec(const char* path, int* out_exit_code)
{
    elf64_image_info_t info;
    memset(&info, 0, sizeof(info));

    int rc = elf64_load_from_vfs(path, &info);
    if (rc != GOROS_OK)
    {
        log_error("elf64: '%s' yuklenemedi (hata=%d)", path, rc);
        return rc;
    }

    const char* name = strrchr(path, '/');
    name = (name != NULL) ? (name + 1) : path;

    return userspace_run_program(name, info.entry, info.user_stack_top, out_exit_code);
}
