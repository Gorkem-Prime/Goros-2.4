#ifndef GOROS_WIFI_SAE_H
#define GOROS_WIFI_SAE_H

#include "types.h"
#include "net.h"

/* GOROS 2.4 - WPA3-SAE (IEEE 802.11-2020 Dragonfly ECC P-256, Grup 19)
 *
 * Icerik:
 *   - FIPS 180-4 SHA-256 ve RFC 2104 HMAC-SHA256
 *   - NIST P-256 (secp256r1) 256-bit moduler aritmetik ve ECC nokta islemleri
 *   - SAE Hunt-and-Peck PWE (Password Element) turetilmesi
 *   - SAE Commit (seq=1) ve SAE Confirm (seq=2) cerceve uretimi / dogrulamasi
 *   - KCK ve 32-bayt PMK turetilmesi (4-way handshake icin)
 */

#define WIFI_AUTH_ALG_SAE       3U
#define WIFI_SAE_GROUP_P256     19U
#define WIFI_SAE_SCALAR_LEN     32U
#define WIFI_SAE_ELEM_LEN       64U /* x (32B) || y (32B) */
#define WIFI_SAE_CONFIRM_LEN    32U
#define WIFI_SAE_PMK_LEN        32U
#define WIFI_SAE_KCK_LEN        32U

typedef enum
{
    SAE_STATE_IDLE = 0,
    SAE_STATE_COMMIT_SENT,
    SAE_STATE_CONFIRM_SENT,
    SAE_STATE_ACCEPTED,
    SAE_STATE_FAILED
} wifi_sae_state_t;

typedef struct
{
    uint32_t w[8]; /* Little-endian 32-bit limbs: w[0] en dusuk */
} sae_u256_t;

typedef struct
{
    sae_u256_t x;
    sae_u256_t y;
    int        infinity;
} sae_point_t;

typedef struct
{
    wifi_sae_state_t state;
    uint16_t         group;
    uint16_t         send_confirm;
    uint8_t          own_mac[NET_MAC_LEN];
    uint8_t          peer_mac[NET_MAC_LEN];
    sae_point_t      pwe;
    sae_u256_t       rand_val;
    sae_u256_t       mask_val;
    sae_u256_t       own_scalar;
    sae_point_t      own_element;
    sae_u256_t       peer_scalar;
    sae_point_t      peer_element;
    uint8_t          kck[WIFI_SAE_KCK_LEN];
    uint8_t          pmk[WIFI_SAE_PMK_LEN];
} wifi_sae_ctx_t;

/* Kripto yardimcilari */
void wifi_sha256(const uint8_t* data, uint32_t len, uint8_t out[32]);
void wifi_hmac_sha256(const uint8_t* key, uint32_t key_len,
                      const uint8_t* data, uint32_t data_len, uint8_t out[32]);

/* SAE Dragonfly (Grup 19 / P-256) API */
void wifi_sae_reset(wifi_sae_ctx_t* ctx);
int  wifi_sae_init(wifi_sae_ctx_t* ctx, const char* passphrase,
                   const uint8_t own_mac[NET_MAC_LEN],
                   const uint8_t peer_mac[NET_MAC_LEN]);
int  wifi_sae_build_commit(wifi_sae_ctx_t* ctx, uint8_t* out_body, uint32_t max_len, uint32_t* out_len);
int  wifi_sae_process_commit(wifi_sae_ctx_t* ctx, const uint8_t* body, uint32_t body_len,
                             uint8_t* out_confirm_body, uint32_t max_len, uint32_t* out_len);
int  wifi_sae_process_confirm(wifi_sae_ctx_t* ctx, const uint8_t* body, uint32_t body_len);

#endif /* GOROS_WIFI_SAE_H */
