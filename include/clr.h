#ifndef GOROS_CLR_H
#define GOROS_CLR_H

#include "types.h"
#include "pe64.h"

/* GOROS 2.4 - Minimal .NET / CLR (CIL Bytecode) Calisma Zamani */

#define CLR_METADATA_SIG   0x424A5342U /* "BSJB" */
#define CLR_COR_ILMETHOD_TINY_FORMAT 0x02
#define CLR_COR_ILMETHOD_FAT_FORMAT  0x03

/* Metadata table IDs */
#define CLR_TBL_MODULE     0x00
#define CLR_TBL_TYPEREF    0x01
#define CLR_TBL_TYPEDEF    0x02
#define CLR_TBL_FIELD      0x04
#define CLR_TBL_METHODDEF  0x06
#define CLR_TBL_PARAM      0x08
#define CLR_TBL_MEMBERREF  0x0A

typedef struct GOROS_PACKED
{
    uint32_t cb;
    uint16_t MajorRuntimeVersion;
    uint16_t MinorRuntimeVersion;
    IMAGE_DATA_DIRECTORY MetaData;
    uint32_t Flags;
    uint32_t EntryPointToken;
    IMAGE_DATA_DIRECTORY Resources;
    IMAGE_DATA_DIRECTORY StrongNameSignature;
} IMAGE_COR20_HEADER;

/* .NET / CLR (.exe) dosyasini calistir; varsa konsol ciktisini out_buf icine yazar. */
int clr_exec_from_memory(const uint8_t* data, size_t size,
                         int* out_exit_code, char* out_buf, size_t out_buf_size);
int clr_is_dotnet_pe(const uint8_t* data, size_t size);
void clr_get_last_output(char* dst, size_t max_len);

#endif /* GOROS_CLR_H */
