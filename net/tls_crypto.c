#include "kernel.h"
#include "tls.h"

/* GOROS 2.4 - Freestanding TLS 1.3 Cryptographic Primitives
 * SHA-256, HMAC-SHA256, HKDF-Expand-Label, ChaCha20-Poly1305 AEAD, X25519.
 */

GOROS_INLINE uint32_t rotr32(uint32_t x, uint32_t n)
{
    return (x >> n) | (x << (32U - n));
}

GOROS_INLINE uint32_t rotl32(uint32_t x, uint32_t n)
{
    return (x << n) | (x >> (32U - n));
}

GOROS_INLINE uint32_t load32_le(const uint8_t* p)
{
    return ((uint32_t)p[0]) | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

GOROS_INLINE void store32_le(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

GOROS_INLINE void store64_le(uint8_t* p, uint64_t v)
{
    store32_le(p, (uint32_t)(v & 0xFFFFFFFFU));
    store32_le(p + 4, (uint32_t)(v >> 32));
}

GOROS_INLINE int ct_memcmp(const uint8_t* a, const uint8_t* b, size_t n)
{
    uint8_t diff = 0;
    for (size_t i = 0; i < n; i++)
        diff |= (uint8_t)(a[i] ^ b[i]);
    return diff;
}

/* ==================== SHA-256 (FIPS 180-4) ==================== */

static const uint32_t sha256_k[64] = {
    0x428a2f98U,0x71374491U,0xb5c0fbcfU,0xe9b5dba5U,0x3956c25bU,0x59f111f1U,0x923f82a4U,0xab1c5ed5U,
    0xd807aa98U,0x12835b01U,0x243185beU,0x550c7dc3U,0x72be5d74U,0x80deb1feU,0x9bdc06a7U,0xc19bf174U,
    0xe49b69c1U,0xefbe4786U,0x0fc19dc6U,0x240ca1ccU,0x2de92c6fU,0x4a7484aaU,0x5cb0a9dcU,0x76f988daU,
    0x983e5152U,0xa831c66dU,0xb00327c8U,0xbf597fc7U,0xc6e00bf3U,0xd5a79147U,0x06ca6351U,0x14292967U,
    0x27b70a85U,0x2e1b2138U,0x4d2c6dfcU,0x53380d13U,0x650a7354U,0x766a0abbU,0x81c2c92eU,0x92722c85U,
    0xa2bfe8a1U,0xa81a664bU,0xc24b8b70U,0xc76c51a3U,0xd192e819U,0xd6990624U,0xf40e3585U,0x106aa070U,
    0x19a4c116U,0x1e376c08U,0x2748774cU,0x34b0bcb5U,0x391c0cb3U,0x4ed8aa4aU,0x5b9cca4fU,0x682e6ff3U,
    0x748f82eeU,0x78a5636fU,0x84c87814U,0x8cc70208U,0x90befffaU,0xa4506cebU,0xbef9a3f7U,0xc67178f2U
};

static void sha256_transform(tls_sha256_ctx_t* ctx, const uint8_t data[64])
{
    uint32_t m[64];
    for (uint32_t i = 0; i < 16U; i++)
    {
        uint32_t j = i * 4U;
        m[i] = ((uint32_t)data[j] << 24) | ((uint32_t)data[j + 1] << 16) |
               ((uint32_t)data[j + 2] << 8) | ((uint32_t)data[j + 3]);
    }
    for (uint32_t i = 16U; i < 64U; i++)
    {
        uint32_t s0 = rotr32(m[i - 15], 7) ^ rotr32(m[i - 15], 18) ^ (m[i - 15] >> 3);
        uint32_t s1 = rotr32(m[i - 2], 17) ^ rotr32(m[i - 2], 19) ^ (m[i - 2] >> 10);
        m[i] = m[i - 16] + s0 + m[i - 7] + s1;
    }

    uint32_t a = ctx->state[0], b = ctx->state[1], c = ctx->state[2], d = ctx->state[3];
    uint32_t e = ctx->state[4], f = ctx->state[5], g = ctx->state[6], h = ctx->state[7];

    for (uint32_t i = 0; i < 64U; i++)
    {
        uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + sha256_k[i] + m[i];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;

        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }

    ctx->state[0] += a; ctx->state[1] += b; ctx->state[2] += c; ctx->state[3] += d;
    ctx->state[4] += e; ctx->state[5] += f; ctx->state[6] += g; ctx->state[7] += h;
}

void tls_sha256_init(tls_sha256_ctx_t* ctx)
{
    ctx->datalen = 0;
    ctx->bitlen = 0;
    ctx->state[0] = 0x6a09e667U; ctx->state[1] = 0xbb67ae85U;
    ctx->state[2] = 0x3c6ef372U; ctx->state[3] = 0xa54ff53aU;
    ctx->state[4] = 0x510e527fU; ctx->state[5] = 0x9b05688cU;
    ctx->state[6] = 0x1f83d9abU; ctx->state[7] = 0x5be0cd19U;
}

void tls_sha256_update(tls_sha256_ctx_t* ctx, const uint8_t* data, size_t len)
{
    for (size_t i = 0; i < len; i++)
    {
        ctx->data[ctx->datalen++] = data[i];
        if (ctx->datalen == 64U)
        {
            sha256_transform(ctx, ctx->data);
            ctx->bitlen += 512ULL;
            ctx->datalen = 0;
        }
    }
}

void tls_sha256_final(tls_sha256_ctx_t* ctx, uint8_t out[TLS_SHA256_SIZE])
{
    uint32_t i = ctx->datalen;
    ctx->data[i++] = 0x80U;
    if (i > 56U)
    {
        while (i < 64U) ctx->data[i++] = 0;
        sha256_transform(ctx, ctx->data);
        i = 0;
    }
    while (i < 56U) ctx->data[i++] = 0;

    ctx->bitlen += (uint64_t)ctx->datalen * 8ULL;
    for (int k = 0; k < 8; k++)
        ctx->data[63 - k] = (uint8_t)((ctx->bitlen >> (k * 8)) & 0xFFU);
    sha256_transform(ctx, ctx->data);

    for (uint32_t k = 0; k < 8U; k++)
    {
        out[k * 4U + 0] = (uint8_t)((ctx->state[k] >> 24) & 0xFFU);
        out[k * 4U + 1] = (uint8_t)((ctx->state[k] >> 16) & 0xFFU);
        out[k * 4U + 2] = (uint8_t)((ctx->state[k] >> 8) & 0xFFU);
        out[k * 4U + 3] = (uint8_t)(ctx->state[k] & 0xFFU);
    }
}

void tls_sha256(const uint8_t* data, size_t len, uint8_t out[TLS_SHA256_SIZE])
{
    tls_sha256_ctx_t ctx;
    tls_sha256_init(&ctx);
    tls_sha256_update(&ctx, data, len);
    tls_sha256_final(&ctx, out);
}

/* ==================== HMAC-SHA256 & HKDF ==================== */

void tls_hmac_sha256(const uint8_t* key, size_t key_len,
                     const uint8_t* msg, size_t msg_len,
                     uint8_t out[TLS_SHA256_SIZE])
{
    uint8_t kpad[64];
    uint8_t ipad[64];
    uint8_t opad[64];
    memset(kpad, 0, sizeof(kpad));

    if (key_len > 64U)
        tls_sha256(key, key_len, kpad);
    else if (key != NULL && key_len > 0)
        memcpy(kpad, key, key_len);

    for (size_t i = 0; i < 64U; i++)
    {
        ipad[i] = (uint8_t)(kpad[i] ^ 0x36U);
        opad[i] = (uint8_t)(kpad[i] ^ 0x5CU);
    }

    uint8_t inner[TLS_SHA256_SIZE];
    tls_sha256_ctx_t ctx;
    tls_sha256_init(&ctx);
    tls_sha256_update(&ctx, ipad, 64U);
    if (msg != NULL && msg_len > 0)
        tls_sha256_update(&ctx, msg, msg_len);
    tls_sha256_final(&ctx, inner);

    tls_sha256_init(&ctx);
    tls_sha256_update(&ctx, opad, 64U);
    tls_sha256_update(&ctx, inner, TLS_SHA256_SIZE);
    tls_sha256_final(&ctx, out);
}

void tls_hkdf_extract(const uint8_t* salt, size_t salt_len,
                      const uint8_t* ikm, size_t ikm_len,
                      uint8_t prk[TLS_SHA256_SIZE])
{
    uint8_t zero_salt[TLS_SHA256_SIZE];
    if (salt == NULL || salt_len == 0)
    {
        memset(zero_salt, 0, sizeof(zero_salt));
        salt = zero_salt;
        salt_len = sizeof(zero_salt);
    }
    tls_hmac_sha256(salt, salt_len, ikm, ikm_len, prk);
}

void tls_hkdf_expand(const uint8_t prk[TLS_SHA256_SIZE],
                     const uint8_t* info, size_t info_len,
                     uint8_t* okm, size_t okm_len)
{
    uint8_t t[TLS_SHA256_SIZE];
    uint8_t buf[TLS_SHA256_SIZE + 256];
    size_t tlen = 0;
    size_t pos = 0;
    uint8_t ctr = 1;

    while (pos < okm_len && info_len < 250U)
    {
        size_t blen = 0;
        if (tlen > 0)
        {
            memcpy(buf + blen, t, tlen);
            blen += tlen;
        }
        if (info != NULL && info_len > 0)
        {
            memcpy(buf + blen, info, info_len);
            blen += info_len;
        }
        buf[blen++] = ctr++;
        tls_hmac_sha256(prk, TLS_SHA256_SIZE, buf, blen, t);
        tlen = TLS_SHA256_SIZE;

        size_t copy = okm_len - pos;
        if (copy > TLS_SHA256_SIZE) copy = TLS_SHA256_SIZE;
        memcpy(okm + pos, t, copy);
        pos += copy;
    }
}

void tls_hkdf_expand_label(const uint8_t secret[TLS_SHA256_SIZE],
                           const char* label,
                           const uint8_t* context, size_t context_len,
                           uint8_t* out, size_t out_len)
{
    uint8_t info[256];
    size_t pos = 0;
    const char prefix[] = "tls13 ";
    size_t llen = strlen(label);

    info[pos++] = (uint8_t)((out_len >> 8) & 0xFFU);
    info[pos++] = (uint8_t)(out_len & 0xFFU);
    info[pos++] = (uint8_t)(6U + llen);
    memcpy(info + pos, prefix, 6U); pos += 6U;
    memcpy(info + pos, label, llen); pos += llen;
    info[pos++] = (uint8_t)(context_len & 0xFFU);
    if (context != NULL && context_len > 0)
    {
        memcpy(info + pos, context, context_len);
        pos += context_len;
    }
    tls_hkdf_expand(secret, info, pos, out, out_len);
}

/* ==================== ChaCha20 (RFC 8439) ==================== */

#define QR(a, b, c, d) \
    a += b; d ^= a; d = rotl32(d, 16); \
    c += d; b ^= c; b = rotl32(b, 12); \
    a += b; d ^= a; d = rotl32(d, 8);  \
    c += d; b ^= c; b = rotl32(b, 7);

static void chacha20_block(const uint8_t key[32], uint32_t counter,
                           const uint8_t nonce[12], uint8_t out[64])
{
    uint32_t s[16], x[16];
    s[0] = 0x61707865U; s[1] = 0x3320646eU; s[2] = 0x79622d32U; s[3] = 0x6b206574U;
    for (int i = 0; i < 8; i++) s[4 + i] = load32_le(key + i * 4);
    s[12] = counter;
    s[13] = load32_le(nonce + 0);
    s[14] = load32_le(nonce + 4);
    s[15] = load32_le(nonce + 8);
    memcpy(x, s, sizeof(s));

    for (int i = 0; i < 10; i++)
    {
        QR(x[0], x[4], x[8],  x[12]);
        QR(x[1], x[5], x[9],  x[13]);
        QR(x[2], x[6], x[10], x[14]);
        QR(x[3], x[7], x[11], x[15]);
        QR(x[0], x[5], x[10], x[15]);
        QR(x[1], x[6], x[11], x[12]);
        QR(x[2], x[7], x[8],  x[13]);
        QR(x[3], x[4], x[9],  x[14]);
    }
    for (int i = 0; i < 16; i++) store32_le(out + i * 4, x[i] + s[i]);
}

static void chacha20_xor(const uint8_t key[32], uint32_t counter,
                         const uint8_t nonce[12],
                         const uint8_t* in, uint8_t* out, size_t len)
{
    uint8_t ks[64];
    size_t pos = 0;
    while (pos < len)
    {
        chacha20_block(key, counter++, nonce, ks);
        size_t chunk = len - pos;
        if (chunk > 64U) chunk = 64U;
        for (size_t i = 0; i < chunk; i++)
            out[pos + i] = (uint8_t)(in[pos + i] ^ ks[i]);
        pos += chunk;
    }
}

/* ==================== Poly1305 (RFC 8439) ==================== */

static void poly1305_mac(const uint8_t key[32],
                         const uint8_t* aad, size_t aad_len,
                         const uint8_t* ct, size_t ct_len,
                         uint8_t tag[16])
{
    uint32_t r0 = (load32_le(key + 0)) & 0x3ffffffU;
    uint32_t r1 = (load32_le(key + 3) >> 2) & 0x3ffff03U;
    uint32_t r2 = (load32_le(key + 6) >> 4) & 0x3ffc0ffU;
    uint32_t r3 = (load32_le(key + 9) >> 6) & 0x3f03fffU;
    uint32_t r4 = (load32_le(key + 12) >> 8) & 0x00fffffU;

    uint32_t s1 = r1 * 5U, s2 = r2 * 5U, s3 = r3 * 5U, s4 = r4 * 5U;
    uint32_t h0 = 0, h1 = 0, h2 = 0, h3 = 0, h4 = 0;

    uint8_t blk[16];
    const uint8_t* streams[2] = { aad, ct };
    size_t lens[2] = { aad_len, ct_len };

    for (int st = 0; st < 2; st++)
    {
        const uint8_t* p = streams[st];
        size_t rem = lens[st];
        while (rem > 0)
        {
            size_t n = (rem >= 16U) ? 16U : rem;
            memset(blk, 0, 16U);
            if (p != NULL) memcpy(blk, p, n);
            p += n;
            rem -= n;

            h0 += load32_le(blk + 0) & 0x3ffffffU;
            h1 += (load32_le(blk + 3) >> 2) & 0x3ffffffU;
            h2 += (load32_le(blk + 6) >> 4) & 0x3ffffffU;
            h3 += (load32_le(blk + 9) >> 6) & 0x3ffffffU;
            h4 += (load32_le(blk + 12) >> 8) | (1U << 24);

            uint64_t d0 = (uint64_t)h0 * r0 + (uint64_t)h1 * s4 + (uint64_t)h2 * s3 + (uint64_t)h3 * s2 + (uint64_t)h4 * s1;
            uint64_t d1 = (uint64_t)h0 * r1 + (uint64_t)h1 * r0 + (uint64_t)h2 * s4 + (uint64_t)h3 * s3 + (uint64_t)h4 * s2;
            uint64_t d2 = (uint64_t)h0 * r2 + (uint64_t)h1 * r1 + (uint64_t)h2 * r0 + (uint64_t)h3 * s4 + (uint64_t)h4 * s3;
            uint64_t d3 = (uint64_t)h0 * r3 + (uint64_t)h1 * r2 + (uint64_t)h2 * r1 + (uint64_t)h3 * r0 + (uint64_t)h4 * s4;
            uint64_t d4 = (uint64_t)h0 * r4 + (uint64_t)h1 * r3 + (uint64_t)h2 * r2 + (uint64_t)h3 * r1 + (uint64_t)h4 * r0;

            uint32_t c;
            c = (uint32_t)(d0 >> 26); h0 = (uint32_t)d0 & 0x3ffffffU; d1 += c;
            c = (uint32_t)(d1 >> 26); h1 = (uint32_t)d1 & 0x3ffffffU; d2 += c;
            c = (uint32_t)(d2 >> 26); h2 = (uint32_t)d2 & 0x3ffffffU; d3 += c;
            c = (uint32_t)(d3 >> 26); h3 = (uint32_t)d3 & 0x3ffffffU; d4 += c;
            c = (uint32_t)(d4 >> 26); h4 = (uint32_t)d4 & 0x3ffffffU; h0 += c * 5U;
            c = h0 >> 26; h0 &= 0x3ffffffU; h1 += c;
        }
    }

    /* Final length block (aad_len || ct_len in LE 64-bit) */
    store64_le(blk + 0, (uint64_t)aad_len);
    store64_le(blk + 8, (uint64_t)ct_len);
    h0 += load32_le(blk + 0) & 0x3ffffffU;
    h1 += (load32_le(blk + 3) >> 2) & 0x3ffffffU;
    h2 += (load32_le(blk + 6) >> 4) & 0x3ffffffU;
    h3 += (load32_le(blk + 9) >> 6) & 0x3ffffffU;
    h4 += (load32_le(blk + 12) >> 8) | (1U << 24);
    uint64_t d0 = (uint64_t)h0 * r0 + (uint64_t)h1 * s4 + (uint64_t)h2 * s3 + (uint64_t)h3 * s2 + (uint64_t)h4 * s1;
    uint64_t d1 = (uint64_t)h0 * r1 + (uint64_t)h1 * r0 + (uint64_t)h2 * s4 + (uint64_t)h3 * s3 + (uint64_t)h4 * s2;
    uint64_t d2 = (uint64_t)h0 * r2 + (uint64_t)h1 * r1 + (uint64_t)h2 * r0 + (uint64_t)h3 * s4 + (uint64_t)h4 * s3;
    uint64_t d3 = (uint64_t)h0 * r3 + (uint64_t)h1 * r2 + (uint64_t)h2 * r1 + (uint64_t)h3 * r0 + (uint64_t)h4 * s4;
    uint64_t d4 = (uint64_t)h0 * r4 + (uint64_t)h1 * r3 + (uint64_t)h2 * r2 + (uint64_t)h3 * r1 + (uint64_t)h4 * r0;
    uint32_t c;
    c = (uint32_t)(d0 >> 26); h0 = (uint32_t)d0 & 0x3ffffffU; d1 += c;
    c = (uint32_t)(d1 >> 26); h1 = (uint32_t)d1 & 0x3ffffffU; d2 += c;
    c = (uint32_t)(d2 >> 26); h2 = (uint32_t)d2 & 0x3ffffffU; d3 += c;
    c = (uint32_t)(d3 >> 26); h3 = (uint32_t)d3 & 0x3ffffffU; d4 += c;
    c = (uint32_t)(d4 >> 26); h4 = (uint32_t)d4 & 0x3ffffffU; h0 += c * 5U;
    c = h0 >> 26; h0 &= 0x3ffffffU; h1 += c;

    /* Final carry */
    c = h1 >> 26; h1 &= 0x3ffffffU; h2 += c;
    c = h2 >> 26; h2 &= 0x3ffffffU; h3 += c;
    c = h3 >> 26; h3 &= 0x3ffffffU; h4 += c;
    c = h4 >> 26; h4 &= 0x3ffffffU; h0 += c * 5U;
    c = h0 >> 26; h0 &= 0x3ffffffU; h1 += c;

    uint32_t g0 = h0 + 5U; c = g0 >> 26; g0 &= 0x3ffffffU;
    uint32_t g1 = h1 + c;  c = g1 >> 26; g1 &= 0x3ffffffU;
    uint32_t g2 = h2 + c;  c = g2 >> 26; g2 &= 0x3ffffffU;
    uint32_t g3 = h3 + c;  c = g3 >> 26; g3 &= 0x3ffffffU;
    uint32_t g4 = h4 + c - (1U << 26);

    uint32_t mask = (g4 >> 31) - 1U;
    g0 &= mask; g1 &= mask; g2 &= mask; g3 &= mask; g4 &= mask;
    mask = ~mask;
    h0 = (h0 & mask) | g0;
    h1 = (h1 & mask) | g1;
    h2 = (h2 & mask) | g2;
    h3 = (h3 & mask) | g3;
    h4 = (h4 & mask) | g4;

    uint64_t f0 = ((uint64_t)h0 | ((uint64_t)h1 << 26)) & 0xFFFFFFFFU;
    uint64_t f1 = (((uint64_t)h1 >> 6) | ((uint64_t)h2 << 20)) & 0xFFFFFFFFU;
    uint64_t f2 = (((uint64_t)h2 >> 12) | ((uint64_t)h3 << 14)) & 0xFFFFFFFFU;
    uint64_t f3 = (((uint64_t)h3 >> 18) | ((uint64_t)h4 << 8)) & 0xFFFFFFFFU;

    uint64_t acc;
    acc = f0 + load32_le(key + 16); store32_le(tag + 0, (uint32_t)acc);
    acc = f1 + load32_le(key + 20) + (acc >> 32); store32_le(tag + 4, (uint32_t)acc);
    acc = f2 + load32_le(key + 24) + (acc >> 32); store32_le(tag + 8, (uint32_t)acc);
    acc = f3 + load32_le(key + 28) + (acc >> 32); store32_le(tag + 12, (uint32_t)acc);
}

int tls_chacha20_poly1305_encrypt(
    const uint8_t key[32], const uint8_t nonce[12],
    const uint8_t* aad, size_t aad_len,
    const uint8_t* pt, size_t pt_len,
    uint8_t* ct, uint8_t tag[16])
{
    uint8_t poly_key[64];
    chacha20_block(key, 0, nonce, poly_key);
    if (pt_len > 0)
        chacha20_xor(key, 1, nonce, pt, ct, pt_len);
    poly1305_mac(poly_key, aad, aad_len, ct, pt_len, tag);
    return 0;
}

int tls_chacha20_poly1305_decrypt(
    const uint8_t key[32], const uint8_t nonce[12],
    const uint8_t* aad, size_t aad_len,
    const uint8_t* ct, size_t ct_len,
    const uint8_t tag[16], uint8_t* pt)
{
    uint8_t poly_key[64];
    uint8_t calc_tag[16];
    chacha20_block(key, 0, nonce, poly_key);
    poly1305_mac(poly_key, aad, aad_len, ct, ct_len, calc_tag);
    if (ct_memcmp(calc_tag, tag, 16U) != 0)
        return -1;
    if (ct_len > 0)
        chacha20_xor(key, 1, nonce, ct, pt, ct_len);
    return 0;
}

/* ==================== X25519 (RFC 7748) ==================== */

typedef int64_t fe25519[16];

static void fe_car(fe25519 o)
{
    for (int i = 0; i < 16; i++)
    {
        o[i] += (1LL << 16);
        int64_t c = o[i] >> 16;
        o[(i + 1) & 15] += c - 1 + 37 * (c - 1) * (i == 15);
        o[i] -= c << 16;
    }
}

static void fe_sel(fe25519 p, fe25519 q, int b)
{
    int64_t c = ~(int64_t)(b - 1);
    for (int i = 0; i < 16; i++)
    {
        int64_t t = c & (p[i] ^ q[i]);
        p[i] ^= t;
        q[i] ^= t;
    }
}

static void fe_unpack(fe25519 o, const uint8_t n[32])
{
    for (int i = 0; i < 16; i++)
        o[i] = (int64_t)n[2 * i] + ((int64_t)n[2 * i + 1] << 8);
    o[15] &= 0x7fff;
}

static void fe_pack(uint8_t o[32], const fe25519 n)
{
    fe25519 t, m;
    memcpy(t, n, sizeof(t));
    fe_car(t); fe_car(t); fe_car(t);
    for (int j = 0; j < 2; j++)
    {
        m[0] = t[0] - 0xffed;
        for (int i = 1; i < 15; i++)
        {
            m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1);
            m[i - 1] &= 0xffff;
        }
        m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
        int b = (int)((m[15] >> 16) & 1);
        m[14] &= 0xffff;
        fe_sel(t, m, 1 - b);
    }
    for (int i = 0; i < 16; i++)
    {
        o[2 * i]     = (uint8_t)(t[i] & 0xff);
        o[2 * i + 1] = (uint8_t)(t[i] >> 8);
    }
}

static void fe_add(fe25519 o, const fe25519 a, const fe25519 b)
{
    for (int i = 0; i < 16; i++) o[i] = a[i] + b[i];
}

static void fe_sub(fe25519 o, const fe25519 a, const fe25519 b)
{
    for (int i = 0; i < 16; i++) o[i] = a[i] - b[i];
}

static void fe_mul(fe25519 o, const fe25519 a, const fe25519 b)
{
    int64_t t[31];
    memset(t, 0, sizeof(t));
    for (int i = 0; i < 16; i++)
        for (int j = 0; j < 16; j++)
            t[i + j] += a[i] * b[j];
    for (int i = 0; i < 15; i++)
        t[i] += 38 * t[i + 16];
    for (int i = 0; i < 16; i++) o[i] = t[i];
    fe_car(o); fe_car(o);
}

static void fe_sq(fe25519 o, const fe25519 a) { fe_mul(o, a, a); }

static void fe_inv(fe25519 o, const fe25519 i)
{
    fe25519 c;
    memcpy(c, i, sizeof(c));
    for (int a = 253; a >= 0; a--)
    {
        fe_sq(c, c);
        if (a != 2 && a != 4) fe_mul(c, c, i);
    }
    memcpy(o, c, sizeof(c));
}

static const fe25519 fe_121665 = { 0xdb41, 1, 0 };

void tls_x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t u_coord[32])
{
    uint8_t z[32];
    memcpy(z, scalar, 32U);
    z[0]  &= 248U;
    z[31] &= 127U;
    z[31] |= 64U;

    fe25519 x, a, b, c, d, e, f;
    fe_unpack(x, u_coord);
    memset(a, 0, sizeof(a)); a[0] = 1;
    memcpy(b, x, sizeof(b));
    memset(c, 0, sizeof(c));
    memset(d, 0, sizeof(d)); d[0] = 1;

    for (int i = 254; i >= 0; i--)
    {
        int r = (z[i >> 3] >> (i & 7)) & 1;
        fe_sel(a, b, r);
        fe_sel(c, d, r);
        fe_add(e, a, c); fe_sub(a, a, c);
        fe_add(c, b, d); fe_sub(b, b, d);
        fe_sq(d, e); fe_sq(f, a);
        fe_mul(a, c, a); fe_mul(c, b, e);
        fe_add(e, a, c); fe_sub(a, a, c);
        fe_sq(b, a); fe_sub(c, d, f);
        fe_mul(a, c, fe_121665); fe_add(a, a, d);
        fe_mul(c, c, a); fe_mul(a, d, f);
        fe_mul(d, b, x); fe_sq(b, e);
        fe_sel(a, b, r);
        fe_sel(c, d, r);
    }
    fe_inv(c, c);
    fe_mul(a, a, c);
    fe_pack(out, a);
}

void tls_x25519_public(uint8_t pub[32], const uint8_t priv[32])
{
    uint8_t basepoint[32];
    memset(basepoint, 0, sizeof(basepoint));
    basepoint[0] = 9;
    tls_x25519(pub, priv, basepoint);
}

/* ==================== Entropy ==================== */

static uint64_t rdtsc_read(void)
{
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}

void tls_random_bytes(uint8_t* out, size_t len)
{
    static uint64_t counter = 0;
    uint8_t seed[32];
    uint8_t block[32];
    size_t pos = 0;

    while (pos < len)
    {
        uint64_t t1 = rdtsc_read();
        uint64_t t2 = scheduler_get_ticks();
        uint64_t c  = ++counter;
        store64_le(seed + 0, t1);
        store64_le(seed + 8, t2);
        store64_le(seed + 16, c);
        store64_le(seed + 24, t1 ^ (t2 << 13) ^ (c * 0x9e3779b97f4a7c15ULL));
        tls_sha256(seed, 32U, block);

        size_t copy = len - pos;
        if (copy > 32U) copy = 32U;
        memcpy(out + pos, block, copy);
        pos += copy;
    }
}

/* ==================== AES-128 + GCM (FIPS 197 / SP 800-38D) ==================== */

static const uint8_t aes_sbox[256] = {
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
    0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
    0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
    0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
    0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
    0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
};

static const uint8_t aes_rcon[10] = {
    0x01,0x02,0x04,0x08,0x10,0x20,0x40,0x80,0x1b,0x36
};

GOROS_INLINE uint8_t aes_xtime(uint8_t x)
{
    return (uint8_t)((x << 1) ^ ((x & 0x80U) ? 0x1bU : 0x00U));
}

static void aes128_key_expand(const uint8_t key[16], uint8_t rk[176])
{
    memcpy(rk, key, 16U);
    for (int i = 4; i < 44; i++)
    {
        uint8_t t[4];
        memcpy(t, rk + (i - 1) * 4, 4U);
        if ((i % 4) == 0)
        {
            uint8_t tmp = t[0];
            t[0] = (uint8_t)(aes_sbox[t[1]] ^ aes_rcon[(i / 4) - 1]);
            t[1] = aes_sbox[t[2]];
            t[2] = aes_sbox[t[3]];
            t[3] = aes_sbox[tmp];
        }
        for (int j = 0; j < 4; j++)
            rk[i * 4 + j] = (uint8_t)(rk[(i - 4) * 4 + j] ^ t[j]);
    }
}

static void aes128_encrypt_block(const uint8_t rk[176], const uint8_t in[16], uint8_t out[16])
{
    uint8_t s[16];
    for (int i = 0; i < 16; i++) s[i] = (uint8_t)(in[i] ^ rk[i]);

    for (int round = 1; round <= 10; round++)
    {
        /* SubBytes */
        for (int i = 0; i < 16; i++) s[i] = aes_sbox[s[i]];

        /* ShiftRows */
        uint8_t t;
        t = s[1]; s[1] = s[5]; s[5] = s[9]; s[9] = s[13]; s[13] = t;
        t = s[2]; s[2] = s[10]; s[10] = t;
        t = s[6]; s[6] = s[14]; s[14] = t;
        t = s[15]; s[15] = s[11]; s[11] = s[7]; s[7] = s[3]; s[3] = t;

        /* MixColumns (rounds 1..9) */
        if (round < 10)
        {
            for (int c = 0; c < 4; c++)
            {
                uint8_t* col = s + c * 4;
                uint8_t a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3];
                uint8_t x = (uint8_t)(a0 ^ a1 ^ a2 ^ a3);
                col[0] ^= (uint8_t)(x ^ aes_xtime((uint8_t)(a0 ^ a1)));
                col[1] ^= (uint8_t)(x ^ aes_xtime((uint8_t)(a1 ^ a2)));
                col[2] ^= (uint8_t)(x ^ aes_xtime((uint8_t)(a2 ^ a3)));
                col[3] ^= (uint8_t)(x ^ aes_xtime((uint8_t)(a3 ^ a0)));
            }
        }

        /* AddRoundKey */
        const uint8_t* k = rk + round * 16;
        for (int i = 0; i < 16; i++) s[i] ^= k[i];
    }
    memcpy(out, s, 16U);
}

static void ghash_mul(const uint8_t x[16], const uint8_t y[16], uint8_t out[16])
{
    uint8_t z[16], v[16];
    memset(z, 0, 16U);
    memcpy(v, y, 16U);

    for (int i = 0; i < 128; i++)
    {
        if ((x[i >> 3] >> (7 - (i & 7))) & 1U)
        {
            for (int j = 0; j < 16; j++) z[j] ^= v[j];
        }
        uint8_t lsb = (uint8_t)(v[15] & 1U);
        for (int j = 15; j > 0; j--)
            v[j] = (uint8_t)((v[j] >> 1) | ((v[j - 1] & 1U) << 7));
        v[0] >>= 1;
        if (lsb) v[0] ^= 0xE1U;
    }
    memcpy(out, z, 16U);
}

static void ghash_update(const uint8_t h[16], uint8_t y[16], const uint8_t* data, size_t len)
{
    uint8_t blk[16];
    size_t pos = 0;
    while (pos < len)
    {
        size_t chunk = len - pos;
        if (chunk > 16U) chunk = 16U;
        memset(blk, 0, 16U);
        memcpy(blk, data + pos, chunk);
        for (int i = 0; i < 16; i++) y[i] ^= blk[i];
        ghash_mul(y, h, y);
        pos += chunk;
    }
}

GOROS_INLINE void store64_be(uint8_t* p, uint64_t v)
{
    for (int i = 0; i < 8; i++)
        p[i] = (uint8_t)((v >> (56 - i * 8)) & 0xFFU);
}

static void aes128_gcm_ctr(const uint8_t rk[176], const uint8_t j0[16],
                           const uint8_t* in, uint8_t* out, size_t len)
{
    uint8_t ctr[16], ks[16];
    memcpy(ctr, j0, 16U);
    size_t pos = 0;
    while (pos < len)
    {
        for (int i = 15; i >= 12; i--)
        {
            if (++ctr[i] != 0) break;
        }
        aes128_encrypt_block(rk, ctr, ks);
        size_t chunk = len - pos;
        if (chunk > 16U) chunk = 16U;
        for (size_t i = 0; i < chunk; i++)
            out[pos + i] = (uint8_t)(in[pos + i] ^ ks[i]);
        pos += chunk;
    }
}

int tls_aes128_gcm_encrypt(
    const uint8_t key[16], const uint8_t nonce[12],
    const uint8_t* aad, size_t aad_len,
    const uint8_t* pt, size_t pt_len,
    uint8_t* ct, uint8_t tag[16])
{
    uint8_t rk[176], h[16], j0[16], s[16], lens[16], e_j0[16];
    uint8_t zero[16];
    memset(zero, 0, 16U);
    memset(s, 0, 16U);

    aes128_key_expand(key, rk);
    aes128_encrypt_block(rk, zero, h);

    memcpy(j0, nonce, 12U);
    j0[12] = 0; j0[13] = 0; j0[14] = 0; j0[15] = 1;

    if (pt_len > 0)
        aes128_gcm_ctr(rk, j0, pt, ct, pt_len);

    if (aad != NULL && aad_len > 0)
        ghash_update(h, s, aad, aad_len);
    if (pt_len > 0)
        ghash_update(h, s, ct, pt_len);
    store64_be(lens + 0, (uint64_t)aad_len * 8ULL);
    store64_be(lens + 8, (uint64_t)pt_len * 8ULL);
    ghash_update(h, s, lens, 16U);

    aes128_encrypt_block(rk, j0, e_j0);
    for (int i = 0; i < 16; i++) tag[i] = (uint8_t)(s[i] ^ e_j0[i]);
    return 0;
}

int tls_aes128_gcm_decrypt(
    const uint8_t key[16], const uint8_t nonce[12],
    const uint8_t* aad, size_t aad_len,
    const uint8_t* ct, size_t ct_len,
    const uint8_t tag[16], uint8_t* pt)
{
    uint8_t rk[176], h[16], j0[16], s[16], lens[16], e_j0[16], calc_tag[16];
    uint8_t zero[16];
    memset(zero, 0, 16U);
    memset(s, 0, 16U);

    aes128_key_expand(key, rk);
    aes128_encrypt_block(rk, zero, h);

    memcpy(j0, nonce, 12U);
    j0[12] = 0; j0[13] = 0; j0[14] = 0; j0[15] = 1;

    if (aad != NULL && aad_len > 0)
        ghash_update(h, s, aad, aad_len);
    if (ct_len > 0)
        ghash_update(h, s, ct, ct_len);
    store64_be(lens + 0, (uint64_t)aad_len * 8ULL);
    store64_be(lens + 8, (uint64_t)ct_len * 8ULL);
    ghash_update(h, s, lens, 16U);

    aes128_encrypt_block(rk, j0, e_j0);
    for (int i = 0; i < 16; i++) calc_tag[i] = (uint8_t)(s[i] ^ e_j0[i]);
    if (ct_memcmp(calc_tag, tag, 16U) != 0)
        return -1;

    if (ct_len > 0)
        aes128_gcm_ctr(rk, j0, ct, pt, ct_len);
    return 0;
}
