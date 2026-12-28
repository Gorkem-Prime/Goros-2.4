#include "kernel.h"
#include "pe64.h"
#include "clr.h"

/* GOROS 2.4 - Minimal .NET / CLR (CIL Bytecode) Yorumlayici
 *
 * Ozellikler:
 *   - PE32 / PE32+ icindeki COR20 (CLR) basligini ve BSJB metadata akislarini okur
 *   - #~, #Strings ve #US (UTF-16LE user strings) akislarini cozer
 *   - EntryPointToken (MethodDef 0x06xxxxxx) uzerinden Main() govdesini bulur
 *   - Tiny & Fat CIL method header destekler
 *   - Temel CIL opcode'lari: ldstr, ldc, ldloc/stloc, ldarg, add/sub/mul/div/rem,
 *     bit islemleri, dallanma (br/brfalse/brtrue/beq/blt/bgt...), call/callvirt, ret
 *   - Yerlesik BCL metodlari: Console.WriteLine/Write/Beep, Environment.Exit
 *   - Son konsol ciktisini Explorer sonuc penceresi icin saklar
 */

#define CLR_OUTPUT_MAX 1024
#define CLR_STACK_MAX  128
#define CLR_LOCALS_MAX 32
#define CLR_MAX_TABLES 64

static char clr_last_output[CLR_OUTPUT_MAX];
static size_t clr_last_output_len = 0;

static void clr_out_reset(void)
{
    clr_last_output[0] = '\0';
    clr_last_output_len = 0;
}

static void clr_out_append(const char* s)
{
    if (s == NULL) return;
    while (*s != '\0')
    {
        win32_stdout_emit_char(*s);
        if (clr_last_output_len + 1 < CLR_OUTPUT_MAX)
            clr_last_output[clr_last_output_len++] = *s;
        s++;
    }
    clr_last_output[clr_last_output_len] = '\0';
}

static void clr_out_append_int(int64_t v)
{
    char buf[32];
    snprintf(buf, sizeof(buf), "%lld", (long long)v);
    clr_out_append(buf);
}

void clr_get_last_output(char* dst, size_t max_len)
{
    if (dst == NULL || max_len == 0) return;
    strncpy(dst, clr_last_output, max_len - 1);
    dst[max_len - 1] = '\0';
}

static uint32_t read_u16(const uint8_t* p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static uint32_t read_u32(const uint8_t* p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int32_t read_i32(const uint8_t* p)
{
    return (int32_t)read_u32(p);
}

static int64_t read_i64(const uint8_t* p)
{
    uint64_t lo = (uint64_t)read_u32(p);
    uint64_t hi = (uint64_t)read_u32(p + 4);
    return (int64_t)(lo | (hi << 32));
}

static uint32_t pe_rva_to_off(const uint8_t* data, size_t size, uint32_t rva)
{
    if (size < sizeof(IMAGE_DOS_HEADER)) return 0;
    const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)data;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0) return 0;

    uint32_t nt_off = (uint32_t)dos->e_lfanew;
    if (nt_off + 24 > (uint32_t)size) return 0;
    const IMAGE_FILE_HEADER* fh = (const IMAGE_FILE_HEADER*)(data + nt_off + 4);
    uint32_t sec_off = nt_off + 24 + fh->SizeOfOptionalHeader;

    for (uint16_t i = 0; i < fh->NumberOfSections; i++)
    {
        uint32_t s = sec_off + (uint32_t)i * sizeof(IMAGE_SECTION_HEADER);
        if (s + sizeof(IMAGE_SECTION_HEADER) > (uint32_t)size) break;
        const IMAGE_SECTION_HEADER* sh = (const IMAGE_SECTION_HEADER*)(data + s);
        uint32_t span = (sh->VirtualSize > sh->SizeOfRawData) ? sh->VirtualSize : sh->SizeOfRawData;
        if (rva >= sh->VirtualAddress && rva < sh->VirtualAddress + span)
        {
            uint32_t off = sh->PointerToRawData + (rva - sh->VirtualAddress);
            return (off < (uint32_t)size) ? off : 0;
        }
    }
    return 0;
}

static int clr_get_com_dir(const uint8_t* data, size_t size, IMAGE_DATA_DIRECTORY* out_dir)
{
    if (data == NULL || size < sizeof(IMAGE_DOS_HEADER)) return 0;
    const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)data;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0) return 0;

    uint32_t nt_off = (uint32_t)dos->e_lfanew;
    if (nt_off + 24 > (uint32_t)size) return 0;
    if (read_u32(data + nt_off) != IMAGE_NT_SIGNATURE) return 0;

    uint32_t opt_off = nt_off + 24;
    if (opt_off + 2 > (uint32_t)size) return 0;
    uint16_t magic = (uint16_t)read_u16(data + opt_off);

    uint32_t dir_off = 0;
    uint32_t num_dirs = 0;
    if (magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC && opt_off + 96 <= (uint32_t)size)
    {
        num_dirs = read_u32(data + opt_off + 92);
        dir_off = opt_off + 96;
    }
    else if (magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC && opt_off + 112 <= (uint32_t)size)
    {
        num_dirs = read_u32(data + opt_off + 108);
        dir_off = opt_off + 112;
    }
    else
        return 0;

    if (num_dirs <= IMAGE_DIRECTORY_ENTRY_COM_DESCRIPTOR) return 0;
    uint32_t com_off = dir_off + IMAGE_DIRECTORY_ENTRY_COM_DESCRIPTOR * 8;
    if (com_off + 8 > (uint32_t)size) return 0;

    uint32_t rva = read_u32(data + com_off);
    uint32_t sz  = read_u32(data + com_off + 4);
    if (rva == 0 || sz < sizeof(IMAGE_COR20_HEADER)) return 0;

    if (out_dir != NULL)
    {
        out_dir->VirtualAddress = rva;
        out_dir->Size = sz;
    }
    return 1;
}

int clr_is_dotnet_pe(const uint8_t* data, size_t size)
{
    return clr_get_com_dir(data, size, NULL);
}

typedef struct
{
    const uint8_t* data;
    size_t         size;
    const uint8_t* strings;
    uint32_t       strings_sz;
    const uint8_t* us;
    uint32_t       us_sz;
    const uint8_t* tbl_data;
    uint32_t       tbl_sz;
    uint64_t       valid_mask;
    uint8_t        heap_sizes;
    uint32_t       row_counts[CLR_MAX_TABLES];
    uint32_t       tbl_offsets[CLR_MAX_TABLES];
    uint32_t       row_sizes[CLR_MAX_TABLES];
} clr_ctx_t;

typedef struct
{
    int64_t     i;
    const char* s;
    int         is_str;
} clr_val_t;

static uint32_t clr_str_idx_sz(const clr_ctx_t* c)  { return (c->heap_sizes & 0x01) ? 4 : 2; }
static uint32_t clr_guid_idx_sz(const clr_ctx_t* c) { return (c->heap_sizes & 0x02) ? 4 : 2; }
static uint32_t clr_blob_idx_sz(const clr_ctx_t* c) { return (c->heap_sizes & 0x04) ? 4 : 2; }

static uint32_t clr_simple_idx_sz(const clr_ctx_t* c, uint32_t tbl)
{
    return (tbl < CLR_MAX_TABLES && c->row_counts[tbl] >= 65536) ? 4 : 2;
}

static uint32_t clr_coded_idx_sz(const clr_ctx_t* c, const uint8_t* tables, int n, int tag_bits)
{
    uint32_t max_rows = 0;
    for (int i = 0; i < n; i++)
    {
        uint32_t t = tables[i];
        if (t < CLR_MAX_TABLES && c->row_counts[t] > max_rows)
            max_rows = c->row_counts[t];
    }
    uint32_t limit = 1U << (16 - tag_bits);
    return (max_rows >= limit) ? 4 : 2;
}

static uint32_t read_idx(const uint8_t* p, uint32_t sz)
{
    return (sz == 4) ? read_u32(p) : read_u16(p);
}

static const char* clr_get_string(const clr_ctx_t* c, uint32_t idx)
{
    if (c->strings == NULL || idx >= c->strings_sz) return "";
    return (const char*)(c->strings + idx);
}

static uint32_t clr_decode_us(const clr_ctx_t* c, uint32_t idx, char* out, size_t max_len)
{
    if (out == NULL || max_len == 0) return 0;
    out[0] = '\0';
    if (c->us == NULL || idx >= c->us_sz) return 0;

    const uint8_t* p = c->us + idx;
    uint32_t rem = c->us_sz - idx;
    uint32_t blen = 0;
    uint32_t hlen = 0;

    if ((p[0] & 0x80) == 0)      { blen = p[0]; hlen = 1; }
    else if ((p[0] & 0xC0) == 0x80 && rem >= 2)
    { blen = ((uint32_t)(p[0] & 0x3F) << 8) | p[1]; hlen = 2; }
    else if (rem >= 4)
    { blen = ((uint32_t)(p[0] & 0x1F) << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; hlen = 4; }
    else return 0;

    if (hlen + blen > rem || blen < 1) return 0;
    uint32_t nchars = (blen - 1) / 2;
    size_t pos = 0;
    for (uint32_t i = 0; i < nchars && pos + 1 < max_len; i++)
    {
        uint16_t ch = (uint16_t)read_u16(p + hlen + i * 2);
        out[pos++] = (ch < 128) ? (char)ch : '?';
    }
    out[pos] = '\0';
    return (uint32_t)pos;
}

static void clr_compute_table_layout(clr_ctx_t* c)
{
    static const uint8_t t_res_scope[]     = {0x00, 0x1A, 0x23, 0x01};
    static const uint8_t t_type_def_ref[]  = {0x02, 0x01, 0x1B};
    static const uint8_t t_memberref_par[] = {0x02, 0x01, 0x1A, 0x06, 0x1B};
    static const uint8_t t_has_const[]     = {0x04, 0x08, 0x17};
    static const uint8_t t_has_cattr[]     = {0x06, 0x04, 0x01, 0x02, 0x08, 0x09, 0x0A, 0x00, 0x0E, 0x17, 0x14, 0x11, 0x1A, 0x1B, 0x20, 0x23, 0x26, 0x27, 0x2A, 0x2C, 0x2B};

    uint32_t s = clr_str_idx_sz(c);
    uint32_t g = clr_guid_idx_sz(c);
    uint32_t b = clr_blob_idx_sz(c);

    c->row_sizes[0x00] = 2 + s + g * 3; /* Module */
    c->row_sizes[0x01] = clr_coded_idx_sz(c, t_res_scope, 4, 2) + s * 2; /* TypeRef */
    c->row_sizes[0x02] = 4 + s * 2 + clr_coded_idx_sz(c, t_type_def_ref, 3, 2) + clr_simple_idx_sz(c, 0x04) + clr_simple_idx_sz(c, 0x06); /* TypeDef */
    c->row_sizes[0x04] = 2 + s + b; /* Field */
    c->row_sizes[0x06] = 4 + 2 + 2 + s + b + clr_simple_idx_sz(c, 0x08); /* MethodDef */
    c->row_sizes[0x08] = 2 + 2 + s; /* Param */
    c->row_sizes[0x09] = clr_simple_idx_sz(c, 0x02) + clr_coded_idx_sz(c, t_type_def_ref, 3, 2); /* InterfaceImpl */
    c->row_sizes[0x0A] = clr_coded_idx_sz(c, t_memberref_par, 5, 3) + s + b; /* MemberRef */
    c->row_sizes[0x0B] = 2 + clr_coded_idx_sz(c, t_has_const, 3, 2) + b; /* Constant */
    c->row_sizes[0x0C] = clr_coded_idx_sz(c, t_has_cattr, 21, 5) + clr_coded_idx_sz(c, t_has_cattr, 2, 3) + b; /* CustomAttribute (approx) */

    /* Tablo ofsetlerini sirayla hesapla */
    uint32_t off = 0;
    for (uint32_t t = 0; t <= 0x0A; t++)
    {
        c->tbl_offsets[t] = off;
        if (c->valid_mask & (1ULL << t))
            off += c->row_counts[t] * c->row_sizes[t];
    }
}

static uint32_t clr_get_methoddef_rva(const clr_ctx_t* c, uint32_t row1)
{
    if (row1 == 0 || row1 > c->row_counts[CLR_TBL_METHODDEF]) return 0;
    uint32_t off = c->tbl_offsets[CLR_TBL_METHODDEF] + (row1 - 1) * c->row_sizes[CLR_TBL_METHODDEF];
    if (off + 4 > c->tbl_sz) return 0;
    return read_u32(c->tbl_data + off);
}

static const char* clr_get_memberref_name(const clr_ctx_t* c, uint32_t row1)
{
    if (row1 == 0 || row1 > c->row_counts[CLR_TBL_MEMBERREF]) return "";
    static const uint8_t t_memberref_par[] = {0x02, 0x01, 0x1A, 0x06, 0x1B};
    uint32_t par_sz = clr_coded_idx_sz(c, t_memberref_par, 5, 3);
    uint32_t off = c->tbl_offsets[CLR_TBL_MEMBERREF] + (row1 - 1) * c->row_sizes[CLR_TBL_MEMBERREF];
    if (off + par_sz + clr_str_idx_sz(c) > c->tbl_sz) return "";
    uint32_t name_idx = read_idx(c->tbl_data + off + par_sz, clr_str_idx_sz(c));
    return clr_get_string(c, name_idx);
}

static const char* clr_get_methoddef_name(const clr_ctx_t* c, uint32_t row1)
{
    if (row1 == 0 || row1 > c->row_counts[CLR_TBL_METHODDEF]) return "";
    uint32_t off = c->tbl_offsets[CLR_TBL_METHODDEF] + (row1 - 1) * c->row_sizes[CLR_TBL_METHODDEF];
    if (off + 8 + clr_str_idx_sz(c) > c->tbl_sz) return "";
    uint32_t name_idx = read_idx(c->tbl_data + off + 8, clr_str_idx_sz(c));
    return clr_get_string(c, name_idx);
}

static int clr_exec_method(const clr_ctx_t* c, uint32_t method_rva, int* out_exit_code, int depth)
{
    if (depth > 8 || method_rva == 0) return GOROS_ERR_INVALID;
    uint32_t off = pe_rva_to_off(c->data, c->size, method_rva);
    if (off == 0 || off >= c->size) return GOROS_ERR_INVALID;

    uint8_t hdr0 = c->data[off];
    uint32_t code_off = 0;
    uint32_t code_sz  = 0;

    if ((hdr0 & 0x03) == CLR_COR_ILMETHOD_TINY_FORMAT)
    {
        code_sz  = (uint32_t)(hdr0 >> 2);
        code_off = off + 1;
    }
    else if ((hdr0 & 0x03) == CLR_COR_ILMETHOD_FAT_FORMAT)
    {
        if (off + 12 > c->size) return GOROS_ERR_INVALID;
        uint32_t hdr_dwords = (read_u16(c->data + off) >> 12) & 0x0F;
        code_sz  = read_u32(c->data + off + 4);
        code_off = off + hdr_dwords * 4;
    }
    else
        return GOROS_ERR_UNSUPPORTED;

    if (code_off + code_sz > c->size) return GOROS_ERR_INVALID;

    const uint8_t* il = c->data + code_off;
    uint32_t ip = 0;

    clr_val_t stack[CLR_STACK_MAX];
    int sp = 0;
    clr_val_t locals[CLR_LOCALS_MAX];
    memset(locals, 0, sizeof(locals));
    char str_pool[8][128];
    int str_idx = 0;

    while (ip < code_sz)
    {
        uint8_t op = il[ip++];
        switch (op)
        {
        case 0x00: /* nop */
            break;
        case 0x02: case 0x03: case 0x04: case 0x05: /* ldarg.0..3 */
            if (sp < CLR_STACK_MAX) { stack[sp].i = 0; stack[sp].s = ""; stack[sp].is_str = 0; sp++; }
            break;
        case 0x06: case 0x07: case 0x08: case 0x09: /* ldloc.0..3 */
            if (sp < CLR_STACK_MAX) stack[sp++] = locals[op - 0x06];
            break;
        case 0x0A: case 0x0B: case 0x0C: case 0x0D: /* stloc.0..3 */
            if (sp > 0) locals[op - 0x0A] = stack[--sp];
            break;
        case 0x11: /* ldloc.s */
            if (ip < code_sz && sp < CLR_STACK_MAX)
            {
                uint8_t idx = il[ip++];
                if (idx < CLR_LOCALS_MAX) stack[sp++] = locals[idx];
            }
            break;
        case 0x13: /* stloc.s */
            if (ip < code_sz && sp > 0)
            {
                uint8_t idx = il[ip++];
                if (idx < CLR_LOCALS_MAX) locals[idx] = stack[--sp];
            }
            break;
        case 0x14: /* ldnull */
            if (sp < CLR_STACK_MAX) { stack[sp].i = 0; stack[sp].s = ""; stack[sp].is_str = 1; sp++; }
            break;
        case 0x15: case 0x16: case 0x17: case 0x18: case 0x19:
        case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E: /* ldc.i4.m1..8 */
            if (sp < CLR_STACK_MAX) { stack[sp].i = (int64_t)op - 0x16; stack[sp].s = NULL; stack[sp].is_str = 0; sp++; }
            break;
        case 0x1F: /* ldc.i4.s */
            if (ip < code_sz && sp < CLR_STACK_MAX)
            {
                stack[sp].i = (int64_t)(int8_t)il[ip++];
                stack[sp].s = NULL; stack[sp].is_str = 0; sp++;
            }
            break;
        case 0x20: /* ldc.i4 */
            if (ip + 4 <= code_sz && sp < CLR_STACK_MAX)
            {
                stack[sp].i = (int64_t)read_i32(il + ip); ip += 4;
                stack[sp].s = NULL; stack[sp].is_str = 0; sp++;
            }
            break;
        case 0x21: /* ldc.i8 */
            if (ip + 8 <= code_sz && sp < CLR_STACK_MAX)
            {
                stack[sp].i = read_i64(il + ip); ip += 8;
                stack[sp].s = NULL; stack[sp].is_str = 0; sp++;
            }
            break;
        case 0x25: /* dup */
            if (sp > 0 && sp < CLR_STACK_MAX) { stack[sp] = stack[sp - 1]; sp++; }
            break;
        case 0x26: /* pop */
            if (sp > 0) sp--;
            break;
        case 0x28: /* call */
        case 0x6F: /* callvirt */
        {
            if (ip + 4 > code_sz) return GOROS_ERR_INVALID;
            uint32_t tok = read_u32(il + ip); ip += 4;
            uint32_t tbl = tok >> 24;
            uint32_t row = tok & 0x00FFFFFFU;

            if (tbl == CLR_TBL_MEMBERREF)
            {
                const char* mname = clr_get_memberref_name(c, row);
                if (strcmp(mname, "WriteLine") == 0)
                {
                    if (sp > 0)
                    {
                        clr_val_t v = stack[--sp];
                        if (v.is_str && v.s != NULL) clr_out_append(v.s);
                        else clr_out_append_int(v.i);
                    }
                    clr_out_append("\n");
                }
                else if (strcmp(mname, "Write") == 0)
                {
                    if (sp > 0)
                    {
                        clr_val_t v = stack[--sp];
                        if (v.is_str && v.s != NULL) clr_out_append(v.s);
                        else clr_out_append_int(v.i);
                    }
                }
                else if (strcmp(mname, "Beep") == 0)
                {
                    audio_beep(660, 80);
                }
                else if (strcmp(mname, "Exit") == 0)
                {
                    int ec = (sp > 0) ? (int)stack[--sp].i : 0;
                    if (out_exit_code != NULL) *out_exit_code = ec;
                    return GOROS_OK;
                }
                else
                {
                    log_debug("clr: atlanan MemberRef cagri: %s", mname);
                }
            }
            else if (tbl == CLR_TBL_METHODDEF)
            {
                const char* mname = clr_get_methoddef_name(c, row);
                uint32_t target_rva = clr_get_methoddef_rva(c, row);
                if (target_rva != 0 && strcmp(mname, ".ctor") != 0)
                    clr_exec_method(c, target_rva, out_exit_code, depth + 1);
            }
            break;
        }
        case 0x2A: /* ret */
            if (out_exit_code != NULL)
                *out_exit_code = (sp > 0 && !stack[sp - 1].is_str) ? (int)stack[sp - 1].i : 0;
            return GOROS_OK;

        case 0x2B: /* br.s */
            if (ip < code_sz) { int8_t d = (int8_t)il[ip++]; ip = (uint32_t)((int32_t)ip + d); }
            break;
        case 0x2C: /* brfalse.s */
            if (ip < code_sz)
            {
                int8_t d = (int8_t)il[ip++];
                clr_val_t v = (sp > 0) ? stack[--sp] : (clr_val_t){0, NULL, 0};
                if (v.i == 0 && !v.is_str) ip = (uint32_t)((int32_t)ip + d);
            }
            break;
        case 0x2D: /* brtrue.s */
            if (ip < code_sz)
            {
                int8_t d = (int8_t)il[ip++];
                clr_val_t v = (sp > 0) ? stack[--sp] : (clr_val_t){0, NULL, 0};
                if (v.i != 0 || (v.is_str && v.s && v.s[0])) ip = (uint32_t)((int32_t)ip + d);
            }
            break;
        case 0x38: /* br */
            if (ip + 4 <= code_sz) { int32_t d = read_i32(il + ip); ip += 4; ip = (uint32_t)((int32_t)ip + d); }
            break;
        case 0x58: if (sp >= 2) { stack[sp-2].i += stack[sp-1].i; sp--; } break;
        case 0x59: if (sp >= 2) { stack[sp-2].i -= stack[sp-1].i; sp--; } break;
        case 0x5A: if (sp >= 2) { stack[sp-2].i *= stack[sp-1].i; sp--; } break;
        case 0x5B: if (sp >= 2 && stack[sp-1].i != 0) { stack[sp-2].i /= stack[sp-1].i; sp--; } break;
        case 0x5D: if (sp >= 2 && stack[sp-1].i != 0) { stack[sp-2].i %= stack[sp-1].i; sp--; } break;
        case 0x5F: if (sp >= 2) { stack[sp-2].i &= stack[sp-1].i; sp--; } break;
        case 0x60: if (sp >= 2) { stack[sp-2].i |= stack[sp-1].i; sp--; } break;
        case 0x61: if (sp >= 2) { stack[sp-2].i ^= stack[sp-1].i; sp--; } break;
        case 0x65: if (sp >= 1) stack[sp-1].i = -stack[sp-1].i; break;
        case 0x66: if (sp >= 1) stack[sp-1].i = ~stack[sp-1].i; break;
        case 0x69: case 0x6A: break; /* conv.i4 / conv.i8 */
        case 0x72: /* ldstr */
        {
            if (ip + 4 > code_sz) return GOROS_ERR_INVALID;
            uint32_t tok = read_u32(il + ip); ip += 4;
            uint32_t us_idx = tok & 0x00FFFFFFU;
            char* buf = str_pool[str_idx & 7];
            str_idx++;
            clr_decode_us(c, us_idx, buf, 128);
            if (sp < CLR_STACK_MAX) { stack[sp].i = 0; stack[sp].s = buf; stack[sp].is_str = 1; sp++; }
            break;
        }
        case 0x8C: /* box */
            if (ip + 4 <= code_sz) ip += 4;
            break;
        case 0xFE:
        {
            if (ip >= code_sz) return GOROS_ERR_INVALID;
            uint8_t op2 = il[ip++];
            if (op2 == 0x01 && sp >= 2) { stack[sp-2].i = (stack[sp-2].i == stack[sp-1].i) ? 1 : 0; sp--; }
            else if (op2 == 0x02 && sp >= 2) { stack[sp-2].i = (stack[sp-2].i > stack[sp-1].i) ? 1 : 0; sp--; }
            else if (op2 == 0x04 && sp >= 2) { stack[sp-2].i = (stack[sp-2].i < stack[sp-1].i) ? 1 : 0; sp--; }
            break;
        }
        default:
            log_debug("clr: bilinmeyen opcode 0x%02x (ip=%u)", op, ip - 1);
            break;
        }
    }

    if (out_exit_code != NULL) *out_exit_code = 0;
    return GOROS_OK;
}

int clr_exec_from_memory(const uint8_t* data, size_t size,
                         int* out_exit_code, char* out_buf, size_t out_buf_size)
{
    clr_out_reset();
    IMAGE_DATA_DIRECTORY com_dir;
    if (!clr_get_com_dir(data, size, &com_dir))
        return GOROS_ERR_INVALID;

    uint32_t cli_off = pe_rva_to_off(data, size, com_dir.VirtualAddress);
    if (cli_off == 0 || cli_off + sizeof(IMAGE_COR20_HEADER) > size)
        return GOROS_ERR_INVALID;

    const IMAGE_COR20_HEADER* cli = (const IMAGE_COR20_HEADER*)(data + cli_off);
    uint32_t ep_tok = cli->EntryPointToken;
    uint32_t md_off = pe_rva_to_off(data, size, cli->MetaData.VirtualAddress);
    if (md_off == 0 || md_off + 20 > size)
        return GOROS_ERR_INVALID;

    if (read_u32(data + md_off) != CLR_METADATA_SIG)
        return GOROS_ERR_INVALID;

    uint32_t vlen = read_u32(data + md_off + 12);
    uint32_t pos = md_off + 16 + vlen;
    if (pos & 3) pos += 4 - (pos & 3);
    if (pos + 4 > size) return GOROS_ERR_INVALID;

    uint16_t nstreams = (uint16_t)read_u16(data + pos + 2);
    pos += 4;

    clr_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.data = data;
    ctx.size = size;

    for (uint16_t i = 0; i < nstreams && pos + 8 <= size; i++)
    {
        uint32_t s_off = read_u32(data + pos);
        uint32_t s_sz  = read_u32(data + pos + 4);
        pos += 8;
        const char* s_name = (const char*)(data + pos);
        size_t nlen = strlen(s_name);
        pos += (uint32_t)nlen + 1;
        if (pos & 3) pos += 4 - (pos & 3);

        uint32_t abs = md_off + s_off;
        if (abs + s_sz > size) continue;

        if (strcmp(s_name, "#~") == 0)       { ctx.tbl_data = data + abs; ctx.tbl_sz = s_sz; }
        else if (strcmp(s_name, "#Strings") == 0) { ctx.strings = data + abs; ctx.strings_sz = s_sz; }
        else if (strcmp(s_name, "#US") == 0) { ctx.us = data + abs; ctx.us_sz = s_sz; }
    }

    if (ctx.tbl_data == NULL || ctx.tbl_sz < 24)
        return GOROS_ERR_INVALID;

    ctx.heap_sizes = ctx.tbl_data[6];
    uint64_t valid_lo = (uint64_t)read_u32(ctx.tbl_data + 8);
    uint64_t valid_hi = (uint64_t)read_u32(ctx.tbl_data + 12);
    ctx.valid_mask = valid_lo | (valid_hi << 32);

    uint32_t tpos = 24;
    for (uint32_t t = 0; t < CLR_MAX_TABLES; t++)
    {
        if (ctx.valid_mask & (1ULL << t))
        {
            if (tpos + 4 > ctx.tbl_sz) break;
            ctx.row_counts[t] = read_u32(ctx.tbl_data + tpos);
            tpos += 4;
        }
    }
    ctx.tbl_data += tpos;
    ctx.tbl_sz   -= tpos;
    clr_compute_table_layout(&ctx);

    uint32_t ep_row = ep_tok & 0x00FFFFFFU;
    uint32_t ep_rva = clr_get_methoddef_rva(&ctx, ep_row);
    if (ep_rva == 0)
    {
        log_error("clr: entry point MethodDef bulunamadi (token=0x%x)", ep_tok);
        return GOROS_ERR_INVALID;
    }

    log_info("clr: .NET assembly baslatiliyor (entry_token=0x%x, rva=0x%x)", ep_tok, ep_rva);
    int rc = clr_exec_method(&ctx, ep_rva, out_exit_code, 0);
    log_info("clr: .NET assembly tamamlandi (rc=%d, cikti='%s')", rc, clr_last_output);

    if (out_buf != NULL && out_buf_size > 0)
        clr_get_last_output(out_buf, out_buf_size);

    return rc;
}
