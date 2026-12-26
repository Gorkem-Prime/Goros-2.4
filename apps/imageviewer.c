#include "kernel.h"

/* GOROS 2.4 Fotograf Goruntuleyici (Gercek BMP & PNG cozucu + duvar kagidi destegi) */

#define IV_MAX_FILE_BYTES (8 * 1024 * 1024)
#define IV_TOPBAR_H       36
#define IV_STATUS_H       24
#define IV_MAX_PIXELS     (2048 * 2048)

typedef struct
{
    char path[VFS_PATH_MAX];
    char title[64];
    char format_label[32];
    char status[96];
    uint32_t* pixels;
    uint32_t img_w;
    uint32_t img_h;
    int zoom; /* yuzde, 0 = sigdir */
} iv_state_t;

static void iv_set_err(char* err_out, size_t err_cap, const char* msg)
{
    if (err_out == NULL || err_cap == 0 || msg == NULL) return;
    strncpy(err_out, msg, err_cap - 1);
    err_out[err_cap - 1] = '\0';
}

/* ==================== Yardimcilar ==================== */

static uint16_t iv_u16le(const uint8_t* p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t iv_u32le(const uint8_t* p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t iv_u32be(const uint8_t* p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static uint8_t iv_extract_mask(uint32_t val, uint32_t mask)
{
    if (mask == 0) return 0;
    uint32_t shift = 0;
    uint32_t m = mask;
    while ((m & 1U) == 0 && shift < 32U)
    {
        m >>= 1;
        shift++;
    }
    uint32_t max_val = m;
    if (max_val == 0) return 0;
    uint32_t v = (val & mask) >> shift;
    return (uint8_t)((v * 255U + max_val / 2U) / max_val);
}

/* ==================== BMP (24/32-bit BI_RGB & BI_BITFIELDS) ==================== */

static int iv_decode_bmp(const uint8_t* data, size_t size,
                         uint32_t** out_px, uint32_t* out_w, uint32_t* out_h,
                         char* err_out, size_t err_cap)
{
    if (data == NULL || size < 54 || data[0] != 'B' || data[1] != 'M')
        return 0;

    uint32_t pixel_offset = iv_u32le(data + 10);
    uint32_t dib_size = iv_u32le(data + 14);
    if (dib_size < 40 || pixel_offset >= size)
    {
        iv_set_err(err_out, err_cap, "Gecersiz BMP basligi");
        return 0;
    }

    int32_t w = (int32_t)iv_u32le(data + 18);
    int32_t h_raw = (int32_t)iv_u32le(data + 22);
    uint16_t planes = iv_u16le(data + 26);
    uint16_t bpp = iv_u16le(data + 28);
    uint32_t comp = iv_u32le(data + 30);

    if (planes != 1 || (bpp != 24 && bpp != 32) || (comp != 0 && comp != 3))
    {
        iv_set_err(err_out, err_cap, "Unsupported BMP format (24/32-bit required)");
        return 0;
    }
    if (w <= 0 || h_raw == 0)
    {
        iv_set_err(err_out, err_cap, "Invalid BMP size");
        return 0;
    }

    int top_down = (h_raw < 0);
    uint32_t h = (uint32_t)(top_down ? -h_raw : h_raw);
    uint32_t uw = (uint32_t)w;
    if ((uint64_t)uw * (uint64_t)h > IV_MAX_PIXELS)
    {
        iv_set_err(err_out, err_cap, "BMP resolution too large (max 2048x2048)");
        return 0;
    }

    uint32_t r_mask = 0x00FF0000U;
    uint32_t g_mask = 0x0000FF00U;
    uint32_t b_mask = 0x000000FFU;
    uint32_t a_mask = 0xFF000000U;
    if (comp == 3 && bpp == 32 && size >= 66)
    {
        r_mask = iv_u32le(data + 54);
        g_mask = iv_u32le(data + 58);
        b_mask = iv_u32le(data + 62);
        a_mask = (dib_size >= 108 && size >= 70) ? iv_u32le(data + 66) : 0U;
    }

    uint32_t bytes_pp = bpp / 8U;
    uint32_t row_stride = ((uw * bytes_pp) + 3U) & ~3U;
    if (pixel_offset + (uint64_t)row_stride * h > size)
    {
        iv_set_err(err_out, err_cap, "BMP piksel verisi eksik");
        return 0;
    }

    uint32_t* px = (uint32_t*)kcalloc((size_t)uw * (size_t)h, sizeof(uint32_t));
    if (px == NULL)
    {
        iv_set_err(err_out, err_cap, "Out of memory for BMP");
        return 0;
    }

    for (uint32_t y = 0; y < h; y++)
    {
        uint32_t src_y = top_down ? y : (h - 1U - y);
        const uint8_t* row = data + pixel_offset + (size_t)src_y * row_stride;
        for (uint32_t x = 0; x < uw; x++)
        {
            uint8_t r, g, b, a = 0xFF;
            if (comp == 3 && bpp == 32)
            {
                uint32_t val = iv_u32le(row + x * 4U);
                r = iv_extract_mask(val, r_mask);
                g = iv_extract_mask(val, g_mask);
                b = iv_extract_mask(val, b_mask);
                a = a_mask ? iv_extract_mask(val, a_mask) : 0xFF;
                if (a == 0 && a_mask == 0) a = 0xFF;
            }
            else
            {
                b = row[x * bytes_pp + 0];
                g = row[x * bytes_pp + 1];
                r = row[x * bytes_pp + 2];
                a = (bpp == 32) ? row[x * bytes_pp + 3] : 0xFF;
                if (bpp == 32 && a == 0) a = 0xFF;
            }
            px[(size_t)y * uw + x] = ((uint32_t)a << 24) | ((uint32_t)r << 16) |
                                     ((uint32_t)g << 8) | (uint32_t)b;
        }
    }

    *out_px = px;
    *out_w = uw;
    *out_h = h;
    return 1;
}

/* ==================== PNG (IHDR + PLTE + tRNS + zlib/DEFLATE + unfilter + Adam7) ==================== */

typedef struct
{
    const uint8_t* data;
    size_t size;
    size_t bit_pos;
} iv_bitreader_t;

static uint32_t iv_br_bits(iv_bitreader_t* br, int n)
{
    uint32_t val = 0;
    for (int i = 0; i < n; i++)
    {
        size_t byte_idx = br->bit_pos >> 3;
        int bit_idx = (int)(br->bit_pos & 7);
        if (byte_idx >= br->size) return val;
        val |= ((uint32_t)(br->data[byte_idx] >> bit_idx) & 1U) << i;
        br->bit_pos++;
    }
    return val;
}

static void iv_br_align(iv_bitreader_t* br)
{
    size_t rem = br->bit_pos & 7;
    if (rem != 0) br->bit_pos += (8 - rem);
}

typedef struct
{
    int16_t count[16];
    int16_t symbol[288];
} iv_huff_t;

static int iv_huff_build(iv_huff_t* h, const uint8_t* lengths, int num)
{
    int16_t offs[16];
    for (int i = 0; i < 16; i++) h->count[i] = 0;
    for (int i = 0; i < num; i++)
    {
        if (lengths[i] > 15) return 0;
        h->count[lengths[i]]++;
    }
    if (h->count[0] == num) return 1;
    int left = 1;
    for (int len = 1; len <= 15; len++)
    {
        left <<= 1;
        left -= h->count[len];
        if (left < 0) return 0;
    }
    offs[1] = 0;
    for (int len = 1; len < 15; len++)
        offs[len + 1] = (int16_t)(offs[len] + h->count[len]);
    for (int sym = 0; sym < num; sym++)
    {
        if (lengths[sym] != 0)
            h->symbol[offs[lengths[sym]]++] = (int16_t)sym;
    }
    return 1;
}

static int iv_huff_decode(iv_bitreader_t* br, const iv_huff_t* h)
{
    int code = 0;
    int first = 0;
    int index = 0;
    for (int len = 1; len <= 15; len++)
    {
        if ((br->bit_pos >> 3) >= br->size) return -1;
        code |= (int)iv_br_bits(br, 1);
        int count = h->count[len];
        if (code - count < first)
            return h->symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

static int iv_inflate_zlib(const uint8_t* src, size_t src_len, uint8_t* dst, size_t dst_cap, size_t* out_len)
{
    if (src == NULL || src_len < 6 || dst == NULL) return 0;
    uint8_t cmf = src[0];
    uint8_t flg = src[1];
    if ((cmf & 0x0F) != 8) return 0;
    if ((((uint16_t)cmf << 8) | flg) % 31 != 0) return 0;
    size_t hdr = 2;
    if (flg & 0x20) hdr += 4;
    if (hdr >= src_len) return 0;

    iv_bitreader_t br = { src + hdr, src_len - hdr, 0 };
    size_t out_pos = 0;
    int bfinal = 0;

    static const uint16_t len_base[29] = {
        3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,
        35,43,51,59,67,83,99,115,131,163,195,227,258
    };
    static const uint8_t len_ext[29] = {
        0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,
        3,3,3,3,4,4,4,4,5,5,5,5,0
    };
    static const uint16_t dist_base[30] = {
        1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,
        257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577
    };
    static const uint8_t dist_ext[30] = {
        0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,
        7,7,8,8,9,9,10,10,11,11,12,12,13,13
    };
    static const uint8_t cl_order[19] = {
        16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15
    };

    while (!bfinal)
    {
        if ((br.bit_pos >> 3) >= br.size) return 0;
        bfinal = (int)iv_br_bits(&br, 1);
        uint32_t btype = iv_br_bits(&br, 2);

        if (btype == 0) /* Stored */
        {
            iv_br_align(&br);
            size_t bi = br.bit_pos >> 3;
            if (bi + 4 > br.size) return 0;
            uint16_t nlen = (uint16_t)br.data[bi] | ((uint16_t)br.data[bi + 1] << 8);
            bi += 4;
            if (bi + nlen > br.size || out_pos + nlen > dst_cap) return 0;
            memcpy(dst + out_pos, br.data + bi, nlen);
            out_pos += nlen;
            br.bit_pos = (bi + nlen) << 3;
        }
        else if (btype == 1 || btype == 2)
        {
            iv_huff_t lit_h, dist_h;
            if (btype == 1)
            {
                uint8_t lens[288];
                uint8_t dlens[32];
                for (int i = 0; i <= 143; i++) lens[i] = 8;
                for (int i = 144; i <= 255; i++) lens[i] = 9;
                for (int i = 256; i <= 279; i++) lens[i] = 7;
                for (int i = 280; i <= 287; i++) lens[i] = 8;
                for (int i = 0; i < 32; i++) dlens[i] = 5;
                iv_huff_build(&lit_h, lens, 288);
                iv_huff_build(&dist_h, dlens, 32);
            }
            else
            {
                int hlit = (int)iv_br_bits(&br, 5) + 257;
                int hdist = (int)iv_br_bits(&br, 5) + 1;
                int hclen = (int)iv_br_bits(&br, 4) + 4;
                if (hlit > 286 || hdist > 32) return 0;

                uint8_t clens[19];
                memset(clens, 0, sizeof(clens));
                for (int i = 0; i < hclen; i++)
                    clens[cl_order[i]] = (uint8_t)iv_br_bits(&br, 3);
                iv_huff_t cl_h;
                if (!iv_huff_build(&cl_h, clens, 19)) return 0;

                uint8_t lengths[320];
                memset(lengths, 0, sizeof(lengths));
                int idx = 0;
                while (idx < hlit + hdist)
                {
                    int sym = iv_huff_decode(&br, &cl_h);
                    if (sym < 0) return 0;
                    if (sym < 16) lengths[idx++] = (uint8_t)sym;
                    else
                    {
                        uint8_t rep_val = 0;
                        int rep = 0;
                        if (sym == 16)
                        {
                            if (idx == 0) return 0;
                            rep_val = lengths[idx - 1];
                            rep = 3 + (int)iv_br_bits(&br, 2);
                        }
                        else if (sym == 17) rep = 3 + (int)iv_br_bits(&br, 3);
                        else rep = 11 + (int)iv_br_bits(&br, 7);
                        while (rep-- > 0 && idx < hlit + hdist)
                            lengths[idx++] = rep_val;
                    }
                }
                if (!iv_huff_build(&lit_h, lengths, hlit)) return 0;
                if (!iv_huff_build(&dist_h, lengths + hlit, hdist)) return 0;
            }

            for (;;)
            {
                int sym = iv_huff_decode(&br, &lit_h);
                if (sym < 0) return 0;
                if (sym < 256)
                {
                    if (out_pos >= dst_cap) return 0;
                    dst[out_pos++] = (uint8_t)sym;
                }
                else if (sym == 256)
                {
                    break;
                }
                else
                {
                    sym -= 257;
                    if (sym >= 29) return 0;
                    uint32_t length = len_base[sym] + iv_br_bits(&br, len_ext[sym]);
                    int dsym = iv_huff_decode(&br, &dist_h);
                    if (dsym < 0 || dsym >= 30) return 0;
                    uint32_t dist = dist_base[dsym] + iv_br_bits(&br, dist_ext[dsym]);
                    if (dist == 0 || dist > out_pos || out_pos + length > dst_cap) return 0;
                    for (uint32_t k = 0; k < length; k++)
                        dst[out_pos + k] = dst[out_pos - dist + k];
                    out_pos += length;
                }
            }
        }
        else
        {
            return 0;
        }
    }

    if (out_len) *out_len = out_pos;
    return 1;
}

static uint8_t iv_paeth(uint8_t a, uint8_t b, uint8_t c)
{
    int p = (int)a + (int)b - (int)c;
    int pa = p > (int)a ? p - (int)a : (int)a - p;
    int pb = p > (int)b ? p - (int)b : (int)b - p;
    int pc = p > (int)c ? p - (int)c : (int)c - p;
    if (pa <= pb && pa <= pc) return a;
    if (pb <= pc) return b;
    return c;
}

static void iv_unfilter_row(uint8_t filter, uint8_t* row, const uint8_t* prev, size_t stride, uint32_t bpp_bytes)
{
    if (bpp_bytes == 0) bpp_bytes = 1;
    for (size_t x = 0; x < stride; x++)
    {
        uint8_t a = (x >= bpp_bytes) ? row[x - bpp_bytes] : 0;
        uint8_t b = (prev != NULL) ? prev[x] : 0;
        uint8_t c = (prev != NULL && x >= bpp_bytes) ? prev[x - bpp_bytes] : 0;
        uint8_t v = row[x];
        if (filter == 1)      v = (uint8_t)(v + a);
        else if (filter == 2) v = (uint8_t)(v + b);
        else if (filter == 3) v = (uint8_t)(v + (((uint32_t)a + (uint32_t)b) >> 1));
        else if (filter == 4) v = (uint8_t)(v + iv_paeth(a, b, c));
        row[x] = v;
    }
}

static uint32_t iv_png_sample(const uint8_t* row, uint32_t sample_idx, uint8_t bit_depth)
{
    if (bit_depth == 8) return row[sample_idx];
    if (bit_depth == 16) return row[sample_idx * 2U]; /* ust bayt -> 0..255 */
    if (bit_depth == 4)
    {
        uint8_t byte = row[sample_idx >> 1];
        return (sample_idx & 1U) ? (byte & 0x0FU) : (byte >> 4);
    }
    if (bit_depth == 2)
    {
        uint8_t byte = row[sample_idx >> 2];
        int shift = (int)(6 - ((sample_idx & 3U) * 2U));
        return (byte >> shift) & 0x03U;
    }
    if (bit_depth == 1)
    {
        uint8_t byte = row[sample_idx >> 3];
        int shift = (int)(7 - (sample_idx & 7U));
        return (byte >> shift) & 0x01U;
    }
    return 0;
}

static uint8_t iv_scale_gray(uint32_t v, uint8_t bit_depth)
{
    if (bit_depth == 8 || bit_depth == 16) return (uint8_t)v;
    if (bit_depth == 4) return (uint8_t)(v * 17U);
    if (bit_depth == 2) return (uint8_t)(v * 85U);
    if (bit_depth == 1) return v ? 255U : 0U;
    return (uint8_t)v;
}

static uint32_t iv_png_pixel_to_argb(const uint8_t* row, uint32_t x,
                                     uint8_t color_type, uint8_t bit_depth,
                                     const uint8_t* palette, uint32_t palette_len,
                                     const uint8_t* trns, uint32_t trns_len,
                                     int has_trns_key, uint16_t trns_r, uint16_t trns_g, uint16_t trns_b)
{
    uint8_t r = 0, g = 0, b = 0, a = 0xFF;
    if (color_type == 6) /* RGBA */
    {
        r = (uint8_t)iv_png_sample(row, x * 4U + 0, bit_depth);
        g = (uint8_t)iv_png_sample(row, x * 4U + 1, bit_depth);
        b = (uint8_t)iv_png_sample(row, x * 4U + 2, bit_depth);
        a = (uint8_t)iv_png_sample(row, x * 4U + 3, bit_depth);
    }
    else if (color_type == 2) /* RGB */
    {
        uint32_t sr = iv_png_sample(row, x * 3U + 0, bit_depth);
        uint32_t sg = iv_png_sample(row, x * 3U + 1, bit_depth);
        uint32_t sb = iv_png_sample(row, x * 3U + 2, bit_depth);
        r = (uint8_t)sr; g = (uint8_t)sg; b = (uint8_t)sb;
        if (has_trns_key && sr == (trns_r & 0xFFU) && sg == (trns_g & 0xFFU) && sb == (trns_b & 0xFFU))
            a = 0;
    }
    else if (color_type == 3) /* Indexed (PLTE + tRNS) */
    {
        uint32_t idx = iv_png_sample(row, x, bit_depth);
        if (palette != NULL && idx < palette_len)
        {
            r = palette[idx * 3U + 0];
            g = palette[idx * 3U + 1];
            b = palette[idx * 3U + 2];
        }
        if (trns != NULL && idx < trns_len)
            a = trns[idx];
    }
    else if (color_type == 4) /* Grayscale + Alpha */
    {
        uint8_t gray = (uint8_t)iv_png_sample(row, x * 2U + 0, bit_depth);
        a = (uint8_t)iv_png_sample(row, x * 2U + 1, bit_depth);
        r = g = b = gray;
    }
    else /* color_type == 0: Grayscale */
    {
        uint32_t sg = iv_png_sample(row, x, bit_depth);
        r = g = b = iv_scale_gray(sg, bit_depth);
        if (has_trns_key && sg == (trns_r & 0xFFU))
            a = 0;
    }
    return ((uint32_t)a << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

static int iv_png_valid_format(uint8_t color_type, uint8_t bit_depth)
{
    if (color_type == 0)
        return (bit_depth == 1 || bit_depth == 2 || bit_depth == 4 || bit_depth == 8 || bit_depth == 16);
    if (color_type == 2 || color_type == 4 || color_type == 6)
        return (bit_depth == 8 || bit_depth == 16);
    if (color_type == 3)
        return (bit_depth == 1 || bit_depth == 2 || bit_depth == 4 || bit_depth == 8);
    return 0;
}

static uint32_t iv_png_channels(uint8_t color_type)
{
    if (color_type == 6) return 4;
    if (color_type == 2) return 3;
    if (color_type == 4) return 2;
    return 1;
}

static int iv_decode_png(const uint8_t* data, size_t size,
                         uint32_t** out_px, uint32_t* out_w, uint32_t* out_h,
                         char* err_out, size_t err_cap)
{
    static const uint8_t sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    if (data == NULL || size < 33 || memcmp(data, sig, 8) != 0)
        return 0;

    uint32_t w = 0, h = 0;
    uint8_t bit_depth = 0, color_type = 0, interlace = 0;
    uint8_t* idat = (uint8_t*)kcalloc(1, size);
    uint8_t* palette = (uint8_t*)kcalloc(256, 3);
    uint8_t* trns = (uint8_t*)kcalloc(256, 1);
    if (idat == NULL || palette == NULL || trns == NULL)
    {
        if (idat) kfree(idat);
        if (palette) kfree(palette);
        if (trns) kfree(trns);
        iv_set_err(err_out, err_cap, "Out of memory for PNG");
        return 0;
    }
    size_t idat_len = 0;
    uint32_t palette_len = 0;
    uint32_t trns_len = 0;
    int has_trns_key = 0;
    uint16_t trns_r = 0, trns_g = 0, trns_b = 0;

    size_t pos = 8;
    int got_ihdr = 0;
    while (pos + 12 <= size)
    {
        uint32_t clen = iv_u32be(data + pos);
        const uint8_t* type = data + pos + 4;
        const uint8_t* payload = data + pos + 8;
        if (pos + 12 + (size_t)clen > size) break;

        if (memcmp(type, "IHDR", 4) == 0 && clen >= 13)
        {
            w = iv_u32be(payload);
            h = iv_u32be(payload + 4);
            bit_depth = payload[8];
            color_type = payload[9];
            interlace = payload[12];
            got_ihdr = 1;
        }
        else if (memcmp(type, "PLTE", 4) == 0)
        {
            uint32_t n = clen / 3U;
            if (n > 256U) n = 256U;
            memcpy(palette, payload, (size_t)n * 3U);
            palette_len = n;
        }
        else if (memcmp(type, "tRNS", 4) == 0)
        {
            if (color_type == 3)
            {
                uint32_t n = clen;
                if (n > 256U) n = 256U;
                memcpy(trns, payload, n);
                trns_len = n;
            }
            else if (color_type == 0 && clen >= 2)
            {
                has_trns_key = 1;
                trns_r = (uint16_t)((payload[0] << 8) | payload[1]);
                if (bit_depth <= 8) trns_r &= 0xFFU;
            }
            else if (color_type == 2 && clen >= 6)
            {
                has_trns_key = 1;
                trns_r = (uint16_t)((payload[0] << 8) | payload[1]);
                trns_g = (uint16_t)((payload[2] << 8) | payload[3]);
                trns_b = (uint16_t)((payload[4] << 8) | payload[5]);
                if (bit_depth <= 8) { trns_r &= 0xFFU; trns_g &= 0xFFU; trns_b &= 0xFFU; }
            }
        }
        else if (memcmp(type, "IDAT", 4) == 0)
        {
            if (idat_len + clen <= size)
            {
                memcpy(idat + idat_len, payload, clen);
                idat_len += clen;
            }
        }
        else if (memcmp(type, "IEND", 4) == 0)
        {
            break;
        }
        pos += 12 + (size_t)clen;
    }

    int ok = 0;
    if (!got_ihdr || w == 0 || h == 0)
    {
        iv_set_err(err_out, err_cap, "PNG IHDR basligi eksik");
    }
    else if ((uint64_t)w * (uint64_t)h > IV_MAX_PIXELS)
    {
        iv_set_err(err_out, err_cap, "PNG resolution too large (max 2048x2048)");
    }
    else if (!iv_png_valid_format(color_type, bit_depth))
    {
        if (err_out && err_cap > 0)
            snprintf(err_out, err_cap, "Desteklenmeyen PNG (tip=%u, bit=%u)", color_type, bit_depth);
    }
    else if (color_type == 3 && palette_len == 0)
    {
        iv_set_err(err_out, err_cap, "PNG palet (PLTE) eksik");
    }
    else if (interlace > 1)
    {
        iv_set_err(err_out, err_cap, "Desteklenmeyen PNG interlace modu");
    }
    else if (idat_len == 0)
    {
        iv_set_err(err_out, err_cap, "PNG IDAT data is empty");
    }
    else
    {
        uint32_t ch = iv_png_channels(color_type);
        uint32_t bpp_bits = ch * bit_depth;
        uint32_t bpp_bytes = (bpp_bits + 7U) / 8U;

        static const uint8_t adam7_x0[7] = { 0, 4, 0, 2, 0, 1, 0 };
        static const uint8_t adam7_y0[7] = { 0, 0, 4, 0, 2, 0, 1 };
        static const uint8_t adam7_dx[7] = { 8, 8, 4, 4, 2, 2, 1 };
        static const uint8_t adam7_dy[7] = { 8, 8, 8, 4, 4, 2, 2 };

        size_t raw_cap = 0;
        if (interlace == 0)
        {
            size_t stride = ((size_t)w * bpp_bits + 7U) / 8U;
            raw_cap = (stride + 1) * (size_t)h;
        }
        else
        {
            for (int p = 0; p < 7; p++)
            {
                if (w <= adam7_x0[p] || h <= adam7_y0[p]) continue;
                uint32_t pw = (w - adam7_x0[p] + adam7_dx[p] - 1U) / adam7_dx[p];
                uint32_t ph = (h - adam7_y0[p] + adam7_dy[p] - 1U) / adam7_dy[p];
                size_t pstride = ((size_t)pw * bpp_bits + 7U) / 8U;
                raw_cap += (pstride + 1) * (size_t)ph;
            }
        }

        uint8_t* raw = (uint8_t*)kcalloc(1, raw_cap + 16);
        if (raw == NULL)
        {
            iv_set_err(err_out, err_cap, "Out of memory inflating PNG");
        }
        else
        {
            size_t raw_len = 0;
            int inflated = iv_inflate_zlib(idat, idat_len, raw, raw_cap, &raw_len);
            kfree(idat);
            idat = NULL;

            if (!inflated || raw_len < raw_cap)
            {
                iv_set_err(err_out, err_cap, "PNG zlib/DEFLATE decode error");
            }
            else
            {
                uint32_t* px = (uint32_t*)kcalloc((size_t)w * (size_t)h, sizeof(uint32_t));
                if (px == NULL)
                {
                    if (err_out && err_cap > 0)
                        snprintf(err_out, err_cap, "Out of memory for PNG pixels (%ux%u, ~%u KB)",
                                 w, h, (unsigned)(((uint64_t)w * h * 4ULL) / 1024ULL));
                }
                else
                {
                    if (interlace == 0)
                    {
                        size_t stride = ((size_t)w * bpp_bits + 7U) / 8U;
                        for (uint32_t y = 0; y < h; y++)
                        {
                            uint8_t filter = raw[(size_t)y * (stride + 1)];
                            uint8_t* row = raw + (size_t)y * (stride + 1) + 1;
                            const uint8_t* prev = (y > 0) ? (raw + (size_t)(y - 1) * (stride + 1) + 1) : NULL;
                            iv_unfilter_row(filter, row, prev, stride, bpp_bytes);
                            for (uint32_t x = 0; x < w; x++)
                            {
                                px[(size_t)y * w + x] = iv_png_pixel_to_argb(
                                    row, x, color_type, bit_depth,
                                    palette, palette_len, trns, trns_len,
                                    has_trns_key, trns_r, trns_g, trns_b);
                            }
                        }
                    }
                    else
                    {
                        size_t off = 0;
                        for (int p = 0; p < 7; p++)
                        {
                            if (w <= adam7_x0[p] || h <= adam7_y0[p]) continue;
                            uint32_t pw = (w - adam7_x0[p] + adam7_dx[p] - 1U) / adam7_dx[p];
                            uint32_t ph = (h - adam7_y0[p] + adam7_dy[p] - 1U) / adam7_dy[p];
                            size_t pstride = ((size_t)pw * bpp_bits + 7U) / 8U;
                            for (uint32_t y = 0; y < ph; y++)
                            {
                                uint8_t filter = raw[off + (size_t)y * (pstride + 1)];
                                uint8_t* row = raw + off + (size_t)y * (pstride + 1) + 1;
                                const uint8_t* prev = (y > 0) ? (raw + off + (size_t)(y - 1) * (pstride + 1) + 1) : NULL;
                                iv_unfilter_row(filter, row, prev, pstride, bpp_bytes);
                                uint32_t dy = adam7_y0[p] + y * adam7_dy[p];
                                for (uint32_t x = 0; x < pw; x++)
                                {
                                    uint32_t dx = adam7_x0[p] + x * adam7_dx[p];
                                    px[(size_t)dy * w + dx] = iv_png_pixel_to_argb(
                                        row, x, color_type, bit_depth,
                                        palette, palette_len, trns, trns_len,
                                        has_trns_key, trns_r, trns_g, trns_b);
                                }
                            }
                            off += (pstride + 1) * (size_t)ph;
                        }
                    }
                    *out_px = px;
                    *out_w = w;
                    *out_h = h;
                    ok = 1;
                }
            }
            kfree(raw);
        }
    }

    kfree(idat);
    kfree(palette);
    kfree(trns);
    return ok;
}

/* ==================== JPEG/JPG (Baseline DCT SOF0, Gray/YCbCr 4:4:4/4:2:2/4:2:0) ==================== */

typedef struct
{
    uint8_t counts[16];
    uint8_t values[256];
    int32_t maxcode[17];
    int32_t valoffset[17];
    int valid;
} iv_jhuff_t;

typedef struct
{
    uint8_t id;
    uint8_t hs;
    uint8_t vs;
    uint8_t qid;
    uint8_t dc_id;
    uint8_t ac_id;
    int32_t pred_dc;
    uint8_t* plane;
    uint32_t pw;
    uint32_t ph;
    int16_t* coeffs;     /* Progressive JPEG (SOF2) katsayi tamponu */
    uint32_t bx_count;
    uint32_t by_count;
} iv_jcomp_t;

typedef struct
{
    const uint8_t* data;
    size_t size;
    size_t pos;
    uint32_t bit_buf;
    int bit_cnt;
    int eoi_hit;

    uint32_t w;
    uint32_t h;
    int ncomp;
    int max_h;
    int max_v;
    int progressive;
    uint32_t eob_run;
    uint16_t restart_interval;

    uint16_t qt[4][64];
    int qt_valid[4];
    iv_jhuff_t huff_dc[4];
    iv_jhuff_t huff_ac[4];
    iv_jcomp_t comp[4];
} iv_jpeg_t;

static const uint8_t iv_jzigzag[64] = {
     0,  1,  5,  6, 14, 15, 27, 28,
     2,  4,  7, 13, 16, 26, 29, 42,
     3,  8, 12, 17, 25, 30, 41, 43,
     9, 11, 18, 24, 31, 40, 44, 53,
    10, 19, 23, 32, 39, 45, 52, 54,
    20, 22, 33, 38, 46, 51, 55, 60,
    21, 34, 37, 47, 50, 56, 59, 61,
    35, 36, 48, 49, 57, 58, 62, 63
};

/* cos((2*x + 1) * u * pi / 16) * 1024 (tam sayi, floating-point yok) */
static const int16_t iv_jcos[8][8] = {
    { 1024,  1024,  1024,  1024,  1024,  1024,  1024,  1024 },
    { 1004,   851,   569,   200,  -200,  -569,  -851, -1004 },
    {  946,   392,  -392,  -946,  -946,  -392,   392,   946 },
    {  851,  -200, -1004,  -569,   569,  1004,   200,  -851 },
    {  724,  -724,  -724,   724,   724,  -724,  -724,   724 },
    {  569, -1004,   200,   851,  -851,  -200,  1004,  -569 },
    {  392,  -946,   946,  -392,  -392,   946,  -946,   392 },
    {  200,  -569,   851, -1004,  1004,  -851,   569,  -200 }
};

static uint8_t iv_jclamp8(int32_t v)
{
    if (v < 0) return 0;
    if (v > 255) return 255;
    return (uint8_t)v;
}

static uint16_t iv_u16be(const uint8_t* p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static void iv_jhuff_build(iv_jhuff_t* h)
{
    int32_t code = 0;
    int32_t idx = 0;
    for (int len = 1; len <= 16; len++)
    {
        if (h->counts[len - 1] == 0)
        {
            h->maxcode[len] = -1;
            h->valoffset[len] = 0;
        }
        else
        {
            h->valoffset[len] = idx - code;
            idx += h->counts[len - 1];
            h->maxcode[len] = code + h->counts[len - 1] - 1;
            code += h->counts[len - 1];
        }
        code <<= 1;
    }
    h->valid = 1;
}

static int iv_jnext_byte(iv_jpeg_t* j)
{
    if (j->eoi_hit || j->pos >= j->size) return 0;
    uint8_t b = j->data[j->pos++];
    if (b == 0xFF)
    {
        if (j->pos >= j->size) { j->eoi_hit = 1; return 0; }
        uint8_t next = j->data[j->pos];
        if (next == 0x00)
        {
            j->pos++; /* byte stuffing */
        }
        else if (next >= 0xD0 && next <= 0xD7)
        {
            j->pos++; /* restart marker - sifir gibi davran */
            return 0;
        }
        else if (next == 0xD9)
        {
            j->eoi_hit = 1;
            return 0;
        }
        else
        {
            while (j->pos < j->size && j->data[j->pos] == 0xFF) j->pos++;
            if (j->pos < j->size && j->data[j->pos] == 0x00) j->pos++;
            else { j->eoi_hit = 1; return 0; }
        }
    }
    return b;
}

static int iv_jget_bit(iv_jpeg_t* j)
{
    if (j->bit_cnt == 0)
    {
        j->bit_buf = (uint32_t)iv_jnext_byte(j);
        j->bit_cnt = 8;
    }
    j->bit_cnt--;
    return (int)((j->bit_buf >> j->bit_cnt) & 1U);
}

static uint32_t iv_jget_bits(iv_jpeg_t* j, int n)
{
    uint32_t v = 0;
    for (int i = 0; i < n; i++)
        v = (v << 1) | (uint32_t)iv_jget_bit(j);
    return v;
}

static int32_t iv_jextend(uint32_t v, int n)
{
    if (n <= 0) return 0;
    uint32_t vt = 1U << (n - 1);
    if (v < vt)
        return (int32_t)v - (int32_t)((1U << n) - 1U);
    return (int32_t)v;
}

static int iv_jhuff_decode(iv_jpeg_t* j, const iv_jhuff_t* h)
{
    int32_t code = 0;
    for (int len = 1; len <= 16; len++)
    {
        code = (code << 1) | iv_jget_bit(j);
        if (h->maxcode[len] >= 0 && code <= h->maxcode[len])
        {
            int32_t vi = h->valoffset[len] + code;
            if (vi >= 0 && vi < 256)
                return h->values[vi];
            return -1;
        }
    }
    return -1;
}

static void iv_jalign_restart(iv_jpeg_t* j)
{
    j->bit_buf = 0;
    j->bit_cnt = 0;
    while (j->pos + 1 < j->size)
    {
        if (j->data[j->pos] == 0xFF && j->data[j->pos + 1] >= 0xD0 && j->data[j->pos + 1] <= 0xD7)
        {
            j->pos += 2;
            return;
        }
        if (j->data[j->pos] == 0xFF && j->data[j->pos + 1] == 0xD9)
        {
            j->eoi_hit = 1;
            return;
        }
        j->pos++;
    }
}

static void iv_jidct_8x8(const int32_t coeff[64], uint8_t out[64])
{
    int32_t tmp[64];
    /* Satir 1D IDCT */
    for (int y = 0; y < 8; y++)
    {
        const int32_t* row = coeff + y * 8;
        for (int x = 0; x < 8; x++)
        {
            int32_t sum = (row[0] * 724) >> 10; /* 1/sqrt(2) * 1024 = 724 */
            for (int u = 1; u < 8; u++)
                sum += (row[u] * iv_jcos[u][x]) >> 10;
            tmp[y * 8 + x] = sum;
        }
    }
    /* Sutun 1D IDCT (1/4 olcegi -> >> 2) */
    for (int x = 0; x < 8; x++)
    {
        for (int y = 0; y < 8; y++)
        {
            int32_t sum = (tmp[x] * 724) >> 10;
            for (int v = 1; v < 8; v++)
                sum += (tmp[v * 8 + x] * iv_jcos[v][y]) >> 10;
            out[y * 8 + x] = iv_jclamp8((sum >> 2) + 128);
        }
    }
}

static int iv_jdecode_block(iv_jpeg_t* j, iv_jcomp_t* c, uint8_t out[64])
{
    int32_t zz[64];
    int32_t block[64];
    memset(zz, 0, sizeof(zz));

    const iv_jhuff_t* hdc = &j->huff_dc[c->dc_id & 3U];
    const iv_jhuff_t* hac = &j->huff_ac[c->ac_id & 3U];
    const uint16_t* qt = j->qt[c->qid & 3U];
    if (!hdc->valid || !hac->valid) return 0;

    int s = iv_jhuff_decode(j, hdc);
    if (s < 0) return 0;
    int32_t diff = iv_jextend(iv_jget_bits(j, s), s);
    c->pred_dc += diff;
    zz[0] = c->pred_dc;

    int k = 1;
    while (k < 64)
    {
        int rs = iv_jhuff_decode(j, hac);
        if (rs < 0) return 0;
        int r = (rs >> 4) & 0x0F;
        int sz = rs & 0x0F;
        if (sz == 0)
        {
            if (r == 0) break;      /* EOB */
            if (r == 15) { k += 16; continue; } /* ZRL */
            break;
        }
        k += r;
        if (k >= 64) break;
        zz[k] = iv_jextend(iv_jget_bits(j, sz), sz);
        k++;
    }

    for (int i = 0; i < 64; i++)
        block[i] = zz[iv_jzigzag[i]] * (int32_t)qt[iv_jzigzag[i]];

    iv_jidct_8x8(block, out);
    return 1;
}

static int iv_jprog_dc_first(iv_jpeg_t* j, iv_jcomp_t* c, int16_t* coef, int al)
{
    const iv_jhuff_t* hdc = &j->huff_dc[c->dc_id & 3U];
    if (!hdc->valid) return 0;
    int s = iv_jhuff_decode(j, hdc);
    if (s < 0) return 0;
    int32_t diff = iv_jextend(iv_jget_bits(j, s), s);
    c->pred_dc += diff;
    coef[0] = (int16_t)(c->pred_dc << al);
    return 1;
}

static int iv_jprog_dc_refine(iv_jpeg_t* j, int16_t* coef, int al)
{
    if (iv_jget_bit(j))
        coef[0] = (int16_t)(coef[0] | (1 << al));
    return 1;
}

static int iv_jprog_ac_first(iv_jpeg_t* j, iv_jcomp_t* c, int16_t* coef, int ss, int se, int al)
{
    if (j->eob_run > 0)
    {
        j->eob_run--;
        return 1;
    }
    const iv_jhuff_t* hac = &j->huff_ac[c->ac_id & 3U];
    if (!hac->valid) return 0;

    int k = ss;
    while (k <= se)
    {
        int rs = iv_jhuff_decode(j, hac);
        if (rs < 0) return 0;
        int r = (rs >> 4) & 0x0F;
        int s = rs & 0x0F;
        if (s == 0)
        {
            if (r == 15) { k += 16; continue; }
            j->eob_run = (1U << r) - 1U;
            if (r > 0) j->eob_run += iv_jget_bits(j, r);
            break;
        }
        k += r;
        if (k > se) break;
        int32_t val = iv_jextend(iv_jget_bits(j, s), s);
        coef[k] = (int16_t)(val << al);
        k++;
    }
    return 1;
}

static int iv_jprog_ac_refine(iv_jpeg_t* j, iv_jcomp_t* c, int16_t* coef, int ss, int se, int al)
{
    const iv_jhuff_t* hac = &j->huff_ac[c->ac_id & 3U];
    if (!hac->valid) return 0;
    int16_t p1 = (int16_t)(1 << al);
    int16_t m1 = (int16_t)(-p1);
    int k = ss;

    if (j->eob_run == 0)
    {
        while (k <= se)
        {
            int rs = iv_jhuff_decode(j, hac);
            if (rs < 0) return 0;
            int r = (rs >> 4) & 0x0F;
            int s = rs & 0x0F;
            int16_t new_val = 0;
            if (s == 0)
            {
                if (r != 15)
                {
                    j->eob_run = (1U << r);
                    if (r > 0) j->eob_run += iv_jget_bits(j, r);
                    break;
                }
            }
            else if (s == 1)
            {
                new_val = iv_jget_bit(j) ? p1 : m1;
            }
            else
            {
                return 0;
            }

            while (k <= se)
            {
                if (coef[k] != 0)
                {
                    if (iv_jget_bit(j) && ((coef[k] & p1) == 0))
                        coef[k] = (int16_t)(coef[k] + (coef[k] > 0 ? p1 : m1));
                }
                else
                {
                    if (r == 0) break;
                    r--;
                }
                k++;
            }
            if (s != 0 && k <= se)
                coef[k] = new_val;
            k++;
        }
    }

    if (j->eob_run > 0)
    {
        while (k <= se)
        {
            if (coef[k] != 0)
            {
                if (iv_jget_bit(j) && ((coef[k] & p1) == 0))
                    coef[k] = (int16_t)(coef[k] + (coef[k] > 0 ? p1 : m1));
            }
            k++;
        }
        j->eob_run--;
    }
    return 1;
}

static void iv_jprog_skip_to_marker(iv_jpeg_t* j)
{
    j->bit_buf = 0;
    j->bit_cnt = 0;
    while (j->pos + 1 < j->size)
    {
        if (j->data[j->pos] == 0xFF)
        {
            uint8_t next = j->data[j->pos + 1];
            if (next != 0x00 && next != 0xFF && !(next >= 0xD0 && next <= 0xD7))
                return;
        }
        j->pos++;
    }
}

static int iv_decode_jpeg(const uint8_t* data, size_t size,
                          uint32_t** out_px, uint32_t* out_w, uint32_t* out_h,
                          char* err_out, size_t err_cap)
{
    if (data == NULL || size < 4 || data[0] != 0xFF || data[1] != 0xD8)
        return 0;

    iv_jpeg_t* j = (iv_jpeg_t*)kcalloc(1, sizeof(*j));
    if (j == NULL)
    {
        iv_set_err(err_out, err_cap, "Out of memory for JPEG");
        return 0;
    }
    j->data = data;
    j->size = size;
    j->pos = 2;

    int got_sof = 0;
    int got_sos = 0;
    int ok = 0;
    uint32_t mcu_w = 8, mcu_h = 8, mcus_x = 0, mcus_y = 0;

    while (j->pos + 2 <= j->size)
    {
        if (j->data[j->pos] != 0xFF) { j->pos++; continue; }
        while (j->pos < j->size && j->data[j->pos] == 0xFF) j->pos++;
        if (j->pos >= j->size) break;
        uint8_t marker = j->data[j->pos++];

        if (marker == 0xD9) break; /* EOI */
        if (marker == 0x00 || (marker >= 0xD0 && marker <= 0xD8) || marker == 0x01) continue;

        if (j->pos + 2 > j->size) break;
        uint16_t mlen = iv_u16be(j->data + j->pos);
        if (mlen < 2 || j->pos + mlen > j->size) break;
        const uint8_t* p = j->data + j->pos + 2;
        size_t plen = (size_t)mlen - 2;
        j->pos += mlen;

        if (marker == 0xDB) /* DQT */
        {
            size_t off = 0;
            while (off < plen)
            {
                uint8_t pq_tq = p[off++];
                int pq = (pq_tq >> 4) & 0x0F;
                int tq = pq_tq & 0x0F;
                if (tq > 3) break;
                if (pq == 0 && off + 64 <= plen)
                {
                    for (int i = 0; i < 64; i++) j->qt[tq][i] = p[off + i];
                    off += 64;
                    j->qt_valid[tq] = 1;
                }
                else if (pq == 1 && off + 128 <= plen)
                {
                    for (int i = 0; i < 64; i++) j->qt[tq][i] = iv_u16be(p + off + i * 2);
                    off += 128;
                    j->qt_valid[tq] = 1;
                }
                else break;
            }
        }
        else if (marker == 0xC4) /* DHT */
        {
            size_t off = 0;
            while (off + 17 <= plen)
            {
                uint8_t tc_th = p[off++];
                int tc = (tc_th >> 4) & 0x01;
                int th = tc_th & 0x03;
                iv_jhuff_t* h = tc ? &j->huff_ac[th] : &j->huff_dc[th];
                memset(h, 0, sizeof(*h));
                int total = 0;
                for (int i = 0; i < 16; i++)
                {
                    h->counts[i] = p[off++];
                    total += h->counts[i];
                }
                if (total > 256 || off + (size_t)total > plen) break;
                memcpy(h->values, p + off, (size_t)total);
                off += (size_t)total;
                iv_jhuff_build(h);
            }
        }
        else if (marker == 0xDD) /* DRI */
        {
            if (plen >= 2) j->restart_interval = iv_u16be(p);
        }
        else if (marker == 0xC0 || marker == 0xC2) /* SOF0 Baseline & SOF2 Progressive */
        {
            if (plen < 6) break;
            j->progressive = (marker == 0xC2) ? 1 : 0;
            uint8_t prec = p[0];
            j->h = iv_u16be(p + 1);
            j->w = iv_u16be(p + 3);
            j->ncomp = p[5];
            if (prec != 8 || (j->ncomp != 1 && j->ncomp != 3))
            {
                iv_set_err(err_out, err_cap, "Desteklenmeyen JPEG bileseni/derinligi");
                goto jpeg_done;
            }
            if (j->w == 0 || j->h == 0 || (uint64_t)j->w * j->h > IV_MAX_PIXELS)
            {
                iv_set_err(err_out, err_cap, "JPEG resolution too large (max 2048x2048)");
                goto jpeg_done;
            }
            j->max_h = 1;
            j->max_v = 1;
            for (int c = 0; c < j->ncomp; c++)
            {
                if (6 + c * 3 + 3 > (int)plen) break;
                j->comp[c].id = p[6 + c * 3];
                uint8_t hv = p[6 + c * 3 + 1];
                j->comp[c].hs = (uint8_t)((hv >> 4) & 0x0F);
                j->comp[c].vs = (uint8_t)(hv & 0x0F);
                j->comp[c].qid = p[6 + c * 3 + 2];
                if (j->comp[c].hs == 0 || j->comp[c].vs == 0 ||
                    j->comp[c].hs > 4 || j->comp[c].vs > 4)
                {
                    iv_set_err(err_out, err_cap, "Gecersiz JPEG ornekleme faktoru");
                    goto jpeg_done;
                }
                if (j->comp[c].hs > j->max_h) j->max_h = j->comp[c].hs;
                if (j->comp[c].vs > j->max_v) j->max_v = j->comp[c].vs;
            }

            mcu_w = (uint32_t)j->max_h * 8U;
            mcu_h = (uint32_t)j->max_v * 8U;
            mcus_x = (j->w + mcu_w - 1U) / mcu_w;
            mcus_y = (j->h + mcu_h - 1U) / mcu_h;

            for (int c = 0; c < j->ncomp; c++)
            {
                j->comp[c].pw = mcus_x * (uint32_t)j->comp[c].hs * 8U;
                j->comp[c].ph = mcus_y * (uint32_t)j->comp[c].vs * 8U;
                j->comp[c].bx_count = j->comp[c].pw / 8U;
                j->comp[c].by_count = j->comp[c].ph / 8U;
                j->comp[c].plane = (uint8_t*)kcalloc((size_t)j->comp[c].pw * (size_t)j->comp[c].ph, 1);
                if (j->comp[c].plane == NULL)
                {
                    iv_set_err(err_out, err_cap, "Out of memory for JPEG components");
                    goto jpeg_done;
                }
                if (j->progressive)
                {
                    size_t nblk = (size_t)j->comp[c].bx_count * (size_t)j->comp[c].by_count;
                    j->comp[c].coeffs = (int16_t*)kcalloc(nblk * 64U, sizeof(int16_t));
                    if (j->comp[c].coeffs == NULL)
                    {
                        iv_set_err(err_out, err_cap, "Out of memory for progressive JPEG coeffs");
                        goto jpeg_done;
                    }
                }
            }
            got_sof = 1;
        }
        else if (marker == 0xDA) /* SOS */
        {
            if (!got_sof || plen < 1)
            {
                iv_set_err(err_out, err_cap, "JPEG SOS basligi eksik/gecersiz");
                goto jpeg_done;
            }
            int ns = p[0];
            if (ns <= 0 || ns > 4 || 1 + ns * 2 + 3 > (int)plen)
            {
                iv_set_err(err_out, err_cap, "Invalid JPEG SOS parameters");
                goto jpeg_done;
            }
            int scan_ci[4] = { 0, 0, 0, 0 };
            for (int s = 0; s < ns; s++)
            {
                uint8_t cid = p[1 + s * 2];
                uint8_t td_ta = p[1 + s * 2 + 1];
                for (int c = 0; c < j->ncomp; c++)
                {
                    if (j->comp[c].id == cid)
                    {
                        j->comp[c].dc_id = (uint8_t)((td_ta >> 4) & 0x0F);
                        j->comp[c].ac_id = (uint8_t)(td_ta & 0x0F);
                        scan_ci[s] = c;
                        break;
                    }
                }
            }
            int ss = p[1 + ns * 2];
            int se = p[1 + ns * 2 + 1];
            uint8_t ah_al = p[1 + ns * 2 + 2];
            int ah = (ah_al >> 4) & 0x0F;
            int al = ah_al & 0x0F;

            got_sos = 1;
            j->bit_buf = 0;
            j->bit_cnt = 0;
            j->eoi_hit = 0;
            j->eob_run = 0;
            for (int c = 0; c < j->ncomp; c++) j->comp[c].pred_dc = 0;

            if (!j->progressive)
            {
                uint8_t blk[64];
                uint32_t mcu_done = 0;
                for (uint32_t my = 0; my < mcus_y; my++)
                {
                    for (uint32_t mx = 0; mx < mcus_x; mx++)
                    {
                        if (j->restart_interval > 0 && mcu_done > 0 && (mcu_done % j->restart_interval) == 0)
                        {
                            for (int c = 0; c < j->ncomp; c++) j->comp[c].pred_dc = 0;
                            iv_jalign_restart(j);
                        }
                        for (int c = 0; c < j->ncomp; c++)
                        {
                            iv_jcomp_t* cp = &j->comp[c];
                            for (uint8_t vy = 0; vy < cp->vs; vy++)
                            {
                                for (uint8_t hx = 0; hx < cp->hs; hx++)
                                {
                                    if (!iv_jdecode_block(j, cp, blk))
                                        break;
                                    uint32_t bx = (mx * cp->hs + hx) * 8U;
                                    uint32_t by = (my * cp->vs + vy) * 8U;
                                    for (uint32_t y = 0; y < 8; y++)
                                        memcpy(cp->plane + (size_t)(by + y) * cp->pw + bx, blk + y * 8, 8);
                                }
                            }
                        }
                        mcu_done++;
                    }
                }
                break;
            }
            else
            {
                /* Progressive JPEG (SOF2): coklu SOS taramasi */
                if (ns == 1)
                {
                    iv_jcomp_t* cp = &j->comp[scan_ci[0]];
                    uint32_t b_w = (j->w * (uint32_t)cp->hs + (uint32_t)j->max_h - 1U) / (uint32_t)j->max_h;
                    uint32_t b_h = (j->h * (uint32_t)cp->vs + (uint32_t)j->max_v - 1U) / (uint32_t)j->max_v;
                    uint32_t nbx = (b_w + 7U) / 8U;
                    uint32_t nby = (b_h + 7U) / 8U;
                    if (nbx > cp->bx_count) nbx = cp->bx_count;
                    if (nby > cp->by_count) nby = cp->by_count;

                    uint32_t blk_done = 0;
                    for (uint32_t by = 0; by < nby && !j->eoi_hit; by++)
                    {
                        for (uint32_t bx = 0; bx < nbx && !j->eoi_hit; bx++)
                        {
                            if (j->restart_interval > 0 && blk_done > 0 && (blk_done % j->restart_interval) == 0)
                            {
                                cp->pred_dc = 0;
                                j->eob_run = 0;
                                iv_jalign_restart(j);
                            }
                            int16_t* coef = cp->coeffs + ((size_t)by * cp->bx_count + bx) * 64U;
                            if (ss == 0)
                            {
                                if (ah == 0) iv_jprog_dc_first(j, cp, coef, al);
                                else iv_jprog_dc_refine(j, coef, al);
                            }
                            else
                            {
                                if (ah == 0) iv_jprog_ac_first(j, cp, coef, ss, se, al);
                                else iv_jprog_ac_refine(j, cp, coef, ss, se, al);
                            }
                            blk_done++;
                        }
                    }
                }
                else
                {
                    /* Interleaved DC taramasi */
                    uint32_t mcu_done = 0;
                    for (uint32_t my = 0; my < mcus_y && !j->eoi_hit; my++)
                    {
                        for (uint32_t mx = 0; mx < mcus_x && !j->eoi_hit; mx++)
                        {
                            if (j->restart_interval > 0 && mcu_done > 0 && (mcu_done % j->restart_interval) == 0)
                            {
                                for (int s = 0; s < ns; s++) j->comp[scan_ci[s]].pred_dc = 0;
                                iv_jalign_restart(j);
                            }
                            for (int s = 0; s < ns; s++)
                            {
                                iv_jcomp_t* cp = &j->comp[scan_ci[s]];
                                for (uint8_t vy = 0; vy < cp->vs; vy++)
                                {
                                    for (uint8_t hx = 0; hx < cp->hs; hx++)
                                    {
                                        uint32_t bx = mx * cp->hs + hx;
                                        uint32_t by = my * cp->vs + vy;
                                        if (bx >= cp->bx_count || by >= cp->by_count) continue;
                                        int16_t* coef = cp->coeffs + ((size_t)by * cp->bx_count + bx) * 64U;
                                        if (ah == 0) iv_jprog_dc_first(j, cp, coef, al);
                                        else iv_jprog_dc_refine(j, coef, al);
                                    }
                                }
                            }
                            mcu_done++;
                        }
                    }
                }
                iv_jprog_skip_to_marker(j);
            }
        }
    }

    if (!got_sof || !got_sos)
    {
        iv_set_err(err_out, err_cap, "JPEG SOF/SOS header not found");
        goto jpeg_done;
    }

    if (j->progressive)
    {
        int32_t block[64];
        uint8_t blk[64];
        for (int c = 0; c < j->ncomp; c++)
        {
            iv_jcomp_t* cp = &j->comp[c];
            const uint16_t* qt = j->qt[cp->qid & 3U];
            for (uint32_t by = 0; by < cp->by_count; by++)
            {
                for (uint32_t bx = 0; bx < cp->bx_count; bx++)
                {
                    const int16_t* coef = cp->coeffs + ((size_t)by * cp->bx_count + bx) * 64U;
                    for (int i = 0; i < 64; i++)
                        block[i] = (int32_t)coef[iv_jzigzag[i]] * (int32_t)qt[iv_jzigzag[i]];
                    iv_jidct_8x8(block, blk);
                    for (uint32_t y = 0; y < 8; y++)
                        memcpy(cp->plane + (size_t)(by * 8U + y) * cp->pw + (bx * 8U), blk + y * 8, 8);
                }
            }
        }
    }

    uint32_t* px = (uint32_t*)kcalloc((size_t)j->w * (size_t)j->h, sizeof(uint32_t));
    if (px == NULL)
    {
        iv_set_err(err_out, err_cap, "Out of memory for JPEG pixels");
        goto jpeg_done;
    }

    for (uint32_t y = 0; y < j->h; y++)
    {
        for (uint32_t x = 0; x < j->w; x++)
        {
            if (j->ncomp == 1)
            {
                uint8_t g = j->comp[0].plane[(size_t)y * j->comp[0].pw + x];
                px[(size_t)y * j->w + x] = 0xFF000000U | ((uint32_t)g << 16) | ((uint32_t)g << 8) | g;
            }
            else
            {
                uint32_t yx = (x * j->comp[0].hs) / (uint32_t)j->max_h;
                uint32_t yy = (y * j->comp[0].vs) / (uint32_t)j->max_v;
                uint32_t cbx = (x * j->comp[1].hs) / (uint32_t)j->max_h;
                uint32_t cby = (y * j->comp[1].vs) / (uint32_t)j->max_v;
                uint32_t crx = (x * j->comp[2].hs) / (uint32_t)j->max_h;
                uint32_t cry = (y * j->comp[2].vs) / (uint32_t)j->max_v;

                int32_t Y  = j->comp[0].plane[(size_t)yy * j->comp[0].pw + yx];
                int32_t Cb = (int32_t)j->comp[1].plane[(size_t)cby * j->comp[1].pw + cbx] - 128;
                int32_t Cr = (int32_t)j->comp[2].plane[(size_t)cry * j->comp[2].pw + crx] - 128;

                uint8_t r = iv_jclamp8(Y + ((359 * Cr + 128) >> 8));
                uint8_t g = iv_jclamp8(Y - ((88 * Cb + 183 * Cr + 128) >> 8));
                uint8_t b = iv_jclamp8(Y + ((454 * Cb + 128) >> 8));
                px[(size_t)y * j->w + x] = 0xFF000000U | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
            }
        }
    }

    *out_px = px;
    *out_w = j->w;
    *out_h = j->h;
    ok = 1;

jpeg_done:
    for (int c = 0; c < 4; c++)
    {
        if (j->comp[c].plane != NULL) kfree(j->comp[c].plane);
        if (j->comp[c].coeffs != NULL) kfree(j->comp[c].coeffs);
    }
    kfree(j);
    return ok;
}

int imageviewer_decode_file(const char* path, uint32_t** out_px, uint32_t* out_w, uint32_t* out_h,
                            char* err_out, size_t err_cap)
{
    if (out_px) *out_px = NULL;
    if (out_w) *out_w = 0;
    if (out_h) *out_h = 0;
    if (err_out && err_cap > 0) err_out[0] = '\0';

    if (path == NULL || path[0] == '\0')
    {
        iv_set_err(err_out, err_cap, "Invalid file path");
        return 0;
    }

    vfs_node_t* node = vfs_lookup(path);
    if (node == NULL || node->type != VFS_TYPE_FILE)
    {
        iv_set_err(err_out, err_cap, "File not found");
        return 0;
    }
    if (node->size == 0)
    {
        iv_set_err(err_out, err_cap, "File is empty");
        return 0;
    }
    if (node->size > IV_MAX_FILE_BYTES)
    {
        iv_set_err(err_out, err_cap, "File too large (max 8 MB)");
        return 0;
    }

    uint8_t* raw = (uint8_t*)kcalloc(1, (size_t)node->size);
    if (raw == NULL)
    {
        iv_set_err(err_out, err_cap, "Out of memory reading file");
        return 0;
    }

    int n = vfs_read(node, raw, (size_t)node->size, 0);
    if (n <= 0)
    {
        kfree(raw);
        iv_set_err(err_out, err_cap, "Could not read file");
        return 0;
    }

    int ok = 0;
    if (n >= 2 && raw[0] == 'B' && raw[1] == 'M')
        ok = iv_decode_bmp(raw, (size_t)n, out_px, out_w, out_h, err_out, err_cap);
    else if (n >= 8 && raw[0] == 137 && raw[1] == 'P' && raw[2] == 'N' && raw[3] == 'G')
        ok = iv_decode_png(raw, (size_t)n, out_px, out_w, out_h, err_out, err_cap);
    else if (n >= 4 && raw[0] == 0xFF && raw[1] == 0xD8)
        ok = iv_decode_jpeg(raw, (size_t)n, out_px, out_w, out_h, err_out, err_cap);
    else
        iv_set_err(err_out, err_cap, "Unsupported format (PNG/BMP/JPEG only)");

    kfree(raw);
    return ok;
}

/* ==================== UI ==================== */

static void iv_draw(gui_window_t* window)
{
    iv_state_t* st = (iv_state_t*)window->user_data;
    if (st == NULL) return;

    int32_t ox = window->x;
    int32_t oy = window->y + GUI_TITLEBAR_HEIGHT;
    uint32_t w = window->width;
    uint32_t h = window->height - GUI_TITLEBAR_HEIGHT;

    /* Ust koyu arac cubugu */
    graphics_fill_rect(ox, oy, w, IV_TOPBAR_H, 0xFF1E1E1EU);
    graphics_draw_line(ox, oy + IV_TOPBAR_H - 1, ox + (int32_t)w, oy + IV_TOPBAR_H - 1, 0xFF343434U);

    widgets_draw_button(ox + 8, oy + 6, 48, 24, "-", WIDGET_STATE_NORMAL);
    widgets_draw_button(ox + 62, oy + 6, 48, 24, "+", WIDGET_STATE_NORMAL);
    widgets_draw_button(ox + 116, oy + 6, 62, 24, "Fit", WIDGET_STATE_NORMAL);
    if (st->pixels != NULL)
        widgets_draw_button(ox + (int32_t)w - 178, oy + 6, 168, 24, "Set Wallpaper", WIDGET_STATE_NORMAL);

    /* Resim alani */
    int32_t cy = oy + IV_TOPBAR_H;
    uint32_t ch = (h > IV_TOPBAR_H + IV_STATUS_H) ? (h - IV_TOPBAR_H - IV_STATUS_H) : 80;
    graphics_fill_rect(ox, cy, w, ch, 0xFF121212U);

    if (st->pixels == NULL || st->img_w == 0 || st->img_h == 0)
    {
        graphics_draw_string(ox + 28, cy + 40,
                             st->status[0] ? st->status : "Cannot open image. Supported: PNG, BMP, JPEG.",
                             0xFFE0E0E0U, 0, 1);
    }
    else
    {
        uint32_t dw = st->img_w;
        uint32_t dh = st->img_h;
        if (st->zoom == 0)
        {
            uint32_t max_w = (w > 24) ? (w - 24) : 100;
            uint32_t max_h = (ch > 24) ? (ch - 24) : 80;
            if (dw > max_w) { dh = (uint32_t)(((uint64_t)dh * max_w) / dw); dw = max_w; }
            if (dh > max_h) { dw = (uint32_t)(((uint64_t)dw * max_h) / dh); dh = max_h; }
        }
        else
        {
            dw = (uint32_t)(((uint64_t)st->img_w * (uint32_t)st->zoom) / 100U);
            dh = (uint32_t)(((uint64_t)st->img_h * (uint32_t)st->zoom) / 100U);
        }
        if (dw < 1) dw = 1;
        if (dh < 1) dh = 1;

        int32_t dx0 = ox + ((int32_t)w - (int32_t)dw) / 2;
        int32_t dy0 = cy + ((int32_t)ch - (int32_t)dh) / 2;

        for (uint32_t y = 0; y < dh; y++)
        {
            int32_t py = dy0 + (int32_t)y;
            if (py < cy || py >= cy + (int32_t)ch) continue;
            uint32_t sy = (uint32_t)(((uint64_t)y * st->img_h) / dh);
            if (sy >= st->img_h) sy = st->img_h - 1;
            for (uint32_t x = 0; x < dw; x++)
            {
                int32_t px = dx0 + (int32_t)x;
                if (px < ox || px >= ox + (int32_t)w) continue;
                uint32_t sx = (uint32_t)(((uint64_t)x * st->img_w) / dw);
                if (sx >= st->img_w) sx = st->img_w - 1;
                uint32_t c = st->pixels[(size_t)sy * st->img_w + sx];
                if (((c >> 24) & 0xFFU) > 16)
                    graphics_draw_pixel(px, py, c);
            }
        }
    }

    /* Alt durum cubugu */
    int32_t sy = cy + (int32_t)ch;
    graphics_fill_rect(ox, sy, w, IV_STATUS_H, 0xFF1F1F1FU);
    graphics_draw_line(ox, sy, ox + (int32_t)w, sy, 0xFF343434U);
    char info[96];
    if (st->pixels != NULL)
        snprintf(info, sizeof(info), "%s  |  %ux%u  |  %s", st->title, st->img_w, st->img_h, st->format_label);
    else
        snprintf(info, sizeof(info), "%s", st->title);
    graphics_draw_string(ox + 12, sy + 8, info, 0xFFB8B8B8U, 0, 1);
    if (st->status[0] != '\0')
        graphics_draw_string(ox + (int32_t)w - 220, sy + 8, st->status, 0xFF60CDFFU, 0, 1);
}

static void iv_mouse(gui_window_t* window, int32_t x, int32_t y, uint8_t buttons)
{
    if ((buttons & MOUSE_BUTTON_LEFT) == 0) return;
    iv_state_t* st = (iv_state_t*)window->user_data;
    if (st == NULL) return;

    if (y >= 6 && y <= 30)
    {
        if (x >= 8 && x <= 56)
        {
            if (st->zoom == 0) st->zoom = 100;
            if (st->zoom > 25) st->zoom -= 25;
        }
        else if (x >= 62 && x <= 110)
        {
            if (st->zoom == 0) st->zoom = 100;
            if (st->zoom < 400) st->zoom += 25;
        }
        else if (x >= 116 && x <= 178)
        {
            st->zoom = 0;
        }
        else if (st->pixels != NULL && x >= (int32_t)window->width - 178 && x <= (int32_t)window->width - 10)
        {
            if (desktop_set_wallpaper_pixels(st->pixels, st->img_w, st->img_h))
                strncpy(st->status, "Wallpaper set", sizeof(st->status) - 1);
            else
                strncpy(st->status, "Failed to set wallpaper", sizeof(st->status) - 1);
        }
        compositor_invalidate();
    }
}

static void iv_close(gui_window_t* window)
{
    iv_state_t* st = (iv_state_t*)window->user_data;
    if (st != NULL)
    {
        if (st->pixels != NULL) kfree(st->pixels);
        kfree(st);
    }
    window->user_data = NULL;
}

gui_window_t* imageviewer_open(void)
{
    return imageviewer_open_file(NULL);
}

gui_window_t* imageviewer_open_file(const char* path)
{
    iv_state_t* st = (iv_state_t*)kcalloc(1, sizeof(*st));
    if (st == NULL) return NULL;
    strncpy(st->title, "Photo Viewer", sizeof(st->title) - 1);

    if (path != NULL && path[0] != '\0')
    {
        strncpy(st->path, path, sizeof(st->path) - 1);
        const char* base = strrchr(path, '/');
        strncpy(st->title, base ? base + 1 : path, sizeof(st->title) - 1);

        if (imageviewer_decode_file(path, &st->pixels, &st->img_w, &st->img_h, st->status, sizeof(st->status)))
        {
            size_t len = strlen(path);
            if (len >= 4 && (path[len - 3] == 'b' || path[len - 3] == 'B'))
                strncpy(st->format_label, "BMP", sizeof(st->format_label) - 1);
            else if (len >= 4 && (path[len - 3] == 'j' || path[len - 3] == 'J' ||
                                  (len >= 5 && (path[len - 4] == 'j' || path[len - 4] == 'J'))))
                strncpy(st->format_label, "JPEG", sizeof(st->format_label) - 1);
            else
                strncpy(st->format_label, "PNG", sizeof(st->format_label) - 1);
        }
    }

    gui_window_t* window = window_create(st->title, 150, 86, 680, 440, iv_draw);
    if (window == NULL)
    {
        if (st->pixels) kfree(st->pixels);
        kfree(st);
        return NULL;
    }
    window->background = 0xFF121212U;
    window->user_data = st;
    window->on_mouse = iv_mouse;
    window->on_close = iv_close;
    return window;
}
