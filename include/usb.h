#ifndef GOROS_USB_H
#define GOROS_USB_H

#include "types.h"

/* GOROS USB Denetleyici ve HID (Klavye / Fare) Arayuzu */

typedef enum
{
    USB_CTRL_NONE = 0,
    USB_CTRL_UHCI,
    USB_CTRL_OHCI,
    USB_CTRL_EHCI,
    USB_CTRL_XHCI
} usb_controller_type_t;

typedef struct
{
    usb_controller_type_t type;
    const char* name;
    int      present;
    uint32_t base_addr;
    uint64_t mmio_base;
    uint8_t  irq;
    uint8_t  port_count;
    uint8_t  connected_ports;
} usb_controller_info_t;

/* USB HID Boot Protocol Raporlari */
typedef struct GOROS_PACKED
{
    uint8_t modifiers;
    uint8_t reserved;
    uint8_t keys[6];
} usb_hid_kbd_report_t;

typedef struct GOROS_PACKED
{
    uint8_t buttons;
    int8_t  dx;
    int8_t  dy;
    int8_t  wheel;
} usb_hid_mouse_report_t;

/* USB alt sistemi (drivers/usb/usb_hid.c) */
int  usb_initialize(void);
void usb_poll(void);
int  usb_is_ready(void);
const usb_controller_info_t* usb_get_controller_info(void);
void usb_hid_process_kbd_report(const usb_hid_kbd_report_t* report);
void usb_hid_process_mouse_report(const usb_hid_mouse_report_t* report);

/* UHCI ve xHCI suruculeri */
int  uhci_initialize(void);
int  uhci_is_present(void);
void uhci_poll(void);
const usb_controller_info_t* uhci_get_info(void);

int  xhci_initialize(void);
int  xhci_is_present(void);
void xhci_poll(void);
const usb_controller_info_t* xhci_get_info(void);

#endif /* GOROS_USB_H */
