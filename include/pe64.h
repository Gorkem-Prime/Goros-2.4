#ifndef GOROS_PE64_H
#define GOROS_PE64_H

#include "types.h"
#include "elf64.h"

/* PE (Portable Executable) / COFF sabitleri */
#define IMAGE_DOS_SIGNATURE            0x5A4D      /* "MZ" */
#define IMAGE_NT_SIGNATURE             0x00004550U /* "PE\0\0" */
#define IMAGE_FILE_MACHINE_I386        0x014C
#define IMAGE_FILE_MACHINE_AMD64       0x8664
#define IMAGE_NT_OPTIONAL_HDR32_MAGIC  0x010B
#define IMAGE_NT_OPTIONAL_HDR64_MAGIC  0x020B

#define IMAGE_NUMBEROF_DIRECTORY_ENTRIES 16
#define IMAGE_DIRECTORY_ENTRY_EXPORT          0
#define IMAGE_DIRECTORY_ENTRY_IMPORT          1
#define IMAGE_DIRECTORY_ENTRY_RESOURCE        2
#define IMAGE_DIRECTORY_ENTRY_EXCEPTION       3
#define IMAGE_DIRECTORY_ENTRY_BASERELOC       5
#define IMAGE_DIRECTORY_ENTRY_TLS             9
#define IMAGE_DIRECTORY_ENTRY_LOAD_CONFIG    10
#define IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT   13
#define IMAGE_DIRECTORY_ENTRY_IAT            12
#define IMAGE_DIRECTORY_ENTRY_COM_DESCRIPTOR 14

#define IMAGE_FILE_DLL                 0x2000

#define IMAGE_REL_BASED_ABSOLUTE       0
#define IMAGE_REL_BASED_HIGH           1
#define IMAGE_REL_BASED_LOW            2
#define IMAGE_REL_BASED_HIGHLOW        3
#define IMAGE_REL_BASED_HIGHADJ        4
#define IMAGE_REL_BASED_DIR64          10

#define IMAGE_ORDINAL_FLAG64           0x8000000000000000ULL

/* x86_64 GS_BASE MSR (TEB isaretcisi icin) */
#define IA32_GS_BASE_MSR               0xC0000101U

/* PE32+ DOS Header */
typedef struct GOROS_PACKED
{
    uint16_t e_magic;
    uint16_t e_cblp;
    uint16_t e_cp;
    uint16_t e_crlc;
    uint16_t e_cparhdr;
    uint16_t e_minalloc;
    uint16_t e_maxalloc;
    uint16_t e_ss;
    uint16_t e_sp;
    uint16_t e_csum;
    uint16_t e_ip;
    uint16_t e_cs;
    uint16_t e_lfarlc;
    uint16_t e_ovno;
    uint16_t e_res[4];
    uint16_t e_oemid;
    uint16_t e_oeminfo;
    uint16_t e_res2[10];
    int32_t  e_lfanew;
} IMAGE_DOS_HEADER;

/* COFF File Header */
typedef struct GOROS_PACKED
{
    uint16_t Machine;
    uint16_t NumberOfSections;
    uint32_t TimeDateStamp;
    uint32_t PointerToSymbolTable;
    uint32_t NumberOfSymbols;
    uint16_t SizeOfOptionalHeader;
    uint16_t Characteristics;
} IMAGE_FILE_HEADER;

/* Data Directory */
typedef struct GOROS_PACKED
{
    uint32_t VirtualAddress;
    uint32_t Size;
} IMAGE_DATA_DIRECTORY;

/* PE32+ Optional Header (x86_64) */
typedef struct GOROS_PACKED
{
    uint16_t Magic;
    uint8_t  MajorLinkerVersion;
    uint8_t  MinorLinkerVersion;
    uint32_t SizeOfCode;
    uint32_t SizeOfInitializedData;
    uint32_t SizeOfUninitializedData;
    uint32_t AddressOfEntryPoint;
    uint32_t BaseOfCode;
    uint64_t ImageBase;
    uint32_t SectionAlignment;
    uint32_t FileAlignment;
    uint16_t MajorOperatingSystemVersion;
    uint16_t MinorOperatingSystemVersion;
    uint16_t MajorImageVersion;
    uint16_t MinorImageVersion;
    uint16_t MajorSubsystemVersion;
    uint16_t MinorSubsystemVersion;
    uint32_t Win32VersionValue;
    uint32_t SizeOfImage;
    uint32_t SizeOfHeaders;
    uint32_t CheckSum;
    uint16_t Subsystem;
    uint16_t DllCharacteristics;
    uint64_t SizeOfStackReserve;
    uint64_t SizeOfStackCommit;
    uint64_t SizeOfHeapReserve;
    uint64_t SizeOfHeapCommit;
    uint32_t LoaderFlags;
    uint32_t NumberOfRvaAndSizes;
    IMAGE_DATA_DIRECTORY DataDirectory[IMAGE_NUMBEROF_DIRECTORY_ENTRIES];
} IMAGE_OPTIONAL_HEADER64;

/* NT Headers64 */
typedef struct GOROS_PACKED
{
    uint32_t Signature;
    IMAGE_FILE_HEADER FileHeader;
    IMAGE_OPTIONAL_HEADER64 OptionalHeader;
} IMAGE_NT_HEADERS64;

/* Section Header */
typedef struct GOROS_PACKED
{
    uint8_t  Name[8];
    uint32_t VirtualSize;
    uint32_t VirtualAddress;
    uint32_t SizeOfRawData;
    uint32_t PointerToRawData;
    uint32_t PointerToRelocations;
    uint32_t PointerToLinenumbers;
    uint16_t NumberOfRelocations;
    uint16_t NumberOfLinenumbers;
    uint32_t Characteristics;
} IMAGE_SECTION_HEADER;

/* Import Descriptor */
typedef struct GOROS_PACKED
{
    uint32_t OriginalFirstThunk; /* ILT RVA */
    uint32_t TimeDateStamp;
    uint32_t ForwarderChain;
    uint32_t Name;               /* DLL name RVA */
    uint32_t FirstThunk;         /* IAT RVA */
} IMAGE_IMPORT_DESCRIPTOR;

/* Export Directory */
typedef struct GOROS_PACKED
{
    uint32_t Characteristics;
    uint32_t TimeDateStamp;
    uint16_t MajorVersion;
    uint16_t MinorVersion;
    uint32_t Name;
    uint32_t Base;
    uint32_t NumberOfFunctions;
    uint32_t NumberOfNames;
    uint32_t AddressOfFunctions;
    uint32_t AddressOfNames;
    uint32_t AddressOfNameOrdinals;
} IMAGE_EXPORT_DIRECTORY;

/* TLS Directory (x64) */
typedef struct GOROS_PACKED
{
    uint64_t StartAddressOfRawData;
    uint64_t EndAddressOfRawData;
    uint64_t AddressOfIndex;
    uint64_t AddressOfCallBacks;
    uint32_t SizeOfZeroFill;
    uint32_t Characteristics;
} IMAGE_TLS_DIRECTORY64;

/* Delay Import Descriptor */
typedef struct GOROS_PACKED
{
    uint32_t grAttrs;
    uint32_t szName;
    uint32_t phmod;
    uint32_t pIAT;
    uint32_t pINT;
    uint32_t pBoundIAT;
    uint32_t pUnloadIAT;
    uint32_t dwTimeStamp;
} IMAGE_DELAYLOAD_DESCRIPTOR;

/* Base Relocation Block */
typedef struct GOROS_PACKED
{
    uint32_t VirtualAddress;
    uint32_t SizeOfBlock;
} IMAGE_BASE_RELOCATION;

/* Windows x64 uyumlu minimal PEB (Process Environment Block) */
typedef struct GOROS_ALIGNED(16)
{
    uint8_t  InheritedAddressSpace;   /* 0x00 */
    uint8_t  ReadImageFileExecOptions;/* 0x01 */
    uint8_t  BeingDebugged;           /* 0x02 */
    uint8_t  BitField;                /* 0x03 */
    uint32_t Padding0;                /* 0x04 */
    uint64_t Mutant;                  /* 0x08 */
    uint64_t ImageBaseAddress;        /* 0x10 */
    uint64_t Ldr;                     /* 0x18 */
    uint64_t ProcessParameters;       /* 0x20 */
    uint64_t SubSystemData;           /* 0x28 */
    uint64_t ProcessHeap;             /* 0x30 */
    uint64_t Reserved[10];
    char     CommandLine[256];
} GOROS_PEB;

/* Windows x64 uyumlu minimal TEB (Thread Environment Block)
 * gs:[0x00] = ExceptionList, gs:[0x08] = StackBase, gs:[0x10] = StackLimit,
 * gs:[0x30] = Self, gs:[0x60] = PEB, gs:[0x68] = LastErrorValue
 */
typedef struct GOROS_ALIGNED(16)
{
    uint64_t ExceptionList;           /* 0x00 */
    uint64_t StackBase;               /* 0x08 */
    uint64_t StackLimit;              /* 0x10 */
    uint64_t SubSystemTib;            /* 0x18 */
    uint64_t FiberData;               /* 0x20 */
    uint64_t ArbitraryUserPointer;    /* 0x28 */
    uint64_t Self;                    /* 0x30 */
    uint64_t EnvironmentPointer;      /* 0x38 */
    uint64_t UniqueProcessId;         /* 0x40 */
    uint64_t UniqueThreadId;          /* 0x48 */
    uint64_t ActiveRpcHandle;         /* 0x50 */
    uint64_t ThreadLocalStoragePtr;   /* 0x58 */
    uint64_t ProcessEnvironmentBlock; /* 0x60 */
    uint32_t LastErrorValue;          /* 0x68 */
    uint32_t CountOfOwnedCriticalSec; /* 0x6C */
} GOROS_TEB;

typedef struct
{
    uint64_t load_base;
    uint64_t preferred_base;
    int64_t  reloc_delta;
    uint64_t entry;
    uint64_t image_size;
    uint32_t section_count;
    uint32_t import_count;
    uint32_t reloc_count;
    GOROS_PEB* peb;
    GOROS_TEB* teb;
} pe64_image_info_t;

/* Win32 API & DLL shim arayuzu (kernel/loader/win32_api.c) */
void     win32_runtime_init(GOROS_PEB* peb, GOROS_TEB* teb, const char* cmdline, uint64_t heap_base, uint64_t heap_size);
uint64_t win32_resolve_import(const char* dll_name, const char* func_name);
uint32_t win32_get_last_error(void);
void     win32_set_last_error(uint32_t err);
void     win32_exit_process_notify(int exit_code) GOROS_NORETURN;
void     win32_set_stdout_hook(void (*hook)(char ch, void* ctx), void* ctx);
void     win32_stdout_emit_char(char ch);

/* PE32+ Yukleyici arayuzu (kernel/loader/pe64.c) */
int pe64_validate(const uint8_t* data, size_t size);
int pe64_load_from_memory(const uint8_t* data, size_t size, const char* cmdline, pe64_image_info_t* out_info);
int pe64_load_from_vfs(const char* path, pe64_image_info_t* out_info);
int pe64_exec(const char* path, int* out_exit_code);
int pe64_exec_args(const char* path, const char* cmdline, int* out_exit_code);

#endif /* GOROS_PE64_H */
