#ifndef GOROS_WIFI_H
#define GOROS_WIFI_H

#include "types.h"
#include "net.h"

/* GOROS 2.4 - IEEE 802.11 Wi-Fi Cekirdek Arayuzu
 *
 * Desteklenen yonga seti aileleri:
 *   1. Realtek RTL8180 / RTL8185       (PCI 10EC:8180, 10EC:8185) - Firmware gerektirmez
 *   2. Intel iwlwifi 3945/1000/7260    (PCI 8086:4222, 0083/0084, 08B1/08B2)
 *   3. Ralink / MediaTek RT5370/RT3070 (USB 148F:5370, 148F:3070) - rt2800usb
 *   4. Realtek RTL8852BE               (PCI 10EC:B852)            - rtw89 (Wi-Fi 6)
 */

#define WIFI_MAX_APS         24U
#define WIFI_SSID_MAX        32U

/* IEEE 802.11 cerceve tipleri (Frame Control) */
#define WIFI_FTYPE_MGMT      0x00U
#define WIFI_FTYPE_CTRL      0x01U
#define WIFI_FTYPE_DATA      0x02U

#define WIFI_STYPE_PROBE_REQ  0x04U
#define WIFI_STYPE_PROBE_RESP 0x05U
#define WIFI_STYPE_BEACON     0x08U
#define WIFI_STYPE_AUTH       0x0BU
#define WIFI_STYPE_DEAUTH     0x0CU

/* IEEE 802.11 Information Element (IE) etiketleri */
#define WIFI_IE_SSID         0U
#define WIFI_IE_RATES        1U
#define WIFI_IE_DS_PARAM     3U
#define WIFI_IE_RSN          48U   /* WPA2 / WPA3 */
#define WIFI_IE_VENDOR       221U  /* WPA1 (00:50:F2:01) */

typedef enum
{
    WIFI_SEC_OPEN = 0,
    WIFI_SEC_WEP,
    WIFI_SEC_WPA,
    WIFI_SEC_WPA2,
    WIFI_SEC_WPA3
} wifi_security_t;

typedef enum
{
    WIFI_STATE_ABSENT = 0,
    WIFI_STATE_NO_FIRMWARE,
    WIFI_STATE_UNSUPPORTED_BUS,
    WIFI_STATE_READY,
    WIFI_STATE_SCANNING,
    WIFI_STATE_CONNECTING,
    WIFI_STATE_CONNECTED,
    WIFI_STATE_ERROR
} wifi_state_t;

typedef struct GOROS_PACKED
{
    uint16_t frame_ctrl;
    uint16_t duration;
    uint8_t  addr1[NET_MAC_LEN];
    uint8_t  addr2[NET_MAC_LEN];
    uint8_t  addr3[NET_MAC_LEN];
    uint16_t seq_ctrl;
} wifi_frame_hdr_t;

typedef struct GOROS_PACKED
{
    uint64_t timestamp;
    uint16_t beacon_interval;
    uint16_t capabilities;
} wifi_beacon_fixed_t;

typedef struct
{
    char            ssid[WIFI_SSID_MAX + 1U];
    uint8_t         bssid[NET_MAC_LEN];
    uint8_t         channel;
    int8_t          rssi_dbm;
    wifi_security_t security;
} wifi_ap_t;

typedef int  (*wifi_scan_fn)(void);
typedef int  (*wifi_connect_fn)(const char* ssid, const char* passphrase);
typedef void (*wifi_disconnect_fn)(void);
typedef void (*wifi_poll_fn)(void);

typedef struct
{
    const char*        name;
    uint16_t           vendor_id;
    uint16_t           device_id;
    const char*        firmware_name;
    wifi_state_t       state;
    uint8_t            mac[NET_MAC_LEN];
    char               connected_ssid[WIFI_SSID_MAX + 1U];
    char               status_text[64];
    wifi_scan_fn       scan;
    wifi_connect_fn    connect;
    wifi_disconnect_fn disconnect;
    wifi_poll_fn       poll;
} wifi_driver_t;

/* Wi-Fi cekirdek API (drivers/net/wifi_core.c) */
int                  wifi_initialize(void);
void                 wifi_register_driver(wifi_driver_t* drv);
const wifi_driver_t* wifi_get_info(void);
wifi_state_t         wifi_get_state(void);
int                  wifi_is_present(void);
int                  wifi_scan(void);
void                 wifi_poll(void);
int                  wifi_connect(const char* ssid, const char* passphrase);
void                 wifi_disconnect(void);
uint32_t             wifi_get_ap_count(void);
const wifi_ap_t*     wifi_get_ap(uint32_t index);
void                 wifi_record_ap(const wifi_ap_t* ap);
void                 wifi_parse_beacon(const uint8_t* frame, uint32_t len, int8_t rssi_dbm);

/* Yonga seti surucu giris noktalari */
int wifi_rtl8180_initialize(void);
int wifi_iwlwifi_initialize(void);
int wifi_rt2800usb_initialize(void);
int wifi_rtw89_initialize(void);

#endif /* GOROS_WIFI_H */
