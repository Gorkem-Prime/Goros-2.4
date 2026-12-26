#include "kernel.h"
#include "net.h"

/* GOROS lwIP Entegrasyon Koprusu (netif / sys_arch uyumluluk katmani)
 *
 * Gercek lwIP kaynaklari projeye eklendiginde bu dosya netif->linkoutput,
 * netif->input ve sys_now() fonksiyonlarini dogrudan GOROS cekirdegine baglar.
 */

static int lwip_ready = 0;

int lwip_goros_init(void)
{
    const net_device_t* dev = net_get_device();
    if (!dev->present)
        return GOROS_ERR_NOT_FOUND;

    lwip_ready = 1;
    log_debug("lwIP koprusu hazir (netif=%s, sys_now=scheduler_get_ticks)", dev->name);
    return GOROS_OK;
}

void lwip_goros_input(const void* frame, uint32_t length)
{
    if (!lwip_ready || frame == NULL || length == 0)
        return;

    /* lwIP eklendiginde pbuf olusturulup netif->input(p, &netif) cagirilir */
    GOROS_UNUSED(frame);
    GOROS_UNUSED(length);
}

int lwip_goros_linkoutput(const void* frame, uint32_t length)
{
    const net_device_t* dev = net_get_device();
    if (!dev->present || dev->transmit == NULL)
        return GOROS_ERR_IO;

    return dev->transmit(frame, length);
}

uint32_t lwip_goros_sys_now(void)
{
    return (uint32_t)scheduler_get_ticks();
}
