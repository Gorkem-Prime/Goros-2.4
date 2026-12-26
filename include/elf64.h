#ifndef GOROS_ELF64_H
#define GOROS_ELF64_H

#include "types.h"

/* ELF temel sabitleri */
#define ELF_MAGIC0      0x7F
#define ELF_MAGIC1      'E'
#define ELF_MAGIC2      'L'
#define ELF_MAGIC3      'F'

#define ELFCLASS32      1
#define ELFCLASS64      2
#define ELFDATA2LSB     1
#define ELFDATA2MSB     2
#define EV_CURRENT      1

#define ET_NONE         0
#define ET_REL          1
#define ET_EXEC         2
#define ET_DYN          3
#define ET_CORE         4

#define EM_386          3
#define EM_X86_64       62

#define PT_NULL         0
#define PT_LOAD         1
#define PT_DYNAMIC      2
#define PT_INTERP       3
#define PT_NOTE         4
#define PT_SHLIB        5
#define PT_PHDR         6
#define PT_TLS          7
#define PT_GNU_EH_FRAME 0x6474e550U
#define PT_GNU_STACK    0x6474e551U
#define PT_GNU_RELRO    0x6474e552U

#define PF_X            0x1
#define PF_W            0x2
#define PF_R            0x4

/* Dynamic section taglari */
#define DT_NULL         0
#define DT_RELA         7
#define DT_RELASZ       8
#define DT_RELAENT      9

/* x86_64 relocation tipleri */
#define R_X86_64_NONE     0
#define R_X86_64_64       1
#define R_X86_64_RELATIVE 8

/* Kullanici alani adres sinirlari (4 MiB - 64 MiB: 60 MiB izole pencere) */
#define USER_VIRT_BASE      0x0000000000400000ULL
#define USER_VIRT_LIMIT     0x0000000004000000ULL
#define USER_STACK_TOP      0x0000000004000000ULL
#define USER_STACK_PAGES    64  /* 256 KiB */

typedef uint64_t Elf64_Addr;
typedef uint64_t Elf64_Off;
typedef uint16_t Elf64_Half;
typedef uint32_t Elf64_Word;
typedef int32_t  Elf64_Sword;
typedef uint64_t Elf64_Xword;
typedef int64_t  Elf64_Sxword;

typedef struct GOROS_PACKED
{
    unsigned char e_ident[16];
    Elf64_Half    e_type;
    Elf64_Half    e_machine;
    Elf64_Word    e_version;
    Elf64_Addr    e_entry;
    Elf64_Off     e_phoff;
    Elf64_Off     e_shoff;
    Elf64_Word    e_flags;
    Elf64_Half    e_ehsize;
    Elf64_Half    e_phentsize;
    Elf64_Half    e_phnum;
    Elf64_Half    e_shentsize;
    Elf64_Half    e_shnum;
    Elf64_Half    e_shstrndx;
} Elf64_Ehdr;

typedef struct GOROS_PACKED
{
    Elf64_Word    p_type;
    Elf64_Word    p_flags;
    Elf64_Off     p_offset;
    Elf64_Addr    p_vaddr;
    Elf64_Addr    p_paddr;
    Elf64_Xword   p_filesz;
    Elf64_Xword   p_memsz;
    Elf64_Xword   p_align;
} Elf64_Phdr;

typedef struct GOROS_PACKED
{
    Elf64_Sxword  d_tag;
    union
    {
        Elf64_Xword d_val;
        Elf64_Addr  d_ptr;
    } d_un;
} Elf64_Dyn;

typedef struct GOROS_PACKED
{
    Elf64_Addr    r_offset;
    Elf64_Xword   r_info;
    Elf64_Sxword  r_addend;
} Elf64_Rela;

typedef struct
{
    uint64_t entry;
    uint64_t load_base;
    uint64_t load_bias;
    uint64_t load_min;
    uint64_t load_max;
    uint64_t phdr_vaddr;
    uint16_t phnum;
    uint16_t phentsize;
    uint64_t user_stack_top;
    uint32_t segment_count;
    uint32_t rela_count;
    int      is_pie;
} elf64_image_info_t;

/* ELF64 dogrulama ve yukleme arayuzu */
int elf64_validate(const uint8_t* data, size_t size);
int elf64_load_from_memory(const uint8_t* data, size_t size, elf64_image_info_t* out_info);
int elf64_load_from_vfs(const char* path, elf64_image_info_t* out_info);
int elf64_exec(const char* path, int* out_exit_code);

#endif /* GOROS_ELF64_H */
