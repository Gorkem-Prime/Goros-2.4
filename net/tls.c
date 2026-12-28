#include "kernel.h"
#include "net.h"
#include "tls.h"

/* GOROS 2.4 - TLS 1.3 Client (RFC 8446)
 * Cipher suites:
 *   - TLS_CHACHA20_POLY1305_SHA256 (0x1303)
 *   - TLS_AES_128_GCM_SHA256       (0x1301)
 * Key exchange: X25519 (0x001D)
 * Extensions: SNI, supported_versions, supported_groups, signature_algorithms,
 *             key_share, ALPN (http/1.1), psk_key_exchange_modes.
 * Full RFC 8446 record sizes (up to 16656 bytes), CCS skipping, EOF detection,
 * and HTTP/1.1 Content-Length / Transfer-Encoding: chunked handling.
 *
 * Security note: X.509 certificate chain verification against a root CA
 * store is not yet implemented; this provides transport encryption only.
 */

#define TLS_REC_CHANGE_CIPHER 20U
#define TLS_REC_ALERT         21U
#define TLS_REC_HANDSHAKE     22U
#define TLS_REC_APPLICATION   23U

#define TLS_HS_CLIENT_HELLO   1U
#define TLS_HS_SERVER_HELLO   2U
#define TLS_HS_NEW_SESSION    4U
#define TLS_HS_ENCRYPTED_EXT  8U
#define TLS_HS_CERTIFICATE    11U
#define TLS_HS_CERT_VERIFY    15U
#define TLS_HS_FINISHED       20U

#define TLS_CIPHER_AES_128_GCM_SHA256       0x1301U
#define TLS_CIPHER_CHACHA20_POLY1305_SHA256 0x1303U
#define TLS_GROUP_X25519                    0x001DU
#define TLS_VERSION_13                      0x0304U

#define TLS_MAX_RECORD_BUF    18432U
#define TLS_HS_STREAM_BUF     32768U

/* RFC 8446 §4.1.3 HelloRetryRequest sentinel random */
static const uint8_t hrr_random[32] = {
    0xCF,0x21,0xAD,0x74,0xE5,0x9A,0x61,0x11,0xBE,0x1D,0x8C,0x02,0x1E,0x65,0xB8,0x91,
    0xC2,0xA2,0x11,0x16,0x7A,0xBB,0x8C,0x5E,0x07,0x9E,0x09,0xE2,0xC8,0xA8,0x33,0x9C
};

static char tls_last_error[160] = "";

const char* tls_get_last_error(void)
{
    return tls_last_error;
}

static void tls_set_error(const char* msg)
{
    if (msg == NULL) msg = "";
    strncpy(tls_last_error, msg, sizeof(tls_last_error) - 1U);
    tls_last_error[sizeof(tls_last_error) - 1U] = '\0';
}

static const char* tls_alert_name(uint8_t desc)
{
    switch (desc)
    {
        case 0:   return "close_notify";
        case 10:  return "unexpected_message";
        case 20:  return "bad_record_mac";
        case 40:  return "handshake_failure";
        case 42:  return "bad_certificate";
        case 46:  return "certificate_unknown";
        case 47:  return "illegal_parameter";
        case 48:  return "unknown_ca";
        case 50:  return "decode_error";
        case 51:  return "decrypt_error";
        case 70:  return "protocol_version";
        case 71:  return "insufficient_security";
        case 80:  return "internal_error";
        case 109: return "missing_extension";
        case 112: return "unrecognized_name";
        case 120: return "no_application_protocol";
        default:  return "bilinmeyen_alert";
    }
}

GOROS_INLINE void put16_be(uint8_t* p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)(v & 0xFFU);
}

GOROS_INLINE void put24_be(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)((v >> 16) & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)(v & 0xFFU);
}

GOROS_INLINE uint16_t get16_be(const uint8_t* p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

GOROS_INLINE uint32_t get24_be(const uint8_t* p)
{
    return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
}

static void tls_build_nonce(const uint8_t iv[12], uint64_t seq, uint8_t out[12])
{
    memcpy(out, iv, 12U);
    for (int i = 0; i < 8; i++)
        out[11 - i] ^= (uint8_t)((seq >> (i * 8)) & 0xFFU);
}

static int tls_aead_encrypt(uint16_t suite, const uint8_t key[32], const uint8_t nonce[12],
                            const uint8_t* aad, size_t aad_len,
                            const uint8_t* pt, size_t pt_len,
                            uint8_t* ct, uint8_t tag[16])
{
    if (suite == TLS_CIPHER_AES_128_GCM_SHA256)
        return tls_aes128_gcm_encrypt(key, nonce, aad, aad_len, pt, pt_len, ct, tag);
    return tls_chacha20_poly1305_encrypt(key, nonce, aad, aad_len, pt, pt_len, ct, tag);
}

static int tls_aead_decrypt(uint16_t suite, const uint8_t key[32], const uint8_t nonce[12],
                            const uint8_t* aad, size_t aad_len,
                            const uint8_t* ct, size_t ct_len,
                            const uint8_t tag[16], uint8_t* pt)
{
    if (suite == TLS_CIPHER_AES_128_GCM_SHA256)
        return tls_aes128_gcm_decrypt(key, nonce, aad, aad_len, ct, ct_len, tag, pt);
    return tls_chacha20_poly1305_decrypt(key, nonce, aad, aad_len, ct, ct_len, tag, pt);
}

static int tls_recv_exact(int sock, uint8_t* buf, size_t need, uint32_t timeout_ms)
{
    size_t got = 0;
    uint64_t start = scheduler_get_ticks();
    while (got < need)
    {
        if ((scheduler_get_ticks() - start) >= timeout_ms)
            return -1;
        int n = tcpip_tcp_recv(sock, buf + got, (uint32_t)(need - got), 1000U);
        if (n < 0) return -1;
        if (n == 0)
        {
            if (tcpip_tcp_is_eof(sock))
                return 0; /* temiz EOF */
            continue;
        }
        got += (size_t)n;
    }
    return (int)got;
}

static int tls_send_all(int sock, const uint8_t* buf, size_t len)
{
    size_t sent = 0;
    while (sent < len)
    {
        uint32_t chunk = (uint32_t)(len - sent);
        if (chunk > 1024U) chunk = 1024U;
        int n = tcpip_tcp_send(sock, buf + sent, chunk);
        if (n <= 0) return -1;
        sent += (size_t)n;
    }
    return 0;
}

static int tls_send_record(int sock, uint8_t content_type, const uint8_t* payload, size_t len)
{
    uint8_t hdr[5];
    hdr[0] = content_type;
    hdr[1] = 0x03U;
    hdr[2] = 0x03U;
    put16_be(hdr + 3, (uint16_t)len);
    if (tls_send_all(sock, hdr, 5U) != 0) return -1;
    if (len > 0 && tls_send_all(sock, payload, len) != 0) return -1;
    return 0;
}

static int tls_send_encrypted(int sock, uint16_t suite, const uint8_t key[32], const uint8_t iv[12],
                              uint64_t* seq, uint8_t inner_type,
                              const uint8_t* pt, size_t pt_len)
{
    if (pt_len > 4096U) return -1;
    static uint8_t inner[4097];
    static uint8_t ct[4097];
    uint8_t tag[16];
    uint8_t nonce[12];
    uint8_t hdr[5];

    if (pt_len > 0) memcpy(inner, pt, pt_len);
    inner[pt_len] = inner_type;
    size_t inner_len = pt_len + 1U;
    size_t rec_len = inner_len + 16U;

    hdr[0] = TLS_REC_APPLICATION;
    hdr[1] = 0x03U;
    hdr[2] = 0x03U;
    put16_be(hdr + 3, (uint16_t)rec_len);

    tls_build_nonce(iv, (*seq)++, nonce);
    tls_aead_encrypt(suite, key, nonce, hdr, 5U, inner, inner_len, ct, tag);

    if (tls_send_all(sock, hdr, 5U) != 0) return -1;
    if (tls_send_all(sock, ct, inner_len) != 0) return -1;
    if (tls_send_all(sock, tag, 16U) != 0) return -1;
    return 0;
}

static int tls_recv_record(int sock, uint8_t* out_type, uint8_t* buf, size_t max_len,
                           size_t* out_len, uint32_t timeout_ms)
{
    uint8_t hdr[5];
    int hr = tls_recv_exact(sock, hdr, 5U, timeout_ms);
    if (hr != 5)
        return (hr == 0) ? -7 : -1;
    uint16_t rlen = get16_be(hdr + 3);
    if (rlen > max_len)
    {
        char ebuf[96];
        snprintf(ebuf, sizeof(ebuf), "TLS kayit cok buyuk (%u > %u)", (unsigned)rlen, (unsigned)max_len);
        tls_set_error(ebuf);
        return -2;
    }
    if (rlen > 0)
    {
        int br = tls_recv_exact(sock, buf, rlen, timeout_ms);
        if (br != (int)rlen)
            return -1;
    }
    *out_type = hdr[0];
    *out_len = rlen;
    return 0;
}

static int tls_recv_encrypted(int sock, uint16_t suite, const uint8_t key[32], const uint8_t iv[12],
                              uint64_t* seq, uint8_t* out_inner_type,
                              uint8_t* out_pt, size_t max_pt, size_t* out_len,
                              uint32_t timeout_ms)
{
    uint8_t hdr[5];
    static uint8_t ct_buf[TLS_MAX_RECORD_BUF];
    static uint8_t pt_buf[TLS_MAX_RECORD_BUF];
    for (;;)
    {
        int hr = tls_recv_exact(sock, hdr, 5U, timeout_ms);
        if (hr == 0) return -7; /* temiz EOF */
        if (hr != 5) return -1; /* timeout / IO */
        uint16_t rlen = get16_be(hdr + 3);
        if (rlen > sizeof(ct_buf))
        {
            char ebuf[96];
            snprintf(ebuf, sizeof(ebuf), "Sifreli TLS kaydi cok buyuk (%u bayt)", (unsigned)rlen);
            tls_set_error(ebuf);
            return -2;
        }
        if (rlen > 0)
        {
            int br = tls_recv_exact(sock, ct_buf, rlen, timeout_ms);
            if (br != (int)rlen)
                return -1;
        }
        if (hdr[0] == TLS_REC_CHANGE_CIPHER)
            continue; /* RFC 8446 middlebox compatibility CCS */
        if (hdr[0] == TLS_REC_ALERT)
        {
            uint8_t level = (rlen > 0) ? ct_buf[0] : 0;
            uint8_t desc = (rlen > 1) ? ct_buf[1] : 0;
            char ebuf[128];
            snprintf(ebuf, sizeof(ebuf), "Sunucu TLS Alert gonderdi: %s (seviye=%u, kod=%u)",
                     tls_alert_name(desc), (unsigned)level, (unsigned)desc);
            tls_set_error(ebuf);
            log_warn("tls: server alert level=%u desc=%u (%s)",
                     (unsigned)level, (unsigned)desc, tls_alert_name(desc));
            return -3;
        }
        if (hdr[0] != TLS_REC_APPLICATION || rlen < 17U)
        {
            char ebuf[96];
            snprintf(ebuf, sizeof(ebuf), "Beklenmeyen TLS kayit tipi=%u uzunluk=%u",
                     (unsigned)hdr[0], (unsigned)rlen);
            tls_set_error(ebuf);
            return -4;
        }

        size_t inner_len = (size_t)rlen - 16U;
        uint8_t nonce[12];
        tls_build_nonce(iv, (*seq)++, nonce);
        if (tls_aead_decrypt(suite, key, nonce, hdr, 5U,
                             ct_buf, inner_len,
                             ct_buf + inner_len, pt_buf) != 0)
        {
            char ebuf[96];
            snprintf(ebuf, sizeof(ebuf), "AEAD etiket dogrulamasi basarisiz (suite=0x%04x)", (unsigned)suite);
            tls_set_error(ebuf);
            log_error("tls: AEAD tag dogrulamasi basarisiz (suite=0x%04x)", (unsigned)suite);
            return -5;
        }
        /* Strip trailing zero padding per RFC 8446 §5.4 */
        size_t end = inner_len;
        while (end > 0 && pt_buf[end - 1] == 0) end--;
        if (end == 0) return -6;
        uint8_t itype = pt_buf[end - 1];
        size_t plen = end - 1U;
        if (plen > max_pt) plen = max_pt;
        if (plen > 0) memcpy(out_pt, pt_buf, plen);
        *out_inner_type = itype;
        *out_len = plen;
        return 0;
    }
}

static size_t build_client_hello(const char* host, const uint8_t client_pub[32],
                                 uint8_t* out, size_t max_out)
{
    uint8_t ext[384];
    size_t elen = 0;

    /* SNI (0x0000) */
    size_t hlen = strlen(host);
    if (hlen > 120U) hlen = 120U;
    put16_be(ext + elen, 0x0000U); elen += 2;
    put16_be(ext + elen, (uint16_t)(hlen + 5U)); elen += 2;
    put16_be(ext + elen, (uint16_t)(hlen + 3U)); elen += 2;
    ext[elen++] = 0x00U; /* host_name */
    put16_be(ext + elen, (uint16_t)hlen); elen += 2;
    memcpy(ext + elen, host, hlen); elen += hlen;

    /* supported_versions (0x002B): TLS 1.3 */
    put16_be(ext + elen, 0x002BU); elen += 2;
    put16_be(ext + elen, 3U); elen += 2;
    ext[elen++] = 2U;
    put16_be(ext + elen, TLS_VERSION_13); elen += 2;

    /* supported_groups (0x000A): X25519 */
    put16_be(ext + elen, 0x000AU); elen += 2;
    put16_be(ext + elen, 4U); elen += 2;
    put16_be(ext + elen, 2U); elen += 2;
    put16_be(ext + elen, TLS_GROUP_X25519); elen += 2;

    /* signature_algorithms (0x000D) */
    put16_be(ext + elen, 0x000DU); elen += 2;
    put16_be(ext + elen, 12U); elen += 2;
    put16_be(ext + elen, 10U); elen += 2;
    put16_be(ext + elen, 0x0403U); elen += 2; /* ecdsa_secp256r1_sha256 */
    put16_be(ext + elen, 0x0804U); elen += 2; /* rsa_pss_rsae_sha256 */
    put16_be(ext + elen, 0x0805U); elen += 2; /* rsa_pss_rsae_sha384 */
    put16_be(ext + elen, 0x0807U); elen += 2; /* ed25519 */
    put16_be(ext + elen, 0x0401U); elen += 2; /* rsa_pkcs1_sha256 */

    /* ALPN (0x0010): http/1.1 */
    put16_be(ext + elen, 0x0010U); elen += 2;
    put16_be(ext + elen, 11U); elen += 2;
    put16_be(ext + elen, 9U); elen += 2;
    ext[elen++] = 8U;
    memcpy(ext + elen, "http/1.1", 8U); elen += 8U;

    /* psk_key_exchange_modes (0x002D): psk_dhe_ke */
    put16_be(ext + elen, 0x002DU); elen += 2;
    put16_be(ext + elen, 2U); elen += 2;
    ext[elen++] = 1U;
    ext[elen++] = 1U;

    /* key_share (0x0033): X25519 */
    put16_be(ext + elen, 0x0033U); elen += 2;
    put16_be(ext + elen, 38U); elen += 2;
    put16_be(ext + elen, 36U); elen += 2;
    put16_be(ext + elen, TLS_GROUP_X25519); elen += 2;
    put16_be(ext + elen, 32U); elen += 2;
    memcpy(ext + elen, client_pub, 32U); elen += 32U;

    uint8_t body[512];
    size_t blen = 0;
    put16_be(body + blen, 0x0303U); blen += 2; /* legacy_version = TLS 1.2 */
    tls_random_bytes(body + blen, 32U); blen += 32U;
    body[blen++] = 32U; /* legacy_session_id len */
    tls_random_bytes(body + blen, 32U); blen += 32U;
    /* Two cipher suites: ChaCha20-Poly1305 (fast SW) + AES-128-GCM (universal) */
    put16_be(body + blen, 4U); blen += 2;
    put16_be(body + blen, TLS_CIPHER_CHACHA20_POLY1305_SHA256); blen += 2;
    put16_be(body + blen, TLS_CIPHER_AES_128_GCM_SHA256); blen += 2;
    body[blen++] = 1U; /* compression methods len */
    body[blen++] = 0U; /* null */
    put16_be(body + blen, (uint16_t)elen); blen += 2;
    memcpy(body + blen, ext, elen); blen += elen;

    if (blen + 4U > max_out) return 0;
    out[0] = TLS_HS_CLIENT_HELLO;
    put24_be(out + 1, (uint32_t)blen);
    memcpy(out + 4, body, blen);
    return blen + 4U;
}

static int parse_server_hello(const uint8_t* msg, size_t len,
                              uint16_t* out_suite, uint8_t server_pub[32])
{
    if (len < 39U || msg[0] != TLS_HS_SERVER_HELLO)
        return -1;
    if (memcmp(msg + 6, hrr_random, 32U) == 0)
    {
        tls_set_error("Sunucu HelloRetryRequest gonderdi (farkli anahtar grubu istendi).");
        return -4;
    }
    size_t pos = 4U + 2U + 32U; /* type+len + legacy_version + random */
    if (pos >= len) return -1;
    uint8_t sid_len = msg[pos++];
    pos += sid_len;
    if (pos + 5U > len) return -1;
    uint16_t suite = get16_be(msg + pos); pos += 2;
    pos += 1; /* legacy compression method */
    if (suite != TLS_CIPHER_CHACHA20_POLY1305_SHA256 &&
        suite != TLS_CIPHER_AES_128_GCM_SHA256)
    {
        char ebuf[96];
        snprintf(ebuf, sizeof(ebuf), "Desteklenmeyen sifre takimi: 0x%04x", (unsigned)suite);
        tls_set_error(ebuf);
        log_warn("tls: desteklenmeyen cipher suite: 0x%04x", suite);
        return -2;
    }
    *out_suite = suite;

    uint16_t exts_len = get16_be(msg + pos); pos += 2;
    size_t end = pos + exts_len;
    if (end > len) return -1;

    int found = 0;
    while (pos + 4U <= end)
    {
        uint16_t etype = get16_be(msg + pos); pos += 2;
        uint16_t elen  = get16_be(msg + pos); pos += 2;
        if (pos + elen > end) return -1;
        if (etype == 0x0033U && elen == 36U)
        {
            uint16_t grp = get16_be(msg + pos);
            uint16_t klen = get16_be(msg + pos + 2);
            if (grp == TLS_GROUP_X25519 && klen == 32U)
            {
                memcpy(server_pub, msg + pos + 4, 32U);
                found = 1;
            }
        }
        pos += elen;
    }
    if (!found)
    {
        tls_set_error("Sunucu ServerHello icinde X25519 key_share dondurmedi.");
        return -3;
    }
    return 0;
}

static int ci_starts(const char* s, const char* prefix)
{
    while (*prefix != '\0')
    {
        char a = *s++;
        char b = *prefix++;
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
        if (a != b) return 0;
    }
    return 1;
}

/* Basic in-place HTTP chunked transfer decoder for a raw HTTP response buffer */
static size_t http_decode_chunked_inplace(char* buf, size_t total_len)
{
    char* hdr_end = NULL;
    size_t hdr_sep = 0;
    for (size_t i = 0; i + 3 < total_len; i++)
    {
        if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n')
        {
            hdr_end = buf + i;
            hdr_sep = 4;
            break;
        }
    }
    if (hdr_end == NULL)
        return total_len;

    /* Check if Transfer-Encoding: chunked is present */
    int is_chunked = 0;
    for (char* p = buf; p < hdr_end; )
    {
        if (ci_starts(p, "transfer-encoding:"))
        {
            const char* v = p + 18;
            while (v < hdr_end && (*v == ' ' || *v == '\t')) v++;
            if (ci_starts(v, "chunked"))
            {
                is_chunked = 1;
                break;
            }
        }
        while (p < hdr_end && *p != '\n') p++;
        if (p < hdr_end) p++;
    }
    if (!is_chunked)
        return total_len;

    char* body = hdr_end + hdr_sep;
    size_t hdr_len = (size_t)(body - buf);
    size_t body_len = total_len - hdr_len;

    size_t rpos = 0;
    size_t wpos = 0;
    while (rpos < body_len)
    {
        /* Parse hex chunk size */
        size_t chunk_sz = 0;
        int got_digit = 0;
        while (rpos < body_len)
        {
            char c = body[rpos];
            if (c >= '0' && c <= '9') { chunk_sz = (chunk_sz << 4) | (size_t)(c - '0'); got_digit = 1; }
            else if (c >= 'a' && c <= 'f') { chunk_sz = (chunk_sz << 4) | (size_t)(c - 'a' + 10); got_digit = 1; }
            else if (c >= 'A' && c <= 'F') { chunk_sz = (chunk_sz << 4) | (size_t)(c - 'A' + 10); got_digit = 1; }
            else break;
            rpos++;
        }
        if (!got_digit) break;
        /* Skip chunk extension and CRLF */
        while (rpos < body_len && body[rpos] != '\n') rpos++;
        if (rpos < body_len) rpos++;
        if (chunk_sz == 0) break;
        if (rpos + chunk_sz > body_len)
            chunk_sz = body_len - rpos;
        memmove(body + wpos, body + rpos, chunk_sz);
        wpos += chunk_sz;
        rpos += chunk_sz;
        /* Skip trailing CRLF */
        if (rpos < body_len && body[rpos] == '\r') rpos++;
        if (rpos < body_len && body[rpos] == '\n') rpos++;
    }
    body[wpos] = '\0';
    return hdr_len + wpos;
}

static int http_response_is_complete(const char* buf, size_t total_len)
{
    const char* hdr_end = NULL;
    size_t hdr_sep = 0;
    for (size_t i = 0; i + 3 < total_len; i++)
    {
        if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n')
        {
            hdr_end = buf + i;
            hdr_sep = 4;
            break;
        }
    }
    if (hdr_end == NULL) return 0;

    size_t hdr_len = (size_t)((hdr_end + hdr_sep) - buf);
    size_t body_len = total_len - hdr_len;

    for (const char* p = buf; p < hdr_end; )
    {
        if (ci_starts(p, "content-length:"))
        {
            const char* v = p + 15;
            while (v < hdr_end && (*v == ' ' || *v == '\t')) v++;
            size_t cl = 0;
            while (v < hdr_end && *v >= '0' && *v <= '9')
            {
                cl = cl * 10U + (size_t)(*v - '0');
                v++;
            }
            if (cl > 0 && body_len >= cl)
                return 1;
        }
        else if (ci_starts(p, "transfer-encoding:"))
        {
            const char* v = p + 18;
            while (v < hdr_end && (*v == ' ' || *v == '\t')) v++;
            if (ci_starts(v, "chunked"))
            {
                if (total_len >= 5 && memcmp(buf + total_len - 5, "0\r\n\r\n", 5) == 0)
                    return 1;
            }
        }
        while (p < hdr_end && *p != '\n') p++;
        if (p < hdr_end) p++;
    }
    return 0;
}

int tls_https_get(const char* host, uint16_t port, const char* path,
                  char* out_buf, size_t out_max)
{
    tls_set_error("");
    if (host == NULL || host[0] == '\0' || out_buf == NULL || out_max < 2U)
    {
        tls_set_error("Gecersiz host veya cikti tamponu.");
        return GOROS_ERR_INVALID;
    }
    if (port == 0) port = 443U;
    if (path == NULL || path[0] == '\0') path = "/";

    const net_device_t* dev = net_get_device();
    if (dev == NULL || !dev->present || !dev->link_up)
    {
        tls_set_error("Ag baglantisi aktif degil.");
        return GOROS_ERR_IO;
    }

    uint32_t ip = 0;
    int rc = tcpip_dns_resolve(host, &ip, 4500U);
    if (rc != GOROS_OK || ip == 0)
    {
        tls_set_error("DNS alan adi cozumlenemedi.");
        return GOROS_ERR_NOT_FOUND;
    }

    int sock = tcpip_tcp_connect(ip, port, 6000U);
    if (sock < 0)
    {
        tls_set_error("Sunucuya TCP 443 baglantisi kurulamadi.");
        return sock;
    }

    extern void goros_net_diag(int idx, uint32_t color);
    goros_net_diag(9, 0x00FF00FFU);
    uint8_t client_priv[32], client_pub[32], server_pub[32], shared_secret[32];
    tls_random_bytes(client_priv, 32U);
    tls_x25519_public(client_pub, client_priv);

    uint8_t ch[560];
    size_t ch_len = build_client_hello(host, client_pub, ch, sizeof(ch));
    if (ch_len == 0)
    {
        tcpip_tcp_close(sock);
        tls_set_error("ClientHello olusturulamadi.");
        return GOROS_ERR_NOMEM;
    }

    tls_sha256_ctx_t transcript;
    tls_sha256_init(&transcript);
    tls_sha256_update(&transcript, ch, ch_len);

    if (tls_send_record(sock, TLS_REC_HANDSHAKE, ch, ch_len) != 0)
    {
        tcpip_tcp_close(sock);
        tls_set_error("ClientHello gonderilemedi.");
        return GOROS_ERR_IO;
    }
    goros_net_diag(10, 0x00FFFFFFU);
    log_info("tls: ClientHello gonderildi (%s:%u)", host, port);

    /* Receive ServerHello (skip any ChangeCipherSpec records) */
    static uint8_t sh[4096];
    uint8_t rtype = 0;
    size_t rlen = 0;
    int recv_rc = -1;
    for (int tries = 0; tries < 4; tries++)
    {
        recv_rc = tls_recv_record(sock, &rtype, sh, sizeof(sh), &rlen, 6000U);
        if (recv_rc != 0) break;
        if (rtype == TLS_REC_CHANGE_CIPHER) continue;
        break;
    }
    if (recv_rc != 0 || rtype != TLS_REC_HANDSHAKE)
    {
        if (rtype == TLS_REC_ALERT && rlen >= 2U)
        {
            char ebuf[128];
            snprintf(ebuf, sizeof(ebuf), "ServerHello yerine TLS Alert: %s (kod=%u)",
                     tls_alert_name(sh[1]), (unsigned)sh[1]);
            tls_set_error(ebuf);
            log_warn("tls: ServerHello yerine alert: level=%u desc=%u (%s)",
                     (unsigned)sh[0], (unsigned)sh[1], tls_alert_name(sh[1]));
        }
        else if (tls_last_error[0] == '\0')
        {
            char ebuf[96];
            snprintf(ebuf, sizeof(ebuf), "ServerHello alinamadi (rc=%d, tip=%u, boy=%u)",
                     recv_rc, (unsigned)rtype, (unsigned)rlen);
            tls_set_error(ebuf);
            log_warn("tls: ServerHello alinamadi (rc=%d rtype=%u rlen=%u)",
                     recv_rc, (unsigned)rtype, (unsigned)rlen);
        }
        tcpip_tcp_close(sock);
        return GOROS_ERR_IO;
    }

    uint16_t suite = 0;
    if (parse_server_hello(sh, rlen, &suite, server_pub) != 0)
    {
        tcpip_tcp_close(sock);
        return GOROS_ERR_UNSUPPORTED;
    }
    tls_sha256_update(&transcript, sh, rlen);
    goros_net_diag(11, 0x00FFAAAAU);
    log_info("tls: ServerHello alindi (suite=0x%04x, X25519)", (unsigned)suite);

    /* Key Schedule (RFC 8446 §7.1) */
    tls_x25519(shared_secret, client_priv, server_pub);
    uint8_t zeros[32];
    memset(zeros, 0, sizeof(zeros));
    uint8_t empty_hash[32];
    tls_sha256(zeros, 0, empty_hash);

    uint8_t early_secret[32], derived[32], hs_secret[32];
    tls_hkdf_extract(zeros, 32U, zeros, 32U, early_secret);
    tls_hkdf_expand_label(early_secret, "derived", empty_hash, 32U, derived, 32U);
    tls_hkdf_extract(derived, 32U, shared_secret, 32U, hs_secret);

    uint8_t th_sh[32];
    tls_sha256_ctx_t th_copy = transcript;
    tls_sha256_final(&th_copy, th_sh);

    size_t key_len = (suite == TLS_CIPHER_AES_128_GCM_SHA256) ? 16U : 32U;
    uint8_t c_hs_traffic[32], s_hs_traffic[32];
    uint8_t c_hs_key[32], c_hs_iv[12], s_hs_key[32], s_hs_iv[12];
    memset(c_hs_key, 0, 32U);
    memset(s_hs_key, 0, 32U);
    tls_hkdf_expand_label(hs_secret, "c hs traffic", th_sh, 32U, c_hs_traffic, 32U);
    tls_hkdf_expand_label(hs_secret, "s hs traffic", th_sh, 32U, s_hs_traffic, 32U);
    tls_hkdf_expand_label(c_hs_traffic, "key", NULL, 0, c_hs_key, key_len);
    tls_hkdf_expand_label(c_hs_traffic, "iv",  NULL, 0, c_hs_iv,  12U);
    tls_hkdf_expand_label(s_hs_traffic, "key", NULL, 0, s_hs_key, key_len);
    tls_hkdf_expand_label(s_hs_traffic, "iv",  NULL, 0, s_hs_iv,  12U);

    uint64_t s_seq = 0, c_seq = 0;

    /* Consume encrypted server handshake messages until Finished */
    static uint8_t dec_buf[TLS_MAX_RECORD_BUF];
    static uint8_t hs_stream[TLS_HS_STREAM_BUF];
    size_t hs_len = 0;
    int got_server_finished = 0;
    goros_net_diag(12, 0x00AAFFAAU);

    for (int iter = 0; iter < 32 && !got_server_finished; iter++)
    {
        uint8_t itype = 0;
        size_t dlen = 0;
        int drc = tls_recv_encrypted(sock, suite, s_hs_key, s_hs_iv, &s_seq, &itype,
                                     dec_buf, sizeof(dec_buf), &dlen, 7000U);
        if (drc != 0)
        {
            if (tls_last_error[0] == '\0')
            {
                char ebuf[96];
                snprintf(ebuf, sizeof(ebuf), "Sifreli el sikisma kaydi alinamadi (drc=%d)", drc);
                tls_set_error(ebuf);
            }
            tcpip_tcp_close(sock);
            return GOROS_ERR_IO;
        }
        if (itype != TLS_REC_HANDSHAKE)
            continue;
        if (hs_len + dlen > sizeof(hs_stream))
        {
            tls_set_error("Sunucu sertifika zinciri cok buyuk (>32 KB).");
            tcpip_tcp_close(sock);
            return GOROS_ERR_IO;
        }
        memcpy(hs_stream + hs_len, dec_buf, dlen);
        hs_len += dlen;

        size_t off = 0;
        while (off + 4U <= hs_len)
        {
            uint8_t mtype = hs_stream[off];
            uint32_t mlen = get24_be(hs_stream + off + 1);
            if (off + 4U + mlen > hs_len)
                break;
            tls_sha256_update(&transcript, hs_stream + off, 4U + mlen);
            if (mtype == TLS_HS_FINISHED)
            {
                got_server_finished = 1;
                off += 4U + mlen;
                break;
            }
            off += 4U + mlen;
        }
        if (off > 0 && off < hs_len)
            memmove(hs_stream, hs_stream + off, hs_len - off);
        hs_len -= off;
    }

    if (!got_server_finished)
    {
        tls_set_error("Sunucu Finished mesaji alinamadi (zaman asimi).");
        tcpip_tcp_close(sock);
        return GOROS_ERR_TIMEOUT;
    }

    /* Derive Application Traffic Keys */
    uint8_t th_sf[32];
    th_copy = transcript;
    tls_sha256_final(&th_copy, th_sf);

    uint8_t derived2[32], master_secret[32];
    uint8_t c_ap_traffic[32], s_ap_traffic[32];
    uint8_t c_ap_key[32], c_ap_iv[12], s_ap_key[32], s_ap_iv[12];
    memset(c_ap_key, 0, 32U);
    memset(s_ap_key, 0, 32U);
    tls_hkdf_expand_label(hs_secret, "derived", empty_hash, 32U, derived2, 32U);
    tls_hkdf_extract(derived2, 32U, zeros, 32U, master_secret);
    tls_hkdf_expand_label(master_secret, "c ap traffic", th_sf, 32U, c_ap_traffic, 32U);
    tls_hkdf_expand_label(master_secret, "s ap traffic", th_sf, 32U, s_ap_traffic, 32U);
    tls_hkdf_expand_label(c_ap_traffic, "key", NULL, 0, c_ap_key, key_len);
    tls_hkdf_expand_label(c_ap_traffic, "iv",  NULL, 0, c_ap_iv,  12U);
    tls_hkdf_expand_label(s_ap_traffic, "key", NULL, 0, s_ap_key, key_len);
    tls_hkdf_expand_label(s_ap_traffic, "iv",  NULL, 0, s_ap_iv,  12U);

    /* Send middlebox-compat ChangeCipherSpec + Client Finished */
    uint8_t ccs = 0x01U;
    (void)tls_send_record(sock, TLS_REC_CHANGE_CIPHER, &ccs, 1U);

    uint8_t fin_key[32], verify_data[32], cfin[36];
    tls_hkdf_expand_label(c_hs_traffic, "finished", NULL, 0, fin_key, 32U);
    tls_hmac_sha256(fin_key, 32U, th_sf, 32U, verify_data);
    cfin[0] = TLS_HS_FINISHED;
    put24_be(cfin + 1, 32U);
    memcpy(cfin + 4, verify_data, 32U);
    if (tls_send_encrypted(sock, suite, c_hs_key, c_hs_iv, &c_seq,
                           TLS_REC_HANDSHAKE, cfin, sizeof(cfin)) != 0)
    {
        tls_set_error("Client Finished gonderilemedi.");
        tcpip_tcp_close(sock);
        return GOROS_ERR_IO;
    }

    goros_net_diag(13, 0x00AAAAFFU);
    log_info("tls: el sikisma tamamlandi (%s:%u, suite=0x%04x)", host, port, (unsigned)suite);

    /* Send encrypted HTTP/1.0 GET request (no chunked transfer encoding) */
    uint64_t c_ap_seq = 0, s_ap_seq = 0;
    char req[640];
    int req_len = snprintf(req, sizeof(req),
                           "GET %s HTTP/1.0\r\n"
                           "Host: %s\r\n"
                           "User-Agent: Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0.0.0 Safari/537.36\r\n"
                           "Accept-Encoding: identity\r\n\r\n",
                           path, host);
    if (req_len <= 0 ||
        tls_send_encrypted(sock, suite, c_ap_key, c_ap_iv, &c_ap_seq,
                           TLS_REC_APPLICATION, (const uint8_t*)req, (size_t)req_len) != 0)
    {
        tls_set_error("HTTP/1.1 istegi sifreli olarak gonderilemedi.");
        tcpip_tcp_close(sock);
        return GOROS_ERR_IO;
    }

    size_t total = 0;
    while (total + 1U < out_max)
    {
        uint8_t itype = 0;
        size_t dlen = 0;
        int drc = tls_recv_encrypted(sock, suite, s_ap_key, s_ap_iv, &s_ap_seq, &itype,
                                     dec_buf, sizeof(dec_buf), &dlen, 5000U);
        if (drc != 0)
            break;
        if (itype == TLS_REC_ALERT)
            break;
        if (itype == TLS_REC_HANDSHAKE)
            continue; /* Ignore TLS 1.3 NewSessionTicket */
        if (itype != TLS_REC_APPLICATION)
            continue;
        size_t copy = out_max - 1U - total;
        if (copy > dlen) copy = dlen;
        memcpy(out_buf + total, dec_buf, copy);
        total += copy;
        out_buf[total] = '\0';
        if (http_response_is_complete(out_buf, total))
            break;
    }
    out_buf[total] = '\0';
    total = http_decode_chunked_inplace(out_buf, total);
    out_buf[total] = '\0';
    goros_net_diag(14, 0x00FFFFAAU);
    tcpip_tcp_close(sock);
    log_info("tls: HTTPS yanit alindi (%s: %u byte)", host, (unsigned)total);
    return (int)total;
}
