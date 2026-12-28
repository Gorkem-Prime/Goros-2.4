#ifndef GOROS_WIFI_WPA_H
#define GOROS_WIFI_WPA_H

#include "types.h"
#include "net.h"

/* GOROS 2.4 - WPA2-PSK (RSN / IEEE 802.11i) & WPA3 Farkindalikli 4-Way Handshake
 *
 * Icerik:
 *   - SHA-1 (FIPS 180-4) ve HMAC-SHA1 (RFC 2104)
 *   - PBKDF2-HMAC-SHA1 (4096 iterasyon -> 32-bayt PMK)
 *   - PRF-512 (Pairwise key expansion -> 64-bayt PTK: KCK | KEK | TK)
 *   - EAPOL-Key (0x888E) M1/M2/M3/M4 4-way handshake durum makinesi
 */

#define WIFI_ETH_TYPE_EAPOL     0x888EU
#define WPA_PMK_LEN             32U
#define WPA_PTK_LEN             64U
#define WPA_KCK_LEN             16U
#define WPA_KEK_LEN             16U
#define WPA_TK_LEN              16U
#define WPA_NONCE_LEN           32U
#define WPA_MIC_LEN             16U
#define WPA_PBKDF2_ITER         4096U

#define EAPOL_KEY_INFO_TYPE_MSK 0x0007U
#define EAPOL_KEY_INFO_PAIRWISE (1U << 3)
#define EAPOL_KEY_INFO_INSTALL  (1U << 6)
#define EAPOL_KEY_INFO_ACK      (1U << 7)
#define EAPOL_KEY_INFO_MIC      (1U << 8)
#define EAPOL_KEY_INFO_SECURE   (1U << 9)
#define EAPOL_KEY_INFO_ENCDATA  (1U << 12)

typedef enum
{
    WPA_STATE_IDLE = 0,
    WPA_STATE_PSK_READY,
    WPA_STATE_WAIT_M1,
    WPA_STATE_WAIT_M3,
    WPA_STATE_COMPLETED,
    WPA_STATE_FAILED
} wpa_state_t;

typedef struct GOROS_PACKED
{
    uint8_t  version;
    uint8_t  type;          /* 3 = Key */
    uint16_t length;        /* Big-endian */
} wpa_eapol_hdr_t;

typedef struct GOROS_PACKED
{
    uint8_t  desc_type;     /* 2 = RSN (WPA2) */
    uint16_t key_info;      /* Big-endian */
    uint16_t key_len;       /* Big-endian */
    uint8_t  replay_cnt[8];
    uint8_t  nonce[WPA_NONCE_LEN];
    uint8_t  key_iv[16];
    uint8_t  key_rsc[8];
    uint8_t  reserved[8];
    uint8_t  mic[WPA_MIC_LEN];
    uint16_t key_data_len;  /* Big-endian */
} wpa_eapol_key_t;

typedef struct
{
    wpa_state_t state;
    uint8_t     aa[NET_MAC_LEN];   /* AP BSSID */
    uint8_t     spa[NET_MAC_LEN];  /* Kendi MAC adresimiz */
    uint8_t     pmk[WPA_PMK_LEN];
    uint8_t     ptk[WPA_PTK_LEN];
    uint8_t     anonce[WPA_NONCE_LEN];
    uint8_t     snonce[WPA_NONCE_LEN];
    uint8_t     replay_cnt[8];
    int         is_wpa3;
} wpa_ctx_t;

typedef int (*wpa_eapol_tx_fn)(const uint8_t* dst_mac, const uint8_t* eapol_frame, uint32_t len);

/* Kripto yardimcilari */
void wpa_sha1(const uint8_t* data, uint32_t len, uint8_t out[20]);
void wpa_hmac_sha1(const uint8_t* key, uint32_t key_len,
                   const uint8_t* data, uint32_t data_len, uint8_t out[20]);
void wpa_pbkdf2_sha1(const char* passphrase, const char* ssid,
                     uint32_t iterations, uint8_t out[WPA_PMK_LEN]);
void wpa_derive_ptk(const uint8_t pmk[WPA_PMK_LEN],
                    const uint8_t aa[NET_MAC_LEN],
                    const uint8_t spa[NET_MAC_LEN],
                    const uint8_t anonce[WPA_NONCE_LEN],
                    const uint8_t snonce[WPA_NONCE_LEN],
                    uint8_t out_ptk[WPA_PTK_LEN]);

/* 4-Way Handshake API */
void wpa_ctx_reset(wpa_ctx_t* ctx);
int  wpa_ctx_init_psk(wpa_ctx_t* ctx, const char* ssid, const char* passphrase,
                      const uint8_t aa[NET_MAC_LEN], const uint8_t spa[NET_MAC_LEN],
                      int is_wpa3);
int  wpa_ctx_init_pmk(wpa_ctx_t* ctx, const uint8_t pmk[WPA_PMK_LEN],
                      const uint8_t aa[NET_MAC_LEN], const uint8_t spa[NET_MAC_LEN],
                      int is_wpa3);
int  wpa_process_eapol_key(wpa_ctx_t* ctx, const uint8_t* frame, uint32_t len,
                           wpa_eapol_tx_fn tx_cb);

#endif /* GOROS_WIFI_WPA_H */
