#include "kernel.h"
#include "wifi_sae.h"

/* GOROS 2.4 - WPA3-SAE (IEEE 802.11-2020 Dragonfly ECC P-256, Grup 19) */

/* ==================== SHA-256 (FIPS 180-4) ==================== */

static const uint32_t sha256_k[64] = {
    0x428A2F98U, 0x71374491U, 0xB5C0FBCFU, 0xE9B5DBA5U, 0x3956C25BU, 0x59F111F1U, 0x923F82A4U, 0xAB1C5ED5U,
    0xD807AA98U, 0x12835B01U, 0x243185BEU, 0x550C7DC3U, 0x72BE5D74U, 0x80DEB1FEU, 0x9BDC06A7U, 0xC19BF174U,
    0xE49B69C1U, 0xEFBE4786U, 0x0FC19DC6U, 0x240CA1CCU, 0x2DE92C6FU, 0x4A7484AAU, 0x5CB0A9DCU, 0x76F988DAU,
    0x983E5152U, 0xA831C66DU, 0xB00327C8U, 0xBF597FC7U, 0xC6E00BF3U, 0xD5A79147U, 0x06CA6351U, 0x14292967U,
    0x27B70A85U, 0x2E1B2138U, 0x4D2C6DFCU, 0x53380D13U, 0x650A7354U, 0x766A0ABBU, 0x81C2C92EU, 0x92722C85U,
    0xA2BFE8A1U, 0xA81A664BU, 0xC24B8B70U, 0xC76C51A3U, 0xD192E819U, 0xD6990624U, 0xF40E3585U, 0x106AA070U,
    0x19A4C116U, 0x1E376C08U, 0x2748774CU, 0x34B0BCB5U, 0x391C0CB3U, 0x4ED8AA4AU, 0x5B9CCA4FU, 0x682E6FF3U,
    0x748F82EEU, 0x78A5636FU, 0x84C87814U, 0x8CC70208U, 0x90BEFFFAU, 0xA4506CEBU, 0xBEF9A3F7U, 0xC67178F2U
};

static inline uint32_t ror32(uint32_t x, uint32_t n)
{
    return (x >> n) | (x << (32U - n));
}

static void sha256_transform(uint32_t state[8], const uint8_t block[64])
{
    uint32_t w[64];
    for (uint32_t i = 0; i < 16U; i++)
    {
        w[i] = ((uint32_t)block[i * 4U] << 24) |
               ((uint32_t)block[i * 4U + 1U] << 16) |
               ((uint32_t)block[i * 4U + 2U] << 8) |
               ((uint32_t)block[i * 4U + 3U]);
    }
    for (uint32_t i = 16U; i < 64U; i++)
    {
        uint32_t s0 = ror32(w[i - 15U], 7) ^ ror32(w[i - 15U], 18) ^ (w[i - 15U] >> 3);
        uint32_t s1 = ror32(w[i - 2U], 17) ^ ror32(w[i - 2U], 19) ^ (w[i - 2U] >> 10);
        w[i] = w[i - 16U] + s0 + w[i - 7U] + s1;
    }

    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint32_t e = state[4], f = state[5], g = state[6], h = state[7];

    for (uint32_t i = 0; i < 64U; i++)
    {
        uint32_t S1 = ror32(e, 6) ^ ror32(e, 11) ^ ror32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t temp1 = h + S1 + ch + sha256_k[i] + w[i];
        uint32_t S0 = ror32(a, 2) ^ ror32(a, 13) ^ ror32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = S0 + maj;

        h = g; g = f; f = e; e = d + temp1;
        d = c; c = b; b = a; a = temp1 + temp2;
    }

    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    state[4] += e; state[5] += f; state[6] += g; state[7] += h;
}

void wifi_sha256(const uint8_t* data, uint32_t len, uint8_t out[32])
{
    uint32_t state[8] = {
        0x6A09E667U, 0xBB67AE85U, 0x3C6EF372U, 0xA54FF53AU,
        0x510E527FU, 0x9B05688CU, 0x1F83D9ABU, 0x5BE0CD19U
    };

    uint8_t block[64];
    uint32_t off = 0;
    while (off + 64U <= len)
    {
        sha256_transform(state, data + off);
        off += 64U;
    }

    uint32_t rem = len - off;
    memset(block, 0, sizeof(block));
    if (rem > 0)
        memcpy(block, data + off, rem);
    block[rem] = 0x80U;

    if (rem >= 56U)
    {
        sha256_transform(state, block);
        memset(block, 0, sizeof(block));
    }

    uint64_t bits = (uint64_t)len * 8ULL;
    for (uint32_t i = 0; i < 8U; i++)
        block[63U - i] = (uint8_t)(bits >> (i * 8U));
    sha256_transform(state, block);

    for (uint32_t i = 0; i < 8U; i++)
    {
        out[i * 4U]      = (uint8_t)(state[i] >> 24);
        out[i * 4U + 1U] = (uint8_t)(state[i] >> 16);
        out[i * 4U + 2U] = (uint8_t)(state[i] >> 8);
        out[i * 4U + 3U] = (uint8_t)(state[i]);
    }
}

void wifi_hmac_sha256(const uint8_t* key, uint32_t key_len,
                      const uint8_t* data, uint32_t data_len, uint8_t out[32])
{
    uint8_t kbuf[64];
    memset(kbuf, 0, sizeof(kbuf));
    if (key_len > 64U)
        wifi_sha256(key, key_len, kbuf);
    else if (key_len > 0)
        memcpy(kbuf, key, key_len);

    uint8_t ipad[64], opad[64];
    for (uint32_t i = 0; i < 64U; i++)
    {
        ipad[i] = kbuf[i] ^ 0x36U;
        opad[i] = kbuf[i] ^ 0x5CU;
    }

    /* Inner hash: SHA256(ipad || data) */
    uint8_t inner_in[64 + 320];
    if (data_len > 320U)
        data_len = 320U;
    memcpy(inner_in, ipad, 64U);
    if (data_len > 0)
        memcpy(inner_in + 64U, data, data_len);

    uint8_t inner_hash[32];
    wifi_sha256(inner_in, 64U + data_len, inner_hash);

    /* Outer hash: SHA256(opad || inner_hash) */
    uint8_t outer_in[96];
    memcpy(outer_in, opad, 64U);
    memcpy(outer_in + 64U, inner_hash, 32U);
    wifi_sha256(outer_in, 96U, out);
}

/* ==================== NIST P-256 (secp256r1) Aritmetik ==================== */

static const sae_u256_t p256_p = {{
    0xFFFFFFFFU, 0xFFFFFFFFU, 0xFFFFFFFFU, 0x00000000U,
    0x00000000U, 0x00000000U, 0x00000001U, 0xFFFFFFFFU
}};

static const sae_u256_t p256_n = {{
    0xFC632551U, 0xF3B9CAC2U, 0xA7179E84U, 0xBCE6FAADU,
    0xFFFFFFFFU, 0xFFFFFFFFU, 0x00000000U, 0xFFFFFFFFU
}};

static const sae_u256_t p256_b = {{
    0x27D2604BU, 0x3BCE3C3EU, 0xCC53B0F6U, 0x651D06B0U,
    0x769886BCU, 0xB3EBBD55U, 0xAA3A93E7U, 0x5AC635D8U
}};

static int u256_is_zero(const sae_u256_t* a)
{
    uint32_t acc = 0;
    for (int i = 0; i < 8; i++) acc |= a->w[i];
    return acc == 0;
}

static int u256_cmp(const sae_u256_t* a, const sae_u256_t* b)
{
    for (int i = 7; i >= 0; i--)
    {
        if (a->w[i] != b->w[i])
            return (a->w[i] > b->w[i]) ? 1 : -1;
    }
    return 0;
}

static void u256_from_be(sae_u256_t* out, const uint8_t in[32])
{
    for (int i = 0; i < 8; i++)
    {
        int bi = (7 - i) * 4;
        out->w[i] = ((uint32_t)in[bi] << 24) |
                    ((uint32_t)in[bi + 1] << 16) |
                    ((uint32_t)in[bi + 2] << 8) |
                    ((uint32_t)in[bi + 3]);
    }
}

static void u256_to_be(const sae_u256_t* in, uint8_t out[32])
{
    for (int i = 0; i < 8; i++)
    {
        int bi = (7 - i) * 4;
        out[bi]     = (uint8_t)(in->w[i] >> 24);
        out[bi + 1] = (uint8_t)(in->w[i] >> 16);
        out[bi + 2] = (uint8_t)(in->w[i] >> 8);
        out[bi + 3] = (uint8_t)(in->w[i]);
    }
}

static uint32_t u256_add_raw(sae_u256_t* r, const sae_u256_t* a, const sae_u256_t* b)
{
    uint64_t c = 0;
    for (int i = 0; i < 8; i++)
    {
        uint64_t s = (uint64_t)a->w[i] + (uint64_t)b->w[i] + c;
        r->w[i] = (uint32_t)s;
        c = s >> 32;
    }
    return (uint32_t)c;
}

static uint32_t u256_sub_raw(sae_u256_t* r, const sae_u256_t* a, const sae_u256_t* b)
{
    int64_t borrow = 0;
    for (int i = 0; i < 8; i++)
    {
        int64_t d = (int64_t)a->w[i] - (int64_t)b->w[i] - borrow;
        if (d < 0) { d += 0x100000000LL; borrow = 1; }
        else { borrow = 0; }
        r->w[i] = (uint32_t)d;
    }
    return (uint32_t)borrow;
}

static void u256_mod_add(sae_u256_t* r, const sae_u256_t* a, const sae_u256_t* b, const sae_u256_t* mod)
{
    sae_u256_t tmp;
    uint32_t c = u256_add_raw(&tmp, a, b);
    if (c || u256_cmp(&tmp, mod) >= 0)
        (void)u256_sub_raw(&tmp, &tmp, mod);
    *r = tmp;
}

static void u256_mod_sub(sae_u256_t* r, const sae_u256_t* a, const sae_u256_t* b, const sae_u256_t* mod)
{
    sae_u256_t tmp;
    if (u256_sub_raw(&tmp, a, b))
        (void)u256_add_raw(&tmp, &tmp, mod);
    *r = tmp;
}

/* Genel amacli bit-tabanli moduler carpma: (a * b) mod mod */
static void u256_mod_mul(sae_u256_t* r, const sae_u256_t* a, const sae_u256_t* b, const sae_u256_t* mod)
{
    sae_u256_t res;
    sae_u256_t add = *a;
    memset(&res, 0, sizeof(res));

    for (int i = 0; i < 8; i++)
    {
        uint32_t word = b->w[i];
        for (int bit = 0; bit < 32; bit++)
        {
            if (word & 1U)
                u256_mod_add(&res, &res, &add, mod);
            u256_mod_add(&add, &add, &add, mod);
            word >>= 1;
        }
    }
    *r = res;
}

static void u256_mod_sqr(sae_u256_t* r, const sae_u256_t* a, const sae_u256_t* mod)
{
    u256_mod_mul(r, a, a, mod);
}

/* r = base^exp mod mod */
static void u256_mod_pow(sae_u256_t* r, const sae_u256_t* base, const sae_u256_t* exp, const sae_u256_t* mod)
{
    sae_u256_t res;
    sae_u256_t cur = *base;
    memset(&res, 0, sizeof(res));
    res.w[0] = 1U;

    for (int i = 0; i < 8; i++)
    {
        uint32_t word = exp->w[i];
        for (int bit = 0; bit < 32; bit++)
        {
            if (word & 1U)
                u256_mod_mul(&res, &res, &cur, mod);
            u256_mod_sqr(&cur, &cur, mod);
            word >>= 1;
        }
    }
    *r = res;
}

/* Fermat ters alma: a^(mod - 2) mod mod (mod asal) */
static void u256_mod_inv(sae_u256_t* r, const sae_u256_t* a, const sae_u256_t* mod)
{
    sae_u256_t two = {{ 2U, 0, 0, 0, 0, 0, 0, 0 }};
    sae_u256_t exp;
    (void)u256_sub_raw(&exp, mod, &two);
    u256_mod_pow(r, a, &exp, mod);
}

static void ecc_point_neg(sae_point_t* r, const sae_point_t* p)
{
    *r = *p;
    if (!r->infinity && !u256_is_zero(&r->y))
        (void)u256_sub_raw(&r->y, &p256_p, &r->y);
}

static void ecc_point_double(sae_point_t* r, const sae_point_t* p)
{
    if (p->infinity || u256_is_zero(&p->y))
    {
        memset(r, 0, sizeof(*r));
        r->infinity = 1;
        return;
    }

    sae_u256_t three = {{ 3U, 0, 0, 0, 0, 0, 0, 0 }};
    sae_u256_t t1, t2, lambda, x3, y3;

    /* lambda = (3*x^2 - 3) / (2*y) mod p */
    u256_mod_sqr(&t1, &p->x, &p256_p);
    u256_mod_add(&t2, &t1, &t1, &p256_p);
    u256_mod_add(&t1, &t2, &t1, &p256_p);
    u256_mod_sub(&t1, &t1, &three, &p256_p);

    u256_mod_add(&t2, &p->y, &p->y, &p256_p);
    u256_mod_inv(&t2, &t2, &p256_p);
    u256_mod_mul(&lambda, &t1, &t2, &p256_p);

    /* x3 = lambda^2 - 2*x */
    u256_mod_sqr(&x3, &lambda, &p256_p);
    u256_mod_sub(&x3, &x3, &p->x, &p256_p);
    u256_mod_sub(&x3, &x3, &p->x, &p256_p);

    /* y3 = lambda*(x - x3) - y */
    u256_mod_sub(&t1, &p->x, &x3, &p256_p);
    u256_mod_mul(&y3, &lambda, &t1, &p256_p);
    u256_mod_sub(&y3, &y3, &p->y, &p256_p);

    r->x = x3;
    r->y = y3;
    r->infinity = 0;
}

static void ecc_point_add(sae_point_t* r, const sae_point_t* a, const sae_point_t* b)
{
    if (a->infinity) { *r = *b; return; }
    if (b->infinity) { *r = *a; return; }

    if (u256_cmp(&a->x, &b->x) == 0)
    {
        if (u256_cmp(&a->y, &b->y) == 0)
            ecc_point_double(r, a);
        else
        {
            memset(r, 0, sizeof(*r));
            r->infinity = 1;
        }
        return;
    }

    sae_u256_t num, den, lambda, x3, y3, t;
    u256_mod_sub(&num, &b->y, &a->y, &p256_p);
    u256_mod_sub(&den, &b->x, &a->x, &p256_p);
    u256_mod_inv(&den, &den, &p256_p);
    u256_mod_mul(&lambda, &num, &den, &p256_p);

    u256_mod_sqr(&x3, &lambda, &p256_p);
    u256_mod_sub(&x3, &x3, &a->x, &p256_p);
    u256_mod_sub(&x3, &x3, &b->x, &p256_p);

    u256_mod_sub(&t, &a->x, &x3, &p256_p);
    u256_mod_mul(&y3, &lambda, &t, &p256_p);
    u256_mod_sub(&y3, &y3, &a->y, &p256_p);

    r->x = x3;
    r->y = y3;
    r->infinity = 0;
}

static void ecc_scalar_mul(sae_point_t* r, const sae_u256_t* k, const sae_point_t* p)
{
    sae_point_t res;
    sae_point_t cur = *p;
    memset(&res, 0, sizeof(res));
    res.infinity = 1;

    for (int i = 0; i < 8; i++)
    {
        uint32_t word = k->w[i];
        for (int bit = 0; bit < 32; bit++)
        {
            if (word & 1U)
                ecc_point_add(&res, &res, &cur);
            ecc_point_double(&cur, &cur);
            word >>= 1;
        }
    }
    *r = res;
}

/* ==================== SAE PWE, Commit & Confirm ==================== */

static void sae_gen_rand_scalar(sae_u256_t* out)
{
    uint8_t buf[32];
    uint64_t seed = scheduler_get_ticks() ^ ((uint64_t)scheduler_get_context_switches() << 20) ^ 0x9E3779B97F4A7C15ULL;
    for (int i = 0; i < 32; i++)
    {
        seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
        buf[i] = (uint8_t)((seed >> 32) ^ (uint64_t)(i * 0x3DU));
    }
    u256_from_be(out, buf);
    while (u256_is_zero(out) || u256_cmp(out, &p256_n) >= 0)
    {
        if (u256_cmp(out, &p256_n) >= 0)
            (void)u256_sub_raw(out, out, &p256_n);
        if (u256_is_zero(out))
            out->w[0] = 1U;
    }
}

/* P-256 icin p == 3 (mod 4) oldugundan sqrt(a) = a^((p + 1) / 4) mod p */
static int sae_p256_sqrt(sae_u256_t* r, const sae_u256_t* a)
{
    static const sae_u256_t exp = {{
        0x00000000U, 0x00000000U, 0x00000000U, 0x40000000U,
        0x00000000U, 0x00000000U, 0x40000000U, 0x3FFFFFFFU
    }};
    sae_u256_t root, sq;
    u256_mod_pow(&root, a, &exp, &p256_p);
    u256_mod_sqr(&sq, &root, &p256_p);
    if (u256_cmp(&sq, a) != 0)
        return 0;
    *r = root;
    return 1;
}

static int sae_derive_pwe(const char* passphrase,
                          const uint8_t own_mac[NET_MAC_LEN],
                          const uint8_t peer_mac[NET_MAC_LEN],
                          sae_point_t* out_pwe)
{
    /* mac_max || mac_min */
    uint8_t base_key[12];
    if (memcmp(own_mac, peer_mac, NET_MAC_LEN) >= 0)
    {
        memcpy(base_key, own_mac, NET_MAC_LEN);
        memcpy(base_key + 6, peer_mac, NET_MAC_LEN);
    }
    else
    {
        memcpy(base_key, peer_mac, NET_MAC_LEN);
        memcpy(base_key + 6, own_mac, NET_MAC_LEN);
    }

    size_t plen = strlen(passphrase);
    if (plen > 64U) plen = 64U;
    uint8_t seed_in[65];
    memcpy(seed_in, passphrase, plen);

    sae_u256_t three = {{ 3U, 0, 0, 0, 0, 0, 0, 0 }};
    for (uint8_t counter = 1U; counter <= 40U; counter++)
    {
        seed_in[plen] = counter;
        uint8_t pwd_seed[32];
        wifi_hmac_sha256(base_key, 12U, seed_in, (uint32_t)(plen + 1U), pwd_seed);

        sae_u256_t x;
        u256_from_be(&x, pwd_seed);
        if (u256_cmp(&x, &p256_p) >= 0)
            continue;

        /* rhs = x^3 - 3x + b mod p */
        sae_u256_t x2, x3, t3, rhs, y;
        u256_mod_sqr(&x2, &x, &p256_p);
        u256_mod_mul(&x3, &x2, &x, &p256_p);
        u256_mod_mul(&t3, &three, &x, &p256_p);
        u256_mod_sub(&rhs, &x3, &t3, &p256_p);
        u256_mod_add(&rhs, &rhs, &p256_b, &p256_p);

        if (sae_p256_sqrt(&y, &rhs))
        {
            out_pwe->x = x;
            out_pwe->y = y;
            out_pwe->infinity = 0;
            return GOROS_OK;
        }
    }
    return GOROS_ERR_IO;
}

static int sae_const_time_eq(const uint8_t* a, const uint8_t* b, uint32_t len)
{
    uint8_t diff = 0;
    for (uint32_t i = 0; i < len; i++)
        diff |= (uint8_t)(a[i] ^ b[i]);
    return diff == 0;
}

static void sae_calc_confirm(const uint8_t kck[WIFI_SAE_KCK_LEN],
                             uint16_t send_confirm,
                             const sae_u256_t* s1, const sae_point_t* e1,
                             const sae_u256_t* s2, const sae_point_t* e2,
                             uint8_t out_confirm[WIFI_SAE_CONFIRM_LEN])
{
    uint8_t buf[2 + 32 + 64 + 32 + 64];
    buf[0] = (uint8_t)(send_confirm & 0xFFU);
    buf[1] = (uint8_t)(send_confirm >> 8);
    u256_to_be(s1, buf + 2);
    u256_to_be(&e1->x, buf + 34);
    u256_to_be(&e1->y, buf + 66);
    u256_to_be(s2, buf + 98);
    u256_to_be(&e2->x, buf + 130);
    u256_to_be(&e2->y, buf + 162);

    wifi_hmac_sha256(kck, WIFI_SAE_KCK_LEN, buf, (uint32_t)sizeof(buf), out_confirm);
}

void wifi_sae_reset(wifi_sae_ctx_t* ctx)
{
    if (ctx == NULL) return;
    memset(ctx, 0, sizeof(*ctx));
    ctx->group = WIFI_SAE_GROUP_P256;
    ctx->state = SAE_STATE_IDLE;
}

int wifi_sae_init(wifi_sae_ctx_t* ctx, const char* passphrase,
                  const uint8_t own_mac[NET_MAC_LEN],
                  const uint8_t peer_mac[NET_MAC_LEN])
{
    if (ctx == NULL || passphrase == NULL || own_mac == NULL || peer_mac == NULL)
        return GOROS_ERR_INVALID;
    if (passphrase[0] == '\0')
        return GOROS_ERR_INVALID;

    wifi_sae_reset(ctx);
    memcpy(ctx->own_mac, own_mac, NET_MAC_LEN);
    memcpy(ctx->peer_mac, peer_mac, NET_MAC_LEN);

    int rc = sae_derive_pwe(passphrase, own_mac, peer_mac, &ctx->pwe);
    if (rc != GOROS_OK)
    {
        ctx->state = SAE_STATE_FAILED;
        return rc;
    }

    sae_gen_rand_scalar(&ctx->rand_val);
    sae_gen_rand_scalar(&ctx->mask_val);

    /* own_scalar = (rand + mask) mod n */
    u256_mod_add(&ctx->own_scalar, &ctx->rand_val, &ctx->mask_val, &p256_n);

    /* own_element = -(mask * PWE) */
    sae_point_t tmp;
    ecc_scalar_mul(&tmp, &ctx->mask_val, &ctx->pwe);
    ecc_point_neg(&ctx->own_element, &tmp);

    return GOROS_OK;
}

int wifi_sae_build_commit(wifi_sae_ctx_t* ctx, uint8_t* out_body, uint32_t max_len, uint32_t* out_len)
{
    /* Auth alg (2) + seq (2) + status (2) + group (2) + scalar (32) + element (64) = 104 bayt */
    const uint32_t needed = 104U;
    if (ctx == NULL || out_body == NULL || max_len < needed)
        return GOROS_ERR_INVALID;

    out_body[0] = (uint8_t)(WIFI_AUTH_ALG_SAE & 0xFFU);
    out_body[1] = 0U;
    out_body[2] = 1U; out_body[3] = 0U; /* seq = 1 (Commit) */
    out_body[4] = 0U; out_body[5] = 0U; /* status = 0 (SUCCESS) */
    out_body[6] = (uint8_t)(WIFI_SAE_GROUP_P256 & 0xFFU);
    out_body[7] = 0U;

    u256_to_be(&ctx->own_scalar, out_body + 8);
    u256_to_be(&ctx->own_element.x, out_body + 40);
    u256_to_be(&ctx->own_element.y, out_body + 72);

    ctx->state = SAE_STATE_COMMIT_SENT;
    if (out_len != NULL) *out_len = needed;
    return GOROS_OK;
}

int wifi_sae_process_commit(wifi_sae_ctx_t* ctx, const uint8_t* body, uint32_t body_len,
                            uint8_t* out_confirm_body, uint32_t max_len, uint32_t* out_len)
{
    if (ctx == NULL || body == NULL || body_len < 104U || out_confirm_body == NULL || max_len < 40U)
        return GOROS_ERR_INVALID;

    uint16_t group = (uint16_t)body[6] | ((uint16_t)body[7] << 8);
    if (group != WIFI_SAE_GROUP_P256)
    {
        ctx->state = SAE_STATE_FAILED;
        return GOROS_ERR_UNSUPPORTED;
    }

    u256_from_be(&ctx->peer_scalar, body + 8);
    u256_from_be(&ctx->peer_element.x, body + 40);
    u256_from_be(&ctx->peer_element.y, body + 72);
    ctx->peer_element.infinity = 0;

    if (u256_is_zero(&ctx->peer_scalar) || u256_cmp(&ctx->peer_scalar, &p256_n) >= 0)
    {
        ctx->state = SAE_STATE_FAILED;
        return GOROS_ERR_PERM;
    }

    /* K = rand * (peer_scalar * PWE + peer_element) */
    sae_point_t sp, sum, kpt;
    ecc_scalar_mul(&sp, &ctx->peer_scalar, &ctx->pwe);
    ecc_point_add(&sum, &sp, &ctx->peer_element);
    ecc_scalar_mul(&kpt, &ctx->rand_val, &sum);
    if (kpt.infinity)
    {
        ctx->state = SAE_STATE_FAILED;
        return GOROS_ERR_PERM;
    }

    /* keyseed = HMAC-SHA256(0^32, K.x) */
    uint8_t zero_key[32];
    uint8_t kx_be[32];
    uint8_t keyseed[32];
    memset(zero_key, 0, sizeof(zero_key));
    u256_to_be(&kpt.x, kx_be);
    wifi_hmac_sha256(zero_key, 32U, kx_be, 32U, keyseed);

    /* ctx = (own_scalar + peer_scalar) mod n */
    sae_u256_t scalar_sum;
    uint8_t ssum_be[32];
    u256_mod_add(&scalar_sum, &ctx->own_scalar, &ctx->peer_scalar, &p256_n);
    u256_to_be(&scalar_sum, ssum_be);

    /* KCK ve PMK turetimi */
    static const char label[] = "SAE KCK and PMK";
    uint8_t kdf_in[15 + 32];
    memcpy(kdf_in, label, 15U);
    memcpy(kdf_in + 15U, ssum_be, 32U);
    wifi_hmac_sha256(keyseed, 32U, kdf_in, (uint32_t)sizeof(kdf_in), ctx->kck);

    uint8_t pmk_in[15 + 32 + 1];
    memcpy(pmk_in, kdf_in, sizeof(kdf_in));
    pmk_in[sizeof(kdf_in)] = 0x02U;
    wifi_hmac_sha256(keyseed, 32U, pmk_in, (uint32_t)sizeof(pmk_in), ctx->pmk);

    /* Confirm cercevesi (alg=3, seq=2, status=0, send_confirm=1, confirm=32B) */
    ctx->send_confirm = 1U;
    out_confirm_body[0] = (uint8_t)(WIFI_AUTH_ALG_SAE & 0xFFU);
    out_confirm_body[1] = 0U;
    out_confirm_body[2] = 2U; out_confirm_body[3] = 0U; /* seq = 2 (Confirm) */
    out_confirm_body[4] = 0U; out_confirm_body[5] = 0U; /* status = 0 */
    out_confirm_body[6] = (uint8_t)(ctx->send_confirm & 0xFFU);
    out_confirm_body[7] = (uint8_t)(ctx->send_confirm >> 8);

    sae_calc_confirm(ctx->kck, ctx->send_confirm,
                     &ctx->own_scalar, &ctx->own_element,
                     &ctx->peer_scalar, &ctx->peer_element,
                     out_confirm_body + 8);

    ctx->state = SAE_STATE_CONFIRM_SENT;
    if (out_len != NULL) *out_len = 40U;
    return GOROS_OK;
}

int wifi_sae_process_confirm(wifi_sae_ctx_t* ctx, const uint8_t* body, uint32_t body_len)
{
    if (ctx == NULL || body == NULL || body_len < 40U)
        return GOROS_ERR_INVALID;

    uint16_t peer_sc = (uint16_t)body[6] | ((uint16_t)body[7] << 8);
    uint8_t expected[WIFI_SAE_CONFIRM_LEN];
    sae_calc_confirm(ctx->kck, peer_sc,
                     &ctx->peer_scalar, &ctx->peer_element,
                     &ctx->own_scalar, &ctx->own_element,
                     expected);

    if (!sae_const_time_eq(expected, body + 8, WIFI_SAE_CONFIRM_LEN))
    {
        ctx->state = SAE_STATE_FAILED;
        return GOROS_ERR_PERM;
    }

    ctx->state = SAE_STATE_ACCEPTED;
    return GOROS_OK;
}
