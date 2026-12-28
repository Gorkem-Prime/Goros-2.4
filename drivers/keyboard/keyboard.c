#include "kernel.h"

/* GOROS 2.4 Klavye Surucusu
 * - Turkce Q duzeni (ASCII bitmap font uyumlu)
 * - AltGr (sag Alt) sembolleri: @ { [ ] } \ | ~
 * - Ctrl kisayollari: Ctrl+A (0x01), Ctrl+C (0x03), Ctrl+L (0x0C), Ctrl+V (0x16), Ctrl+X (0x18)
 * - Genisletilmis tuslar (0xE0): Ok tuslari, Home, End, Delete, PageUp, PageDown
 * - Global pano (clipboard_set / clipboard_get)
 */

#define KEYBOARD_DATA_PORT   0x60
#define KEYBOARD_STATUS_PORT 0x64
#define KEYBOARD_EVENT_QUEUE 64
#define CLIPBOARD_MAX_LEN    512

/* Turkce Q normal katman */
static const char keymap_normal[128] =
{
    0, 27, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '*', '-', '\b', '\t',
    'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', 'g', 'u', '\n', 0,
    'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', 's', 'i', '"', 0, ',',
    'z', 'x', 'c', 'v', 'b', 'n', 'm', 'o', 'c', '.', 0, '*', 0, ' ', 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    '-', 0, 0, 0, '+', 0, 0, 0, 0, 0, '<', 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
};

/* Turkce Q Shift katmani */
static const char keymap_shift[128] =
{
    0, 27, '!', '\'', '^', '+', '%', '&', '/', '(', ')', '=', '?', '_', '\b', '\t',
    'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', 'G', 'U', '\n', 0,
    'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L', 'S', 'I', 'e', 0, ';',
    'Z', 'X', 'C', 'V', 'B', 'N', 'M', 'O', 'C', ':', 0, '*', 0, ' ', 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    '-', 0, 0, 0, '+', 0, 0, 0, 0, 0, '>', 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
};

/* Turkce Q AltGr (sag Alt) katmani */
static const char keymap_altgr[128] =
{
    0, 0, 0, 0, '#', '$', 0, 0, '{', '[', ']', '}', '\\', '|', 0, 0,
    '@', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, '~', 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, '`', 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, '|', 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
};

static keyboard_event_t event_queue[KEYBOARD_EVENT_QUEUE];
static uint32_t queue_head = 0;
static uint32_t queue_tail = 0;
static uint32_t queue_count = 0;
static char character_queue[KEYBOARD_EVENT_QUEUE];
static uint32_t character_head = 0;
static uint32_t character_tail = 0;
static uint32_t character_count = 0;

static uint8_t key_pressed[128];
static uint8_t key_pressed_ext[128];
static int shift_pressed = 0;
static int ctrl_pressed = 0;
static int alt_pressed = 0;
static int altgr_pressed = 0;
static int caps_lock = 0;
static int extended_prefix = 0;

static char clipboard_buf[CLIPBOARD_MAX_LEN];

static void (*keyboard_callback)(const keyboard_event_t*) = NULL;

void clipboard_set(const char* text)
{
    if (text == NULL)
    {
        clipboard_buf[0] = '\0';
        return;
    }
    strncpy(clipboard_buf, text, sizeof(clipboard_buf) - 1);
    clipboard_buf[sizeof(clipboard_buf) - 1] = '\0';
}

const char* clipboard_get(void)
{
    return clipboard_buf;
}

static void queue_push(const keyboard_event_t* event)
{
    if (queue_count < KEYBOARD_EVENT_QUEUE)
    {
        event_queue[queue_head] = *event;
        queue_head = (queue_head + 1) % KEYBOARD_EVENT_QUEUE;
        queue_count++;
    }

    if (event->pressed && event->ascii != 0 && character_count < KEYBOARD_EVENT_QUEUE)
    {
        character_queue[character_head] = event->ascii;
        character_head = (character_head + 1) % KEYBOARD_EVENT_QUEUE;
        character_count++;
    }
}

static int character_pop(char* value)
{
    if (character_count == 0 || value == NULL)
        return 0;
    *value = character_queue[character_tail];
    character_tail = (character_tail + 1) % KEYBOARD_EVENT_QUEUE;
    character_count--;
    return 1;
}

static int queue_pop(keyboard_event_t* event)
{
    if (queue_count == 0)
        return 0;

    *event = event_queue[queue_tail];
    queue_tail = (queue_tail + 1) % KEYBOARD_EVENT_QUEUE;
    queue_count--;
    return 1;
}

static char translate_extended_key(uint8_t code)
{
    switch (code)
    {
        case 0x4B: return KEY_LEFT;
        case 0x4D: return KEY_RIGHT;
        case 0x48: return KEY_UP;
        case 0x50: return KEY_DOWN;
        case 0x47: return KEY_HOME;
        case 0x4F: return KEY_END;
        case 0x53: return KEY_DELETE;
        case 0x49: return KEY_PGUP;
        case 0x51: return KEY_PGDN;
        case 0x1C: return '\n'; /* Numpad Enter */
        case 0x35: return '/';  /* Numpad / */
        default:   return 0;
    }
}

void keyboard_process_scancode(uint8_t scancode)
{
    if (scancode == 0xE0)
    {
        extended_prefix = 1;
        return;
    }

    uint8_t extended = (uint8_t)extended_prefix;
    extended_prefix = 0;
    uint8_t released = (scancode & 0x80) != 0;
    uint8_t code = scancode & 0x7F;

    if (code < 128)
    {
        if (extended)
            key_pressed_ext[code] = released ? 0 : 1;
        else
            key_pressed[code] = released ? 0 : 1;
    }

    if (!extended && (code == 0x2A || code == 0x36))
        shift_pressed = released ? 0 : 1;
    else if (code == 0x1D)
        ctrl_pressed = released ? 0 : 1;
    else if (extended && code == 0x38)
        altgr_pressed = released ? 0 : 1;
    else if (!extended && code == 0x38)
        alt_pressed = released ? 0 : 1;
    else if (!extended && code == 0x3A && !released)
        caps_lock = !caps_lock;

    char ascii = 0;
    if (!released)
    {
        if (extended)
        {
            ascii = translate_extended_key(code);
        }
        else if (ctrl_pressed)
        {
            char base = keymap_normal[code];
            if (base >= 'a' && base <= 'z')
                ascii = (char)(base - 'a' + 1);
            else if (base >= 'A' && base <= 'Z')
                ascii = (char)(base - 'A' + 1);
        }
        else if (altgr_pressed && keymap_altgr[code] != 0)
        {
            ascii = keymap_altgr[code];
        }
        else
        {
            const char* map = (shift_pressed ^ caps_lock) ? keymap_shift : keymap_normal;
            ascii = map[code];
        }
    }

    keyboard_event_t event;
    event.scancode = code;
    event.pressed = released ? 0 : 1;
    event.shift = (uint8_t)shift_pressed;
    event.ctrl = (uint8_t)ctrl_pressed;
    event.alt = (uint8_t)(alt_pressed || altgr_pressed);
    event.extended = extended;
    event.ascii = ascii;

    queue_push(&event);

    if (keyboard_callback != NULL)
        keyboard_callback(&event);
}

static void keyboard_irq_handler(interrupt_frame_t* frame)
{
    GOROS_UNUSED(frame);

    /* PS/2 durum baytini kontrol et: AUX (bit 5) fareye aittir, calmadan cik. */
    for (uint32_t i = 0; i < 12; i++)
    {
        uint8_t status = inb(KEYBOARD_STATUS_PORT);
        if ((status & 0x01U) == 0 || (status & 0x20U) != 0)
            break;
        keyboard_process_scancode(inb(KEYBOARD_DATA_PORT));
    }
}

void keyboard_poll(void)
{
    uint64_t flags = read_rflags();
    cli();
    for (uint32_t i = 0; i < 16; i++)
    {
        uint8_t status = inb(KEYBOARD_STATUS_PORT);
        if ((status & 0x01U) == 0 || (status & 0x20U) != 0)
            break;
        keyboard_process_scancode(inb(KEYBOARD_DATA_PORT));
    }
    if (flags & (1ULL << 9)) sti();
}

int keyboard_initialize(void)
{
    memset(event_queue, 0, sizeof(event_queue));
    memset(key_pressed, 0, sizeof(key_pressed));
    memset(key_pressed_ext, 0, sizeof(key_pressed_ext));
    memset(clipboard_buf, 0, sizeof(clipboard_buf));

    queue_head = 0;
    queue_tail = 0;
    queue_count = 0;
    character_head = 0;
    character_tail = 0;
    character_count = 0;
    memset(character_queue, 0, sizeof(character_queue));
    shift_pressed = 0;
    ctrl_pressed = 0;
    alt_pressed = 0;
    altgr_pressed = 0;
    caps_lock = 0;
    extended_prefix = 0;

    interrupts_register_handler(IRQ_KEYBOARD_VECTOR, keyboard_irq_handler);
    outb(0x21, (uint8_t)(inb(0x21) & ~0x02U));
    return GOROS_OK;
}

int keyboard_get_event(keyboard_event_t* event)
{
    if (event == NULL)
        return 0;

    return queue_pop(event);
}

char keyboard_getchar(void)
{
    char value = 0;
    return character_pop(&value) ? value : 0;
}

int keyboard_is_key_pressed(uint8_t scancode)
{
    if (scancode >= 128)
        return 0;

    return key_pressed[scancode] != 0;
}

int keyboard_is_ext_key_pressed(uint8_t scancode)
{
    if (scancode >= 128)
        return 0;

    return key_pressed_ext[scancode] != 0;
}

void keyboard_get_state(uint8_t normal[128], uint8_t ext[128],
                        uint8_t* shift, uint8_t* ctrl, uint8_t* alt)
{
    if (normal != NULL)
        memcpy(normal, key_pressed, 128);
    if (ext != NULL)
        memcpy(ext, key_pressed_ext, 128);
    if (shift != NULL)
        *shift = (uint8_t)shift_pressed;
    if (ctrl != NULL)
        *ctrl = (uint8_t)ctrl_pressed;
    if (alt != NULL)
        *alt = (uint8_t)(alt_pressed || altgr_pressed);
}

void keyboard_register_callback(void (*callback)(const keyboard_event_t*))
{
    keyboard_callback = callback;
}
