#include "kernel.h"

/* GOROS PS/2 fare surucusu: IRQ12 + polling + IntelliMouse tekerlek. */

#define PS2_DATA_PORT       0x60
#define PS2_STATUS_PORT     0x64
#define PS2_COMMAND_PORT    0x64
#define MOUSE_EVENT_QUEUE   128
#define PS2_STATUS_OUTPUT   0x01
#define PS2_STATUS_INPUT    0x02
#define PS2_STATUS_AUX      0x20
#define PS2_PACKET_STANDARD 3U
#define PS2_PACKET_WHEEL    4U

static mouse_state_t mouse_state;
static mouse_event_t event_queue[MOUSE_EVENT_QUEUE];
static volatile uint32_t queue_head;
static volatile uint32_t queue_tail;
static volatile uint32_t queue_count;

static uint8_t packet[PS2_PACKET_WHEEL];
static uint32_t packet_index;
static uint32_t packet_size = PS2_PACKET_STANDARD;
static uint32_t bounds_width = 1024;
static uint32_t bounds_height = 768;
static int mouse_ready;
static uint8_t mouse_device_id;

/* VirtualBox VMMDev (0x80EE:0xCAFE) mutlak fare butunlestirme */
#define VBOX_VMMDEV_VENDOR_ID           0x80EEU
#define VBOX_VMMDEV_DEVICE_ID           0xCAFEU
#define VMMDEV_REQUEST_HEADER_VERSION   0x00010001U
#define VMMDEV_INTERFACE_VERSION        0x00010003U
#define VBOXOSTYPE_OTHER_X64            0x00010100U
#define VMMDEV_REQ_GET_MOUSE_STATUS     1U
#define VMMDEV_REQ_SET_MOUSE_STATUS     2U
#define VMMDEV_REQ_REPORT_GUEST_INFO    50U
#define VMMDEV_MOUSE_GUEST_CAN_ABSOLUTE (1U << 0)
#define VMMDEV_MOUSE_HOST_WANTS_ABS     (1U << 1)

typedef struct GOROS_PACKED
{
    uint32_t size;
    uint32_t version;
    uint32_t type;
    int32_t  rc;
    uint32_t reserved1;
    uint32_t reserved2;
} vmmdev_req_header_t;

typedef struct GOROS_PACKED
{
    vmmdev_req_header_t header;
    uint32_t interface_version;
    uint32_t os_type;
} vmmdev_req_guest_info_t;

typedef struct GOROS_PACKED
{
    vmmdev_req_header_t header;
    uint32_t mouse_features;
    int32_t  pointer_x;
    int32_t  pointer_y;
} vmmdev_req_mouse_status_t;

static uint16_t vbox_vmmdev_port;
static int vbox_mouse_present;
static int vbox_mouse_abs_active;
static vmmdev_req_guest_info_t vbox_guest_info_req GOROS_ALIGNED(16);
static vmmdev_req_mouse_status_t vbox_mouse_req GOROS_ALIGNED(16);

static int vbox_vmmdev_send(void* req)
{
    uint64_t phys = (uint64_t)(uintptr_t)req;
    if (!vbox_vmmdev_port || phys == 0 || phys > 0xFFFFFFFFULL)
        return 0;
    ((volatile vmmdev_req_header_t*)req)->rc = -1;
    __asm__ volatile("mfence" ::: "memory");
    outl(vbox_vmmdev_port, (uint32_t)phys);
    __asm__ volatile("mfence" ::: "memory");
    return ((volatile vmmdev_req_header_t*)req)->rc >= 0;
}

static int vbox_mouse_initialize(void)
{
    vbox_vmmdev_port = 0;
    vbox_mouse_present = 0;
    vbox_mouse_abs_active = 0;

    pci_device_t dev;
    if (!pci_find_device(VBOX_VMMDEV_VENDOR_ID, VBOX_VMMDEV_DEVICE_ID, &dev))
        return 0;

    uint32_t bar0 = pci_get_bar(&dev, 0);
    if ((bar0 & 1U) == 0)
        return 0;

    vbox_vmmdev_port = (uint16_t)(bar0 & ~0x3U);
    pci_enable_io_space(&dev);
    pci_enable_bus_master(&dev);

    memset(&vbox_guest_info_req, 0, sizeof(vbox_guest_info_req));
    vbox_guest_info_req.header.size = (uint32_t)sizeof(vbox_guest_info_req);
    vbox_guest_info_req.header.version = VMMDEV_REQUEST_HEADER_VERSION;
    vbox_guest_info_req.header.type = VMMDEV_REQ_REPORT_GUEST_INFO;
    vbox_guest_info_req.interface_version = VMMDEV_INTERFACE_VERSION;
    vbox_guest_info_req.os_type = VBOXOSTYPE_OTHER_X64;
    (void)vbox_vmmdev_send(&vbox_guest_info_req);

    memset(&vbox_mouse_req, 0, sizeof(vbox_mouse_req));
    vbox_mouse_req.header.size = (uint32_t)sizeof(vbox_mouse_req);
    vbox_mouse_req.header.version = VMMDEV_REQUEST_HEADER_VERSION;
    vbox_mouse_req.header.type = VMMDEV_REQ_SET_MOUSE_STATUS;
    vbox_mouse_req.mouse_features = VMMDEV_MOUSE_GUEST_CAN_ABSOLUTE;
    if (!vbox_vmmdev_send(&vbox_mouse_req))
    {
        vbox_vmmdev_port = 0;
        return 0;
    }

    vbox_mouse_present = 1;
    vbox_mouse_abs_active = 1;
    log_info("VirtualBox VMMDev mutlak fare butunlestirme etkin (IO=0x%x)", vbox_vmmdev_port);
    return 1;
}

static int ps2_wait_input_clear(void)
{
    for (uint32_t i = 0; i < 200000; i++)
    {
        if ((inb(PS2_STATUS_PORT) & PS2_STATUS_INPUT) == 0)
            return 1;
        cpu_relax();
    }
    return 0;
}

static int ps2_wait_output_full(void)
{
    for (uint32_t i = 0; i < 200000; i++)
    {
        if ((inb(PS2_STATUS_PORT) & PS2_STATUS_OUTPUT) != 0)
            return 1;
        cpu_relax();
    }
    return 0;
}

static int ps2_write_command(uint8_t command)
{
    if (!ps2_wait_input_clear()) return 0;
    outb(PS2_COMMAND_PORT, command);
    io_wait();
    return 1;
}

static int ps2_write_data(uint8_t data)
{
    if (!ps2_wait_input_clear()) return 0;
    outb(PS2_DATA_PORT, data);
    io_wait();
    return 1;
}

static void ps2_flush_output(void)
{
    for (uint32_t i = 0; i < 32; i++)
    {
        if ((inb(PS2_STATUS_PORT) & PS2_STATUS_OUTPUT) == 0) break;
        (void)inb(PS2_DATA_PORT);
    }
}

static int ps2_read_aux(uint8_t* value)
{
    if (value == NULL) return 0;
    for (uint32_t i = 0; i < 200000; i++)
    {
        uint8_t status = inb(PS2_STATUS_PORT);
        if (status & PS2_STATUS_OUTPUT)
        {
            uint8_t data = inb(PS2_DATA_PORT);
            if (status & PS2_STATUS_AUX)
            {
                *value = data;
                return 1;
            }
        }
        cpu_relax();
    }
    return 0;
}

static int mouse_send(uint8_t value)
{
    for (uint32_t attempt = 0; attempt < 3; attempt++)
    {
        if (!ps2_write_command(0xD4) || !ps2_write_data(value)) return 0;
        for (uint32_t r = 0; r < 4; r++)
        {
            uint8_t response = 0;
            if (!ps2_read_aux(&response)) break;
            if (response == 0xFA) return 1;
            if (response == 0xFE) break; /* resend */
        }
    }
    return 0;
}

static int mouse_set_sample_rate(uint8_t rate)
{
    return mouse_send(0xF3) && mouse_send(rate);
}

static int mouse_query_device_id(uint8_t* out_id)
{
    uint8_t id = 0;
    if (!mouse_send(0xF2) || !ps2_read_aux(&id)) return 0;
    if (out_id != NULL) *out_id = id;
    return 1;
}

static void mouse_queue_push(const mouse_event_t* event)
{
    if (queue_count >= MOUSE_EVENT_QUEUE)
    {
        /* Kuyruk doluysa tiklama olayini kaybetmemek icin once hareket olayini at. */
        if (event->button_changed == 0 && event_queue[queue_tail].button_changed != 0)
            return;
        queue_tail = (queue_tail + 1U) % MOUSE_EVENT_QUEUE;
        queue_count--;
    }
    event_queue[queue_head] = *event;
    __asm__ volatile("" ::: "memory");
    queue_head = (queue_head + 1U) % MOUSE_EVENT_QUEUE;
    queue_count++;
}

static int32_t mouse_clamp(int32_t value, int32_t maximum)
{
    if (value < 0 || maximum <= 0) return 0;
    if (value >= maximum) return maximum - 1;
    return value;
}

/* dx/dy ekran yonundedir: +dx saga, +dy asagi, +wheel yukari. */
static void mouse_apply_input(int32_t dx, int32_t dy, uint8_t buttons, int8_t wheel)
{
    int32_t old_x = mouse_state.x;
    int32_t old_y = mouse_state.y;
    uint8_t old_buttons = mouse_state.buttons;

    mouse_state.x = mouse_clamp(old_x + dx, (int32_t)bounds_width);
    mouse_state.y = mouse_clamp(old_y + dy, (int32_t)bounds_height);
    mouse_state.buttons = buttons;
    mouse_state.wheel = wheel;

    mouse_event_t event;
    event.dx = mouse_state.x - old_x;
    event.dy = mouse_state.y - old_y;
    event.x = mouse_state.x;
    event.y = mouse_state.y;
    event.buttons = buttons;
    event.button_changed = (uint8_t)(old_buttons ^ buttons);
    event.wheel = wheel;

    if (event.dx != 0 || event.dy != 0 || event.button_changed != 0 || wheel != 0)
        mouse_queue_push(&event);
}

/* USB HID suruculeri de ayni olay kuyrugunu kullanir. */
void mouse_submit_event(int32_t dx, int32_t dy, uint8_t buttons, int8_t wheel)
{
    uint64_t flags = read_rflags();
    cli();
    mouse_apply_input(dx, dy, buttons, wheel);
    if (flags & (1ULL << 9)) sti();
}

static void mouse_process_byte(uint8_t data)
{
    /* Paket baslangic baytinda bit 3 set olmalidir; hizalamayi kayip veride koru. */
    if (packet_index == 0 && (data & 0x08U) == 0) return;

    packet[packet_index++] = data;
    if (packet_index < packet_size) return;
    packet_index = 0;

    int32_t dx = (int32_t)(int8_t)packet[1];
    int32_t dy = -(int32_t)(int8_t)packet[2];
    if (packet[0] & 0xC0U) { dx = 0; dy = 0; } /* Overflow durumunda tusu kaybetme */
    uint8_t buttons = packet[0] & 0x07U;
    int8_t wheel = 0;

    if (packet_size == PS2_PACKET_WHEEL)
    {
        int8_t raw = (int8_t)(packet[3] & 0x0FU);
        if (raw & 0x08) raw = (int8_t)(raw - 16);
        /* Uygulama katmaninda pozitif deger yukari kaydirma anlamina gelir. */
        wheel = (int8_t)-raw;

        /* IntelliMouse Explorer ID=4: 4. ve 5. tuslar ek bayt bitleridir. */
        if (mouse_device_id == 4U)
        {
            if (packet[3] & 0x10U) buttons |= 0x08U;
            if (packet[3] & 0x20U) buttons |= 0x10U;
        }
    }

    if (vbox_mouse_abs_active)
        dx = dy = 0; /* Konum VMMDev'den mutlak olarak gelir; PS/2 tik ve tekerlegi tasir. */

    mouse_apply_input(dx, dy, buttons, wheel);
}

static void mouse_irq_handler(interrupt_frame_t* frame)
{
    GOROS_UNUSED(frame);
    /* Bazi denetleyiciler tek IRQ'da birkac bayt teslim eder. */
    for (uint32_t i = 0; i < 12; i++)
    {
        uint8_t status = inb(PS2_STATUS_PORT);
        if ((status & (PS2_STATUS_OUTPUT | PS2_STATUS_AUX)) !=
            (PS2_STATUS_OUTPUT | PS2_STATUS_AUX)) break;
        mouse_process_byte(inb(PS2_DATA_PORT));
    }
}

int mouse_initialize(void)
{
    memset(&mouse_state, 0, sizeof(mouse_state));
    memset(event_queue, 0, sizeof(event_queue));
    memset(packet, 0, sizeof(packet));
    queue_head = queue_tail = queue_count = 0;
    packet_index = 0;
    packet_size = PS2_PACKET_STANDARD;
    mouse_device_id = 0;
    mouse_ready = 0;
    mouse_state.x = (int32_t)(bounds_width / 2U);
    mouse_state.y = (int32_t)(bounds_height / 2U);

    /* VirtualBox VMMDev mutlak fare butunlestirmesini PS/2'den ONCE baslat;
     * boylece PS/2 zaman asimi olursa bile Fare Butunlestirmesi aktif olur. */
    int vbox_ok = vbox_mouse_initialize();

    uint64_t saved_flags = read_rflags();
    cli();

    if (!ps2_write_command(0xAD) || !ps2_write_command(0xA7))
    {
        (void)ps2_write_command(0xAE);
        if (saved_flags & (1ULL << 9)) sti();
        if (vbox_ok) { mouse_ready = 1; return GOROS_OK; }
        return GOROS_ERR_IO;
    }
    ps2_flush_output();

    if (!ps2_write_command(0x20) || !ps2_wait_output_full())
    {
        (void)ps2_write_command(0xAE);
        if (saved_flags & (1ULL << 9)) sti();
        if (vbox_ok) { mouse_ready = 1; return GOROS_OK; }
        return GOROS_ERR_IO;
    }
    uint8_t config = inb(PS2_DATA_PORT);
    config &= (uint8_t)~0x03U;
    config |= 0x40U;             /* Set 1 translation */
    config |= 0x30U;             /* Disable clocks temporarily */
    if (!ps2_write_command(0x60) || !ps2_write_data(config))
    {
        (void)ps2_write_command(0xAE);
        if (saved_flags & (1ULL << 9)) sti();
        if (vbox_ok) { mouse_ready = 1; return GOROS_OK; }
        return GOROS_ERR_IO;
    }

    if (!ps2_write_command(0xA8) || !ps2_write_command(0x20) || !ps2_wait_output_full())
    {
        (void)ps2_write_command(0xAE);
        if (saved_flags & (1ULL << 9)) sti();
        if (vbox_ok) { mouse_ready = 1; return GOROS_OK; }
        return GOROS_ERR_IO;
    }
    config = inb(PS2_DATA_PORT);
    config |= 0x41U;             /* Set 1 translation + IRQ1 keyboard */
    config &= (uint8_t)~0x02U;   /* IRQ12 until setup is complete */
    config &= (uint8_t)~0x30U;   /* Enable keyboard and auxiliary clocks */
    if (!ps2_write_command(0x60) || !ps2_write_data(config) || !ps2_write_command(0xAE))
    {
        (void)ps2_write_command(0xAE);
        if (saved_flags & (1ULL << 9)) sti();
        if (vbox_ok) { mouse_ready = 1; return GOROS_OK; }
        return GOROS_ERR_IO;
    }

    if (!mouse_send(0xF6))
        log_warn("PS/2 fare 0xF6 yanit vermedi; varsayilan modda devam ediliyor");

    /* IntelliMouse negotiation: sample-rate signature 200,100,80 -> ID 3/4. */
    if (mouse_set_sample_rate(200) && mouse_set_sample_rate(100) &&
        mouse_set_sample_rate(80))
    {
        uint8_t id = 0;
        if (mouse_query_device_id(&id) && (id == 3U || id == 4U))
        {
            mouse_device_id = id;
            packet_size = PS2_PACKET_WHEEL;
        }
    }

    ps2_flush_output();

    /* ID 0/3/4 cihazlarinda raporlama modunu ac. */
    if (!mouse_send(0xF4))
        log_warn("PS/2 fare 0xF4 ACK alinamadi; polling+IRQ12 yine de etkinlestiriliyor");

    ps2_flush_output();

    interrupts_register_handler(IRQ_MOUSE_VECTOR, mouse_irq_handler);
    config |= 0x43U;             /* Set 1 translation + IRQ1 + IRQ12 */
    config &= (uint8_t)~0x30U;   /* Both clocks enabled */
    if (!ps2_write_command(0x60) || !ps2_write_data(config))
    {
        interrupts_unregister_handler(IRQ_MOUSE_VECTOR);
        (void)ps2_write_command(0xAE);
        if (saved_flags & (1ULL << 9)) sti();
        if (vbox_ok) { mouse_ready = 1; return GOROS_OK; }
        return GOROS_ERR_IO;
    }

    /* 8259 PIC: IRQ1 (klavye), IRQ2 (cascade) ve IRQ12 (PS/2 fare) hatlarini kesin olarak ac. */
    outb(0x21, (uint8_t)(inb(0x21) & ~0x06U));
    outb(0xA1, (uint8_t)(inb(0xA1) & ~0x10U));

    mouse_ready = 1;
    if (saved_flags & (1ULL << 9)) sti();
    log_info("PS/2 fare etkin: IRQ12 + polling, paket=%u bayt, ID=%u, wheel=%s, vbox_abs=%s",
             packet_size, mouse_device_id, packet_size == 4U ? "aktif" : "kapali",
             vbox_mouse_present ? "aktif" : "yok");
    return GOROS_OK;
}

static void vbox_mouse_poll_locked(void)
{
    if (!vbox_mouse_present || !vbox_vmmdev_port)
        return;

    vbox_mouse_req.header.size = (uint32_t)sizeof(vbox_mouse_req);
    vbox_mouse_req.header.version = VMMDEV_REQUEST_HEADER_VERSION;
    vbox_mouse_req.header.type = VMMDEV_REQ_GET_MOUSE_STATUS;
    vbox_mouse_req.header.rc = 0;
    vbox_mouse_req.mouse_features = 0;
    vbox_mouse_req.pointer_x = 0;
    vbox_mouse_req.pointer_y = 0;

    if (!vbox_vmmdev_send(&vbox_mouse_req))
        return;

    if ((vbox_mouse_req.mouse_features & VMMDEV_MOUSE_HOST_WANTS_ABS) == 0)
    {
        vbox_mouse_abs_active = 0;
        return;
    }

    vbox_mouse_abs_active = 1;
    int32_t raw_x = vbox_mouse_req.pointer_x;
    int32_t raw_y = vbox_mouse_req.pointer_y;
    if (raw_x < 0) raw_x = 0;
    if (raw_y < 0) raw_y = 0;
    if (raw_x > 65535) raw_x = 65535;
    if (raw_y > 65535) raw_y = 65535;

    int32_t target_x = (int32_t)(((uint32_t)raw_x * bounds_width) / 65536U);
    int32_t target_y = (int32_t)(((uint32_t)raw_y * bounds_height) / 65536U);
    int32_t dx = target_x - mouse_state.x;
    int32_t dy = target_y - mouse_state.y;
    if (dx != 0 || dy != 0)
        mouse_apply_input(dx, dy, mouse_state.buttons, 0);
}

/* 8042 cikti tamponunda kalan HEM klavye HEM fare baytlarini bosalt (deadlock onleme). */
void mouse_poll(void)
{
    uint64_t flags = read_rflags();
    cli();
    for (uint32_t i = 0; i < 32; i++)
    {
        uint8_t status = inb(PS2_STATUS_PORT);
        if ((status & PS2_STATUS_OUTPUT) == 0)
            break;
        uint8_t data = inb(PS2_DATA_PORT);
        if (status & PS2_STATUS_AUX)
        {
            if (mouse_ready)
                mouse_process_byte(data);
        }
        else
        {
            keyboard_process_scancode(data);
        }
    }
    if (mouse_ready)
        vbox_mouse_poll_locked();
    if (flags & (1ULL << 9)) sti();
}

void mouse_get_state(mouse_state_t* state)
{
    if (state == NULL) return;
    uint64_t flags = read_rflags();
    cli();
    *state = mouse_state;
    if (flags & (1ULL << 9)) sti();
}

int mouse_get_event(mouse_event_t* event)
{
    if (event == NULL) return 0;
    uint64_t flags = read_rflags();
    cli();
    if (queue_count == 0)
    {
        if (flags & (1ULL << 9)) sti();
        return 0;
    }
    *event = event_queue[queue_tail];
    queue_tail = (queue_tail + 1U) % MOUSE_EVENT_QUEUE;
    queue_count--;
    if (flags & (1ULL << 9)) sti();
    return 1;
}

void mouse_set_bounds(uint32_t width, uint32_t height)
{
    if (width == 0 || height == 0) return;
    uint64_t flags = read_rflags();
    cli();
    bounds_width = width;
    bounds_height = height;
    mouse_state.x = mouse_clamp(mouse_state.x, (int32_t)width);
    mouse_state.y = mouse_clamp(mouse_state.y, (int32_t)height);
    if (flags & (1ULL << 9)) sti();
}

int mouse_is_ready(void)
{
    return mouse_ready;
}
