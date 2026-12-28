#include "kernel.h"
#include "zip_extract.h"

#define ZIP_MAX_ARCHIVE_SIZE   (16U * 1024U * 1024U)
#define ZIP_MAX_ENTRY_SIZE     (16U * 1024U * 1024U)

#define ZIP_SIG_LOCAL_HEADER   0x04034B50U
#define ZIP_SIG_CENTRAL_HEADER 0x02014B50U
#define ZIP_SIG_END_CENTRAL    0x06054B50U

static char zip_tolower(char c)
{
    if (c >= 'A' && c <= 'Z')
        return (char)(c + ('a' - 'A'));
    return c;
}

int zip_is_archive_name(const char* name)
{
    if (name == NULL) return 0;
    size_t len = strlen(name);
    if (len < 4U) return 0;
    return zip_tolower(name[len - 4U]) == '.' &&
           zip_tolower(name[len - 3U]) == 'z' &&
           zip_tolower(name[len - 2U]) == 'i' &&
           zip_tolower(name[len - 1U]) == 'p';
}

static uint16_t zip_rd16(const uint8_t* p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t zip_rd32(const uint8_t* p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

/* ==================== Raw RFC 1951 DEFLATE Inflate ==================== */

typedef struct
{
    const uint8_t* src;
    size_t         len;
    size_t         pos;
    uint32_t       bitbuf;
    int            bitcnt;
} zip_bits_t;

typedef struct
{
    int16_t counts[16];
    int16_t syms[320];
} zip_huff_t;

static uint32_t zip_read_bits(zip_bits_t* b, int n)
{
    while (b->bitcnt < n)
    {
        if (b->pos >= b->len) break;
        b->bitbuf |= ((uint32_t)b->src[b->pos++]) << b->bitcnt;
        b->bitcnt += 8;
    }
    uint32_t v = b->bitbuf & ((n >= 32) ? 0xFFFFFFFFU : ((1U << n) - 1U));
    b->bitbuf >>= n;
    b->bitcnt -= n;
    if (b->bitcnt < 0) b->bitcnt = 0;
    return v;
}

static void zip_build_huff(zip_huff_t* h, const uint8_t* lengths, int num)
{
    memset(h->counts, 0, sizeof(h->counts));
    for (int i = 0; i < num; i++)
    {
        if (lengths[i] < 16)
            h->counts[lengths[i]]++;
    }
    int16_t offsets[16];
    offsets[1] = 0;
    for (int i = 1; i < 15; i++)
        offsets[i + 1] = (int16_t)(offsets[i] + h->counts[i]);
    for (int i = 0; i < num; i++)
    {
        if (lengths[i] > 0 && lengths[i] < 16)
            h->syms[offsets[lengths[i]]++] = (int16_t)i;
    }
}

static int zip_decode_sym(zip_bits_t* b, const zip_huff_t* h)
{
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= 15; len++)
    {
        code |= (int)zip_read_bits(b, 1);
        int count = h->counts[len];
        if (code - count < first)
            return h->syms[index + (code - first)];
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    return -1;
}

static int zip_inflate_raw(const uint8_t* in, size_t in_len,
                           uint8_t* out, size_t out_cap, size_t* out_len)
{
    static const uint16_t len_base[29] = {
        3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258
    };
    static const uint8_t len_ext[29] = {
        0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0
    };
    static const uint16_t dist_base[30] = {
        1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,
        1025,1537,2049,3073,4097,6145,8193,12289,16385,24577
    };
    static const uint8_t dist_ext[30] = {
        0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13
    };
    static const uint8_t cl_order[19] = {
        16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15
    };

    zip_bits_t br = { in, in_len, 0, 0, 0 };
    size_t op = 0;
    int bfinal = 0;

    while (!bfinal)
    {
        bfinal = (int)zip_read_bits(&br, 1);
        int btype = (int)zip_read_bits(&br, 2);

        if (btype == 0)
        {
            int drop = br.bitcnt & 7;
            if (drop) (void)zip_read_bits(&br, drop);
            if (br.pos + 4U > br.len) return -1;
            uint16_t blen = (uint16_t)br.src[br.pos] | ((uint16_t)br.src[br.pos + 1] << 8);
            br.pos += 4U;
            if (br.pos + blen > br.len || op + blen > out_cap) return -1;
            if (blen > 0) memcpy(out + op, br.src + br.pos, blen);
            br.pos += blen;
            op += blen;
            continue;
        }
        if (btype != 1 && btype != 2) return -1;

        zip_huff_t lit_h, dist_h;
        if (btype == 1)
        {
            uint8_t ll[288], dl[32];
            for (int i = 0; i <= 143; i++) ll[i] = 8;
            for (int i = 144; i <= 255; i++) ll[i] = 9;
            for (int i = 256; i <= 279; i++) ll[i] = 7;
            for (int i = 280; i <= 287; i++) ll[i] = 8;
            for (int i = 0; i < 32; i++) dl[i] = 5;
            zip_build_huff(&lit_h, ll, 288);
            zip_build_huff(&dist_h, dl, 32);
        }
        else
        {
            int hlit = (int)zip_read_bits(&br, 5) + 257;
            int hdist = (int)zip_read_bits(&br, 5) + 1;
            int hclen = (int)zip_read_bits(&br, 4) + 4;
            if (hlit > 286 || hdist > 30) return -1;
            uint8_t cll[19];
            memset(cll, 0, sizeof(cll));
            for (int i = 0; i < hclen; i++)
                cll[cl_order[i]] = (uint8_t)zip_read_bits(&br, 3);
            zip_huff_t cl_h;
            zip_build_huff(&cl_h, cll, 19);

            uint8_t lengths[320];
            memset(lengths, 0, sizeof(lengths));
            int total = hlit + hdist;
            int idx = 0;
            while (idx < total)
            {
                int sym = zip_decode_sym(&br, &cl_h);
                if (sym < 0) return -1;
                if (sym < 16)
                {
                    lengths[idx++] = (uint8_t)sym;
                }
                else
                {
                    int rep = 0;
                    uint8_t val = 0;
                    if (sym == 16)
                    {
                        if (idx == 0) return -1;
                        val = lengths[idx - 1];
                        rep = (int)zip_read_bits(&br, 2) + 3;
                    }
                    else if (sym == 17)
                    {
                        rep = (int)zip_read_bits(&br, 3) + 3;
                    }
                    else
                    {
                        rep = (int)zip_read_bits(&br, 7) + 11;
                    }
                    if (idx + rep > total) return -1;
                    while (rep-- > 0) lengths[idx++] = val;
                }
            }
            zip_build_huff(&lit_h, lengths, hlit);
            zip_build_huff(&dist_h, lengths + hlit, hdist);
        }

        for (;;)
        {
            int sym = zip_decode_sym(&br, &lit_h);
            if (sym < 0) return -1;
            if (sym < 256)
            {
                if (op >= out_cap) return -1;
                out[op++] = (uint8_t)sym;
            }
            else if (sym == 256)
            {
                break;
            }
            else
            {
                int li = sym - 257;
                if (li < 0 || li >= 29) return -1;
                uint32_t mlen = (uint32_t)len_base[li] + zip_read_bits(&br, len_ext[li]);
                int dsym = zip_decode_sym(&br, &dist_h);
                if (dsym < 0 || dsym >= 30) return -1;
                uint32_t dist = (uint32_t)dist_base[dsym] + zip_read_bits(&br, dist_ext[dsym]);
                if (dist == 0 || dist > op || op + mlen > out_cap) return -1;
                for (uint32_t k = 0; k < mlen; k++)
                {
                    out[op] = out[op - dist];
                    op++;
                }
            }
        }
    }

    if (out_len != NULL) *out_len = op;
    return 0;
}

/* ==================== Yol & VFS Yardimcilari ==================== */

static int zip_sanitize_entry_name(const char* raw, size_t raw_len, char* out, size_t out_cap)
{
    if (raw == NULL || out == NULL || out_cap < 2U) return -1;
    size_t j = 0;
    for (size_t i = 0; i < raw_len && j + 1U < out_cap; i++)
    {
        char c = raw[i];
        if (c == '\\') c = '/';
        if (c == '\0') break;
        if (j == 0 && c == '/') continue; /* basdaki '/' karakterini atla */
        if (c == '/' && j > 0 && out[j - 1] == '/') continue;
        out[j++] = c;
    }
    out[j] = '\0';
    if (j == 0) return -1;

    /* Path traversal kontrolu ("..") */
    const char* p = out;
    while (*p != '\0')
    {
        while (*p == '/') p++;
        if (*p == '\0') break;
        if (p[0] == '.' && p[1] == '.' && (p[2] == '/' || p[2] == '\0'))
            return -1;
        while (*p != '\0' && *p != '/') p++;
    }
    return 0;
}

static void zip_join_path(const char* base, const char* rel, char* out, size_t out_cap)
{
    if (base == NULL || base[0] == '\0' || strcmp(base, "/") == 0)
        snprintf(out, out_cap, "/%s", rel);
    else
    {
        size_t bl = strlen(base);
        if (base[bl - 1] == '/')
            snprintf(out, out_cap, "%s%s", base, rel);
        else
            snprintf(out, out_cap, "%s/%s", base, rel);
    }
    /* Sondaki '/' karakterini temizle (kok haric) */
    size_t ol = strlen(out);
    while (ol > 1U && out[ol - 1] == '/')
        out[--ol] = '\0';
}

static int zip_ensure_dir(const char* path)
{
    if (path == NULL || path[0] == '\0') return -1;
    if (strcmp(path, "/") == 0) return 0;
    if (vfs_lookup(path) != NULL) return 0;

    char tmp[VFS_PATH_MAX];
    strncpy(tmp, path, sizeof(tmp) - 1);
    tmp[sizeof(tmp) - 1] = '\0';

    size_t len = strlen(tmp);
    for (size_t i = 1; i <= len; i++)
    {
        if (tmp[i] == '/' || tmp[i] == '\0')
        {
            char saved = tmp[i];
            tmp[i] = '\0';
            if (vfs_lookup(tmp) == NULL)
            {
                if (vfs_create(tmp, VFS_TYPE_DIRECTORY) != 0)
                    return -1;
            }
            tmp[i] = saved;
        }
    }
    return 0;
}

static int zip_ensure_parent_dirs(const char* full_path)
{
    char tmp[VFS_PATH_MAX];
    strncpy(tmp, full_path, sizeof(tmp) - 1);
    tmp[sizeof(tmp) - 1] = '\0';

    char* last_slash = NULL;
    for (char* p = tmp; *p != '\0'; p++)
    {
        if (*p == '/') last_slash = p;
    }
    if (last_slash == NULL || last_slash == tmp)
        return 0;
    *last_slash = '\0';
    return zip_ensure_dir(tmp);
}

static int zip_extract_single_entry(const uint8_t* archive, size_t archive_len,
                                    uint32_t local_off, uint16_t method,
                                    uint32_t comp_size, uint32_t uncomp_size,
                                    const char* raw_name, uint16_t raw_name_len,
                                    const char* dest_dir,
                                    int* out_files, int* out_dirs)
{
    if ((size_t)local_off + 30U > archive_len) return -1;
    if (zip_rd32(archive + local_off) != ZIP_SIG_LOCAL_HEADER) return -1;

    uint16_t lh_fname_len = zip_rd16(archive + local_off + 26U);
    uint16_t lh_extra_len = zip_rd16(archive + local_off + 28U);
    size_t data_off = (size_t)local_off + 30U + (size_t)lh_fname_len + (size_t)lh_extra_len;
    if (data_off > archive_len || data_off + (size_t)comp_size > archive_len)
        return -1;

    char rel[VFS_PATH_MAX];
    if (zip_sanitize_entry_name(raw_name, raw_name_len, rel, sizeof(rel)) != 0)
        return 0; /* guvenli olmayan veya bos girisi atla */

    size_t rlen = strlen(rel);
    int is_dir = (rlen > 0 && rel[rlen - 1] == '/');

    char full_path[VFS_PATH_MAX];
    zip_join_path(dest_dir, rel, full_path, sizeof(full_path));

    if (is_dir)
    {
        if (zip_ensure_dir(full_path) == 0 && out_dirs != NULL)
            (*out_dirs)++;
        return 0;
    }

    if (zip_ensure_parent_dirs(full_path) != 0)
        return -1;

    if (uncomp_size > ZIP_MAX_ENTRY_SIZE)
        return -1;

    const uint8_t* payload = archive + data_off;
    uint8_t* decoded = NULL;
    size_t decoded_len = 0;

    if (method == 0U) /* Stored */
    {
        decoded_len = comp_size;
    }
    else if (method == 8U) /* Deflate */
    {
        size_t alloc_cap = (uncomp_size > 0U) ? (size_t)uncomp_size : 1U;
        decoded = (uint8_t*)kmalloc(alloc_cap);
        if (decoded == NULL) return -1;
        if (uncomp_size > 0U)
        {
            if (zip_inflate_raw(payload, comp_size, decoded, uncomp_size, &decoded_len) != 0)
            {
                kfree(decoded);
                return -1;
            }
        }
        payload = decoded;
    }
    else
    {
        /* Desteklenmeyen sikistirma metodu */
        return 0;
    }

    vfs_node_t* existing = vfs_lookup(full_path);
    if (existing == NULL)
    {
        if (vfs_create(full_path, VFS_TYPE_FILE) != 0)
        {
            if (decoded != NULL) kfree(decoded);
            return -1;
        }
        existing = vfs_lookup(full_path);
    }
    if (existing != NULL && decoded_len > 0U)
    {
        vfs_write(existing, payload, decoded_len, 0);
    }

    if (decoded != NULL) kfree(decoded);
    if (out_files != NULL) (*out_files)++;
    return 0;
}

int zip_extract_to_dir(const char* zip_path, const char* dest_dir,
                       int* out_files, int* out_dirs)
{
    if (out_files != NULL) *out_files = 0;
    if (out_dirs != NULL) *out_dirs = 0;
    if (zip_path == NULL || dest_dir == NULL) return -1;

    vfs_node_t* znode = vfs_lookup(zip_path);
    if (znode == NULL || znode->type != VFS_TYPE_FILE)
        return -1;
    if (znode->size == 0 || znode->size > ZIP_MAX_ARCHIVE_SIZE)
        return -2;

    size_t zlen = (size_t)znode->size;
    uint8_t* buf = (uint8_t*)kmalloc(zlen);
    if (buf == NULL)
        return -3;

    int rd = vfs_read(znode, buf, zlen, 0);
    if (rd <= 0 || (size_t)rd < 22U)
    {
        kfree(buf);
        return -4;
    }
    zlen = (size_t)rd;

    int files = 0;
    int dirs = 0;
    int errors = 0;

    /* 1) End of Central Directory (EOCD) kaydini sondan geriye ara */
    int found_eocd = 0;
    size_t eocd_pos = 0;
    size_t min_pos = (zlen > 65557U) ? (zlen - 65557U) : 0U;
    for (size_t p = zlen - 22U; ; p--)
    {
        if (zip_rd32(buf + p) == ZIP_SIG_END_CENTRAL)
        {
            eocd_pos = p;
            found_eocd = 1;
            break;
        }
        if (p == min_pos) break;
    }

    if (found_eocd)
    {
        uint16_t total_entries = zip_rd16(buf + eocd_pos + 10U);
        uint32_t cd_size = zip_rd32(buf + eocd_pos + 12U);
        uint32_t cd_off = zip_rd32(buf + eocd_pos + 16U);
        size_t cur = cd_off;
        size_t end = (size_t)cd_off + (size_t)cd_size;
        if (end > zlen) end = zlen;

        for (uint16_t i = 0; i < total_entries && cur + 46U <= end; i++)
        {
            if (zip_rd32(buf + cur) != ZIP_SIG_CENTRAL_HEADER)
                break;
            uint16_t method = zip_rd16(buf + cur + 10U);
            uint32_t comp_size = zip_rd32(buf + cur + 20U);
            uint32_t uncomp_size = zip_rd32(buf + cur + 24U);
            uint16_t fname_len = zip_rd16(buf + cur + 28U);
            uint16_t extra_len = zip_rd16(buf + cur + 30U);
            uint16_t comment_len = zip_rd16(buf + cur + 32U);
            uint32_t local_off = zip_rd32(buf + cur + 42U);

            if (cur + 46U + fname_len > end) break;
            const char* raw_name = (const char*)(buf + cur + 46U);
            if (zip_extract_single_entry(buf, zlen, local_off, method,
                                         comp_size, uncomp_size,
                                         raw_name, fname_len, dest_dir,
                                         &files, &dirs) != 0)
            {
                errors++;
            }
            cur += 46U + (size_t)fname_len + (size_t)extra_len + (size_t)comment_len;
        }
    }
    else
    {
        /* 2) Yedek: Dogrudan Local File Header taramasi */
        size_t cur = 0;
        while (cur + 30U <= zlen)
        {
            if (zip_rd32(buf + cur) != ZIP_SIG_LOCAL_HEADER)
                break;
            uint16_t method = zip_rd16(buf + cur + 8U);
            uint32_t comp_size = zip_rd32(buf + cur + 18U);
            uint32_t uncomp_size = zip_rd32(buf + cur + 22U);
            uint16_t fname_len = zip_rd16(buf + cur + 26U);
            uint16_t extra_len = zip_rd16(buf + cur + 28U);
            if (cur + 30U + fname_len > zlen) break;
            const char* raw_name = (const char*)(buf + cur + 30U);
            if (zip_extract_single_entry(buf, zlen, (uint32_t)cur, method,
                                         comp_size, uncomp_size,
                                         raw_name, fname_len, dest_dir,
                                         &files, &dirs) != 0)
            {
                errors++;
            }
            cur += 30U + (size_t)fname_len + (size_t)extra_len + (size_t)comp_size;
        }
    }

    kfree(buf);
    if (out_files != NULL) *out_files = files;
    if (out_dirs != NULL) *out_dirs = dirs;
    if (files == 0 && dirs == 0 && errors > 0)
        return -5;
    return 0;
}
