#ifndef GOROS_TLS_H
#define GOROS_TLS_H

#include "types.h"

/* GOROS 2.4 - TLS 1.3 Cryptographic Primitives & Record Layer API
 * Freestanding implementation (no external dependencies):
 *   - SHA-256 (FIPS 180-4)
 *   - HMAC-SHA256 (RFC 2104)
 *   - HKDF-Extract / HKDF-Expand / HKDF-Expand-Label (RFC 5869 / RFC 8446)
 *   - ChaCha20-Poly1305 AEAD (RFC 8439)
 *   - X25519 ECDHE (RFC 7748)
 */

#define TLS_SHA256_SIZE      32U
#define TLS_KEY_SIZE_16      16U
#define TLS_KEY_SIZE_32      32U
#define TLS_NONCE_SIZE       12U
#define TLS_TAG_SIZE         16U
#define TLS_X25519_SIZE      32U

typedef struct
{
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t  data[64];
    uint32_t datalen;
} tls_sha256_ctx_t;

void tls_sha256_init(tls_sha256_ctx_t* ctx);
void tls_sha256_update(tls_sha256_ctx_t* ctx, const uint8_t* data, size_t len);
void tls_sha256_final(tls_sha256_ctx_t* ctx, uint8_t out[TLS_SHA256_SIZE]);
void tls_sha256(const uint8_t* data, size_t len, uint8_t out[TLS_SHA256_SIZE]);

void tls_hmac_sha256(const uint8_t* key, size_t key_len,
                     const uint8_t* msg, size_t msg_len,
                     uint8_t out[TLS_SHA256_SIZE]);

void tls_hkdf_extract(const uint8_t* salt, size_t salt_len,
                      const uint8_t* ikm, size_t ikm_len,
                      uint8_t prk[TLS_SHA256_SIZE]);

void tls_hkdf_expand(const uint8_t prk[TLS_SHA256_SIZE],
                     const uint8_t* info, size_t info_len,
                     uint8_t* okm, size_t okm_len);

void tls_hkdf_expand_label(const uint8_t secret[TLS_SHA256_SIZE],
                           const char* label,
                           const uint8_t* context, size_t context_len,
                           uint8_t* out, size_t out_len);

int tls_chacha20_poly1305_encrypt(
    const uint8_t key[32],
    const uint8_t nonce[12],
    const uint8_t* aad, size_t aad_len,
    const uint8_t* pt, size_t pt_len,
    uint8_t* ct,
    uint8_t tag[16]);

int tls_chacha20_poly1305_decrypt(
    const uint8_t key[32],
    const uint8_t nonce[12],
    const uint8_t* aad, size_t aad_len,
    const uint8_t* ct, size_t ct_len,
    const uint8_t tag[16],
    uint8_t* pt);

int tls_aes128_gcm_encrypt(
    const uint8_t key[16],
    const uint8_t nonce[12],
    const uint8_t* aad, size_t aad_len,
    const uint8_t* pt, size_t pt_len,
    uint8_t* ct,
    uint8_t tag[16]);

int tls_aes128_gcm_decrypt(
    const uint8_t key[16],
    const uint8_t nonce[12],
    const uint8_t* aad, size_t aad_len,
    const uint8_t* ct, size_t ct_len,
    const uint8_t tag[16],
    uint8_t* pt);

void tls_x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t u_coord[32]);
void tls_x25519_public(uint8_t pub[32], const uint8_t priv[32]);

void tls_random_bytes(uint8_t* out, size_t len);

/* TLS 1.3 HTTPS GET client (net/tls.c).
 * Supports TLS_CHACHA20_POLY1305_SHA256 (0x1303) and TLS_AES_128_GCM_SHA256 (0x1301),
 * X25519, SNI, ALPN http/1.1, full 16KB RFC 8446 records, chunked transfer decoding.
 */
int tls_https_get(const char* host, uint16_t port, const char* path,
                  char* out_buf, size_t out_max);

const char* tls_get_last_error(void);

#endif /* GOROS_TLS_H */
