#include "kernel.h"
#include "wifi.h"

/* GOROS 2.4 - 802.11 Wi-Fi Cekirdek Katmani */

static wifi_driver_t* active_wifi = NULL;
static wifi_driver_t  default_wifi_info;
static wifi_ap_t      ap_table[WIFI_MAX_APS];
static uint32_t       ap_count = 0;

int wifi_initialize(void)
{
    memset(&default_wifi_info, 0, sizeof(default_wifi_info));
    default_wifi_info.name = "None";
    default_wifi_info.state = WIFI_STATE_ABSENT;
    strncpy(default_wifi_info.status_text, "No Wi-Fi hardware detected",
            sizeof(default_wifi_info.status_text) - 1);

    active_wifi = NULL;
    ap_count = 0;
    memset(ap_table, 0, sizeof(ap_table));

    /* 1. En sade ve firmware gerektirmeyen surucu: Realtek RTL8180 / RTL8185 */
    if (wifi_rtl8180_initialize() == GOROS_OK && active_wifi != NULL)
        return GOROS_OK;

    /* 2. Intel iwlwifi ailesi (3945ABG / N-1000 / 7260) */
    if (wifi_iwlwifi_initialize() == GOROS_OK && active_wifi != NULL)
        return GOROS_OK;

    /* 3. Ralink / MediaTek RT5370 / RT3070 (USB) */
    if (wifi_rt2800usb_initialize() == GOROS_OK && active_wifi != NULL)
        return GOROS_OK;

    /* 4. Realtek RTL8852BE (Wi-Fi 6 / rtw89) */
    if (wifi_rtw89_initialize() == GOROS_OK && active_wifi != NULL)
        return GOROS_OK;

    return GOROS_ERR_NOT_FOUND;
}

void wifi_register_driver(wifi_driver_t* drv)
{
    if (drv == NULL)
        return;
    active_wifi = drv;
    log_info("WIFI: %s kaydedildi (%04x:%04x, durum=%d)",
             drv->name ? drv->name : "unknown",
             drv->vendor_id, drv->device_id, (int)drv->state);
}

const wifi_driver_t* wifi_get_info(void)
{
    return (active_wifi != NULL) ? active_wifi : &default_wifi_info;
}

wifi_state_t wifi_get_state(void)
{
    return (active_wifi != NULL) ? active_wifi->state : WIFI_STATE_ABSENT;
}

int wifi_is_present(void)
{
    return (active_wifi != NULL && active_wifi->state != WIFI_STATE_ABSENT);
}

int wifi_scan(void)
{
    if (active_wifi == NULL || active_wifi->scan == NULL)
        return GOROS_ERR_UNSUPPORTED;

    if (active_wifi->state == WIFI_STATE_NO_FIRMWARE ||
        active_wifi->state == WIFI_STATE_UNSUPPORTED_BUS)
        return GOROS_ERR_IO;

    ap_count = 0;
    memset(ap_table, 0, sizeof(ap_table));
    return active_wifi->scan();
}

void wifi_poll(void)
{
    if (active_wifi != NULL && active_wifi->poll != NULL)
        active_wifi->poll();
}

int wifi_connect(const char* ssid, const char* passphrase)
{
    if (active_wifi == NULL || active_wifi->connect == NULL || ssid == NULL)
        return GOROS_ERR_UNSUPPORTED;

    return active_wifi->connect(ssid, passphrase);
}

void wifi_disconnect(void)
{
    if (active_wifi != NULL && active_wifi->disconnect != NULL)
        active_wifi->disconnect();
}

uint32_t wifi_get_ap_count(void)
{
    return ap_count;
}

const wifi_ap_t* wifi_get_ap(uint32_t index)
{
    if (index >= ap_count)
        return NULL;
    return &ap_table[index];
}

void wifi_record_ap(const wifi_ap_t* ap)
{
    if (ap == NULL || ap->ssid[0] == '\0')
        return;

    /* Ayni BSSID varsa guncelle */
    for (uint32_t i = 0; i < ap_count; i++)
    {
        if (memcmp(ap_table[i].bssid, ap->bssid, NET_MAC_LEN) == 0)
        {
            ap_table[i] = *ap;
            return;
        }
    }

    if (ap_count < WIFI_MAX_APS)
        ap_table[ap_count++] = *ap;
}

/* Gercek IEEE 802.11 Beacon / Probe-Response IE ayristirici */
void wifi_parse_beacon(const uint8_t* frame, uint32_t len, int8_t rssi_dbm)
{
    if (frame == NULL || len < sizeof(wifi_frame_hdr_t) + sizeof(wifi_beacon_fixed_t))
        return;

    const wifi_frame_hdr_t* hdr = (const wifi_frame_hdr_t*)frame;
    uint16_t fc = hdr->frame_ctrl;
    uint8_t ftype = (uint8_t)((fc >> 2) & 0x03U);
    uint8_t stype = (uint8_t)((fc >> 4) & 0x0FU);
    if (ftype != WIFI_FTYPE_MGMT ||
        (stype != WIFI_STYPE_BEACON && stype != WIFI_STYPE_PROBE_RESP))
        return;

    const wifi_beacon_fixed_t* fix =
        (const wifi_beacon_fixed_t*)(frame + sizeof(wifi_frame_hdr_t));

    wifi_ap_t ap;
    memset(&ap, 0, sizeof(ap));
    memcpy(ap.bssid, hdr->addr3, NET_MAC_LEN);
    ap.rssi_dbm = rssi_dbm;
    ap.security = (fix->capabilities & (1U << 4)) ? WIFI_SEC_WEP : WIFI_SEC_OPEN;

    uint32_t off = (uint32_t)(sizeof(wifi_frame_hdr_t) + sizeof(wifi_beacon_fixed_t));
    while (off + 2U <= len)
    {
        uint8_t tag = frame[off++];
        uint8_t elen = frame[off++];
        if (off + elen > len)
            break;

        const uint8_t* data = frame + off;
        if (tag == WIFI_IE_SSID)
        {
            uint32_t slen = elen;
            if (slen > WIFI_SSID_MAX)
                slen = WIFI_SSID_MAX;
            memcpy(ap.ssid, data, slen);
            ap.ssid[slen] = '\0';
        }
        else if (tag == WIFI_IE_DS_PARAM && elen >= 1U)
        {
            ap.channel = data[0];
        }
        else if (tag == WIFI_IE_RSN)
        {
            ap.security = WIFI_SEC_WPA2;
        }
        else if (tag == WIFI_IE_VENDOR && elen >= 4U &&
                 data[0] == 0x00U && data[1] == 0x50U &&
                 data[2] == 0xF2U && data[3] == 0x01U)
        {
            if (ap.security < WIFI_SEC_WPA)
                ap.security = WIFI_SEC_WPA;
        }

        off += elen;
    }

    if (ap.ssid[0] != '\0')
        wifi_record_ap(&ap);
}
