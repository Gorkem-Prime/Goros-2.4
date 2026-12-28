#include "kernel.h"
#include "wifi_wpa.h"

/* GOROS 2.4 - Standalone IEEE 802.11i WPA2-PSK 4-Way Handshake Motoru */

static uint32_t wpa_rotl32(uint32_t x, uint32_t n)
{
    return (x << n) | (x >> (32U - n));
}

static uint32_t wpa_load_be32(const uint8_t* p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

static void wpa_store_be32(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)(v & 0xFFU);
}

static int wpa_const_time_eq(const uint8_t* a, const uint8_t* b, uint32_t len)
{
    uint8_t diff = 0;
    for (uint32_t i = 0; i < len; i++)
        diff |= (uint8_t)(a[i] ^ b[i]);
    return diff == 0;
}

/* ==================== FIPS 180-4 SHA-1 ==================== */

typedef struct
{
    uint32_t h[5];
    uint64_t total_bits;
    uint8_t  buf[64];
    uint32_t buf_len;
} wpa_sha1_ctx_t;

static void wpa_sha1_compress(wpa_sha1_ctx_t* ctx, const uint8_t block[64])
{
    uint32_t w[80];
    for (int i = 0; i < 16; i++)
        w[i] = wpa_load_be32(block + i * 4);
    for (int i = 16; i < 80; i++)
        w[i] = wpa_rotl32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);

    uint32_t a = ctx->h[0];
    uint32_t b = ctx->h[1];
    uint32_t c = ctx->h[2];
    uint32_t d = ctx->h[3];
    uint32_t e = ctx->h[4];

    for (int i = 0; i < 80; i++)
    {
        uint32_t f, k;
        if (i < 20)      { f = (b & c) | ((~b) & d); k = 0x5A827999U; }
        else if (i < 40) { f = b ^ c ^ d;            k = 0x6ED9EBA1U; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCU; }
        else             { f = b ^ c ^ d;            k = 0xCA62C1D6U; }

        uint32_t t = wpa_rotl32(a, 5) + f + e + k + w[i];
        e = d; d = c; c = wpa_rotl32(b, 30); b = a; a = t;
    }

    ctx->h[0] += a; ctx->h[1] += b; ctx->h[2] += c;
    ctx->h[3] += d; ctx->h[4] += e;
}

static void wpa_sha1_init(wpa_sha1_ctx_t* ctx)
{
    ctx->h[0] = 0x67452301U;
    ctx->h[1] = 0xEFCDAB89U;
    ctx->h[2] = 0x98BADCFEU;
    ctx->h[3] = 0x10325476U;
    ctx->h[4] = 0xC3D2E1F0U;
    ctx->total_bits = 0;
    ctx->buf_len = 0;
}

static void wpa_sha1_update(wpa_sha1_ctx_t* ctx, const uint8_t* data, uint32_t len)
{
    ctx->total_bits += (uint64_t)len * 8ULL;
    while (len > 0)
    {
        uint32_t take = 64U - ctx->buf_len;
        if (take > len) take = len;
        memcpy(ctx->buf + ctx->buf_len, data, take);
        ctx->buf_len += take;
        data += take;
        len -= take;
        if (ctx->buf_len == 64U)
        {
            wpa_sha1_compress(ctx, ctx->buf);
            ctx->buf_len = 0;
        }
    }
}

static void wpa_sha1_final(wpa_sha1_ctx_t* ctx, uint8_t out[20])
{
    uint64_t bits = ctx->total_bits;
    uint8_t pad = 0x80U;
    wpa_sha1_update(ctx, &pad, 1);
    pad = 0x00U;
    while (ctx->buf_len != 56U)
        wpa_sha1_update(ctx, &pad, 1);

    uint8_t len_be[8];
    wpa_store_be32(len_be, (uint32_t)(bits >> 32));
    wpa_store_be32(len_be + 4, (uint32_t)(bits & 0xFFFFFFFFU));
    wpa_sha1_update(ctx, len_be, 8);

    for (int i = 0; i < 5; i++)
        wpa_store_be32(out + i * 4, ctx->h[i]);
}

void wpa_sha1(const uint8_t* data, uint32_t len, uint8_t out[20])
{
    wpa_sha1_ctx_t ctx;
    wpa_sha1_init(&ctx);
    wpa_sha1_update(&ctx, data, len);
    wpa_sha1_final(&ctx, out);
}

/* ==================== RFC 2104 HMAC-SHA1 ==================== */

void wpa_hmac_sha1(const uint8_t* key, uint32_t key_len,
                   const uint8_t* data, uint32_t data_len, uint8_t out[20])
{
    uint8_t k_pad[64];
    memset(k_pad, 0, sizeof(k_pad));
    if (key_len > 64U)
        wpa_sha1(key, key_len, k_pad);
    else if (key != NULL && key_len > 0)
        memcpy(k_pad, key, key_len);

    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; i++)
    {
        ipad[i] = (uint8_t)(k_pad[i] ^ 0x36U);
        opad[i] = (uint8_t)(k_pad[i] ^ 0x5CU);
    }

    uint8_t inner[20];
    wpa_sha1_ctx_t ctx;
    wpa_sha1_init(&ctx);
    wpa_sha1_update(&ctx, ipad, 64);
    if (data != NULL && data_len > 0)
        wpa_sha1_update(&ctx, data, data_len);
    wpa_sha1_final(&ctx, inner);

    wpa_sha1_init(&ctx);
    wpa_sha1_update(&ctx, opad, 64);
    wpa_sha1_update(&ctx, inner, 20);
    wpa_sha1_final(&ctx, out);
}

/* ==================== PBKDF2-HMAC-SHA1 (IEEE 802.11i PMK) ==================== */

static void wpa_pbkdf2_block(const uint8_t* pass, uint32_t pass_len,
                             const uint8_t* salt, uint32_t salt_len,
                             uint32_t iter, uint32_t block_idx, uint8_t out[20])
{
    uint8_t salt_ext[40];
    if (salt_len > 32U) salt_len = 32U;
    memcpy(salt_ext, salt, salt_len);
    wpa_store_be32(salt_ext + salt_len, block_idx);

    uint8_t u[20], t[20];
    wpa_hmac_sha1(pass, pass_len, salt_ext, salt_len + 4U, u);
    memcpy(t, u, 20);

    for (uint32_t i = 1; i < iter; i++)
    {
        uint8_t u_next[20];
        wpa_hmac_sha1(pass, pass_len, u, 20, u_next);
        memcpy(u, u_next, 20);
        for (int j = 0; j < 20; j++)
            t[j] ^= u[j];
    }
    memcpy(out, t, 20);
}

void wpa_pbkdf2_sha1(const char* passphrase, const char* ssid,
                     uint32_t iterations, uint8_t out[WPA_PMK_LEN])
{
    uint32_t pass_len = (passphrase != NULL) ? (uint32_t)strlen(passphrase) : 0;
    uint32_t ssid_len = (ssid != NULL) ? (uint32_t)strlen(ssid) : 0;
    if (iterations == 0) iterations = WPA_PBKDF2_ITER;

    uint8_t b1[20], b2[20];
    wpa_pbkdf2_block((const uint8_t*)passphrase, pass_len,
                     (const uint8_t*)ssid, ssid_len, iterations, 1U, b1);
    wpa_pbkdf2_block((const uint8_t*)passphrase, pass_len,
                     (const uint8_t*)ssid, ssid_len, iterations, 2U, b2);
    memcpy(out, b1, 20);
    memcpy(out + 20, b2, 12);
}

/* ==================== PRF-512 (PTK Turetimi) ==================== */

void wpa_derive_ptk(const uint8_t pmk[WPA_PMK_LEN],
                    const uint8_t aa[NET_MAC_LEN],
                    const uint8_t spa[NET_MAC_LEN],
                    const uint8_t anonce[WPA_NONCE_LEN],
                    const uint8_t snonce[WPA_NONCE_LEN],
                    uint8_t out_ptk[WPA_PTK_LEN])
{
    static const char label[] = "Pairwise key expansion";
    uint8_t data[23 + 76 + 1];
    uint32_t pos = 0;

    memcpy(data + pos, label, 23); pos += 23; /* '\0' dahil */

    /* min(AA, SPA) || max(AA, SPA) */
    if (memcmp(aa, spa, NET_MAC_LEN) < 0)
    {
        memcpy(data + pos, aa, NET_MAC_LEN);  pos += NET_MAC_LEN;
        memcpy(data + pos, spa, NET_MAC_LEN); pos += NET_MAC_LEN;
    }
    else
    {
        memcpy(data + pos, spa, NET_MAC_LEN); pos += NET_MAC_LEN;
        memcpy(data + pos, aa, NET_MAC_LEN);  pos += NET_MAC_LEN;
    }

    /* min(ANonce, SNonce) || max(ANonce, SNonce) */
    if (memcmp(anonce, snonce, WPA_NONCE_LEN) < 0)
    {
        memcpy(data + pos, anonce, WPA_NONCE_LEN); pos += WPA_NONCE_LEN;
        memcpy(data + pos, snonce, WPA_NONCE_LEN); pos += WPA_NONCE_LEN;
    }
    else
    {
        memcpy(data + pos, snonce, WPA_NONCE_LEN); pos += WPA_NONCE_LEN;
        memcpy(data + pos, anonce, WPA_NONCE_LEN); pos += WPA_NONCE_LEN;
    }

    uint8_t ptk_buf[80];
    for (uint8_t i = 0; i < 4; i++)
    {
        data[pos] = i;
        wpa_hmac_sha1(pmk, WPA_PMK_LEN, data, pos + 1U, ptk_buf + i * 20U);
    }
    memcpy(out_ptk, ptk_buf, WPA_PTK_LEN);
}

/* ==================== SNonce Uretici (Donanim Tick Tabanli) ==================== */

static void wpa_gen_snonce(uint8_t snonce[WPA_NONCE_LEN])
{
    uint64_t seed = scheduler_get_ticks() ^ ((uint64_t)scheduler_get_context_switches() << 24);
    for (uint32_t i = 0; i < WPA_NONCE_LEN; i++)
    {
        seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
        snonce[i] = (uint8_t)((seed >> 32) ^ (i * 0x5AU));
    }
}

/* ==================== 4-Way Handshake Durum Makinesi ==================== */

void wpa_ctx_reset(wpa_ctx_t* ctx)
{
    if (ctx == NULL) return;
    memset(ctx, 0, sizeof(*ctx));
    ctx->state = WPA_STATE_IDLE;
}

int wpa_ctx_init_pmk(wpa_ctx_t* ctx, const uint8_t pmk[WPA_PMK_LEN],
                     const uint8_t aa[NET_MAC_LEN], const uint8_t spa[NET_MAC_LEN],
                     int is_wpa3)
{
    if (ctx == NULL || pmk == NULL || aa == NULL || spa == NULL)
        return GOROS_ERR_INVALID;

    wpa_ctx_reset(ctx);
    memcpy(ctx->aa, aa, NET_MAC_LEN);
    memcpy(ctx->spa, spa, NET_MAC_LEN);
    memcpy(ctx->pmk, pmk, WPA_PMK_LEN);
    ctx->is_wpa3 = is_wpa3;
    wpa_gen_snonce(ctx->snonce);
    ctx->state = WPA_STATE_WAIT_M1;
    return GOROS_OK;
}

int wpa_ctx_init_psk(wpa_ctx_t* ctx, const char* ssid, const char* passphrase,
                     const uint8_t aa[NET_MAC_LEN], const uint8_t spa[NET_MAC_LEN],
                     int is_wpa3)
{
    if (ctx == NULL || ssid == NULL || passphrase == NULL)
        return GOROS_ERR_INVALID;

    size_t plen = strlen(passphrase);
    if (plen < 8 || plen > 63)
        return GOROS_ERR_INVALID;

    uint8_t pmk[WPA_PMK_LEN];
    wpa_pbkdf2_sha1(passphrase, ssid, WPA_PBKDF2_ITER, pmk);
    return wpa_ctx_init_pmk(ctx, pmk, aa, spa, is_wpa3);
}

static void wpa_sign_eapol_mic(const uint8_t kck[WPA_KCK_LEN], uint8_t* frame, uint32_t total_len)
{
    wpa_eapol_key_t* key = (wpa_eapol_key_t*)(frame + sizeof(wpa_eapol_hdr_t));
    memset(key->mic, 0, WPA_MIC_LEN);
    uint8_t digest[20];
    wpa_hmac_sha1(kck, WPA_KCK_LEN, frame, total_len, digest);
    memcpy(key->mic, digest, WPA_MIC_LEN);
}

int wpa_process_eapol_key(wpa_ctx_t* ctx, const uint8_t* frame, uint32_t len,
                          wpa_eapol_tx_fn tx_cb)
{
    if (ctx == NULL || frame == NULL ||
        len < sizeof(wpa_eapol_hdr_t) + sizeof(wpa_eapol_key_t))
        return GOROS_ERR_INVALID;

    const wpa_eapol_key_t* key = (const wpa_eapol_key_t*)(frame + sizeof(wpa_eapol_hdr_t));
    uint16_t kinfo = net_ntohs(key->key_info);

    /* Message 1: Pairwise + ACK, MIC yok */
    if ((kinfo & EAPOL_KEY_INFO_PAIRWISE) &&
        (kinfo & EAPOL_KEY_INFO_ACK) &&
        !(kinfo & EAPOL_KEY_INFO_MIC) &&
        ctx->state == WPA_STATE_WAIT_M1)
    {
        memcpy(ctx->anonce, key->nonce, WPA_NONCE_LEN);
        memcpy(ctx->replay_cnt, key->replay_cnt, 8);
        wpa_derive_ptk(ctx->pmk, ctx->aa, ctx->spa, ctx->anonce, ctx->snonce, ctx->ptk);

        /* Message 2 olustur ve MIC imzala */
        uint8_t m2[sizeof(wpa_eapol_hdr_t) + sizeof(wpa_eapol_key_t) + 22U];
        memset(m2, 0, sizeof(m2));
        uint16_t body_len = (uint16_t)(sizeof(wpa_eapol_key_t) + 22U);

        wpa_eapol_hdr_t* eh = (wpa_eapol_hdr_t*)m2;
        eh->version = 2U; /* 802.1X-2004 */
        eh->type = 3U;    /* Key */
        eh->length = net_htons(body_len);

        wpa_eapol_key_t* ek = (wpa_eapol_key_t*)(m2 + sizeof(wpa_eapol_hdr_t));
        ek->desc_type = 2U; /* RSN */
        ek->key_info = net_htons(EAPOL_KEY_INFO_PAIRWISE | EAPOL_KEY_INFO_MIC | 2U);
        ek->key_len = net_htons(16U);
        memcpy(ek->replay_cnt, ctx->replay_cnt, 8);
        memcpy(ek->nonce, ctx->snonce, WPA_NONCE_LEN);
        ek->key_data_len = net_htons(22U);

        /* Minimal RSN IE (WPA2-PSK / AES-CCMP) */
        static const uint8_t rsn_ie[22] = {
            0x30, 0x14, 0x01, 0x00,
            0x00, 0x0F, 0xAC, 0x04,       /* Group: CCMP */
            0x01, 0x00, 0x00, 0x0F, 0xAC, 0x04, /* Pairwise: CCMP */
            0x01, 0x00, 0x00, 0x0F, 0xAC, 0x02, /* AKM: PSK */
            0x00, 0x00
        };
        memcpy(m2 + sizeof(wpa_eapol_hdr_t) + sizeof(wpa_eapol_key_t), rsn_ie, sizeof(rsn_ie));

        wpa_sign_eapol_mic(ctx->ptk, m2, (uint32_t)sizeof(m2));
        ctx->state = WPA_STATE_WAIT_M3;
        if (tx_cb != NULL)
            return tx_cb(ctx->aa, m2, (uint32_t)sizeof(m2));
        return GOROS_OK;
    }

    /* Message 3: Pairwise + ACK + MIC + Install */
    if ((kinfo & EAPOL_KEY_INFO_PAIRWISE) &&
        (kinfo & EAPOL_KEY_INFO_ACK) &&
        (kinfo & EAPOL_KEY_INFO_MIC) &&
        ctx->state == WPA_STATE_WAIT_M3)
    {
        /* MIC dogrulama */
        uint8_t check_buf[256];
        if (len > sizeof(check_buf))
            return GOROS_ERR_INVALID;
        memcpy(check_buf, frame, len);
        uint8_t rx_mic[WPA_MIC_LEN];
        memcpy(rx_mic, key->mic, WPA_MIC_LEN);

        wpa_eapol_key_t* ck = (wpa_eapol_key_t*)(check_buf + sizeof(wpa_eapol_hdr_t));
        memset(ck->mic, 0, WPA_MIC_LEN);
        uint8_t calc[20];
        wpa_hmac_sha1(ctx->ptk, WPA_KCK_LEN, check_buf, len, calc);

        if (!wpa_const_time_eq(rx_mic, calc, WPA_MIC_LEN))
        {
            ctx->state = WPA_STATE_FAILED;
            return GOROS_ERR_PERM; /* Yanlis parola / MIC uyusmazligi */
        }

        /* Message 4 olustur ve MIC imzala */
        uint8_t m4[sizeof(wpa_eapol_hdr_t) + sizeof(wpa_eapol_key_t)];
        memset(m4, 0, sizeof(m4));
        wpa_eapol_hdr_t* eh = (wpa_eapol_hdr_t*)m4;
        eh->version = 2U;
        eh->type = 3U;
        eh->length = net_htons((uint16_t)sizeof(wpa_eapol_key_t));

        wpa_eapol_key_t* ek = (wpa_eapol_key_t*)(m4 + sizeof(wpa_eapol_hdr_t));
        ek->desc_type = 2U;
        ek->key_info = net_htons(EAPOL_KEY_INFO_PAIRWISE | EAPOL_KEY_INFO_MIC |
                                 EAPOL_KEY_INFO_SECURE | 2U);
        memcpy(ek->replay_cnt, key->replay_cnt, 8);

        wpa_sign_eapol_mic(ctx->ptk, m4, (uint32_t)sizeof(m4));
        ctx->state = WPA_STATE_COMPLETED;
        if (tx_cb != NULL)
            return tx_cb(ctx->aa, m4, (uint32_t)sizeof(m4));
        return GOROS_OK;
    }

    return GOROS_OK;
}
