#include "kernel.h"
#include "usb.h"

/* GOROS USB Alt Sistemi ve HID Boot Protocol Dekoderi */

static usb_controller_info_t active_ctrl;
static int usb_ready = 0;
static uint8_t prev_keys[6];

static const char hid_to_ascii_lower[58] =
{
    0, 0, 0, 0,
    'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h', 'i', 'j', 'k', 'l', 'm',
    'n', 'o', 'p', 'q', 'r', 's', 't', 'u', 'v', 'w', 'x', 'y', 'z',
    '1', '2', '3', '4', '5', '6', '7', '8', '9', '0',
    '\n', 27, '\b', '\t', ' ', '-', '=', '[', ']', '\\', 0, ';', '\'', '`', ',', '.', '/'
};

int usb_initialize(void)
{
    memset(&active_ctrl, 0, sizeof(active_ctrl));
    memset(prev_keys, 0, sizeof(prev_keys));
    usb_ready = 0;

    if (xhci_initialize() == GOROS_OK)
    {
        active_ctrl = *xhci_get_info();
        usb_ready = 1;
        return GOROS_OK;
    }

    if (uhci_initialize() == GOROS_OK)
    {
        active_ctrl = *uhci_get_info();
        usb_ready = 1;
        return GOROS_OK;
    }

    log_debug("USB: UHCI/xHCI denetleyici bulunamadi; PS/2 girisi kullanilacak");
    return GOROS_ERR_NOT_FOUND;
}

void usb_poll(void)
{
    if (!usb_ready)
        return;

    if (active_ctrl.type == USB_CTRL_XHCI)
        xhci_poll();
    else if (active_ctrl.type == USB_CTRL_UHCI)
        uhci_poll();
}

int usb_is_ready(void)
{
    return usb_ready;
}

const usb_controller_info_t* usb_get_controller_info(void)
{
    return &active_ctrl;
}

void usb_hid_process_kbd_report(const usb_hid_kbd_report_t* report)
{
    if (report == NULL)
        return;

    int shift = (report->modifiers & 0x22U) != 0; /* LShift / RShift */

    for (uint32_t i = 0; i < 6; i++)
    {
        uint8_t usage = report->keys[i];
        if (usage == 0 || usage >= GOROS_ARRAY_SIZE(hid_to_ascii_lower))
            continue;

        int was_down = 0;
        for (uint32_t j = 0; j < 6; j++)
        {
            if (prev_keys[j] == usage)
            {
                was_down = 1;
                break;
            }
        }

        if (!was_down)
        {
            char c = hid_to_ascii_lower[usage];
            if (shift && c >= 'a' && c <= 'z')
                c = (char)(c - 32);
            if (c != 0)
                graphics_console_putc(c);
        }
    }

    memcpy(prev_keys, report->keys, 6);
}

void usb_hid_process_mouse_report(const usb_hid_mouse_report_t* report)
{
    if (report == NULL)
        return;

    /* USB HID ve PS/2 ayni olay kuyruguna girer; tekerlek artik atilmaz. */
    mouse_submit_event((int32_t)report->dx, (int32_t)report->dy,
                       report->buttons, report->wheel);
}
