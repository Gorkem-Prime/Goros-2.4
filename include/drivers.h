#ifndef GOROS_DRIVERS_H
#define GOROS_DRIVERS_H

#include "types.h"

/* PCI */

typedef struct
{
    uint8_t bus;
    uint8_t slot;
    uint8_t function;
    uint16_t vendor_id;
    uint16_t device_id;
    uint8_t class_code;
    uint8_t subclass;
    uint8_t prog_if;
    uint8_t revision;
} pci_device_t;

void pci_initialize(void);
uint32_t pci_read32(uint8_t bus, uint8_t slot, uint8_t function, uint8_t offset);
uint16_t pci_read16(uint8_t bus, uint8_t slot, uint8_t function, uint8_t offset);
uint8_t pci_read8(uint8_t bus, uint8_t slot, uint8_t function, uint8_t offset);
void pci_write32(uint8_t bus, uint8_t slot, uint8_t function, uint8_t offset, uint32_t value);
void pci_write16(uint8_t bus, uint8_t slot, uint8_t function, uint8_t offset, uint16_t value);
void pci_write8(uint8_t bus, uint8_t slot, uint8_t function, uint8_t offset, uint8_t value);
int pci_find_device(uint16_t vendor_id, uint16_t device_id, pci_device_t* out);
int pci_find_class(uint8_t class_code, uint8_t subclass, uint8_t prog_if, pci_device_t* out);
uint32_t pci_get_bar(const pci_device_t* device, uint8_t bar_index);
uint64_t pci_get_bar64(const pci_device_t* device, uint8_t bar_index);
void pci_enable_bus_master(const pci_device_t* device);
void pci_enable_memory_space(const pci_device_t* device);
void pci_enable_io_space(const pci_device_t* device);

/* ACPI */

int acpi_initialize(void);
int acpi_is_available(void);
int acpi_shutdown(void);
int acpi_reboot(void);
uint32_t acpi_get_cpu_count(void);

/* HAL */

typedef enum
{
    HAL_DEVICE_UNKNOWN = 0,
    HAL_DEVICE_DISPLAY,
    HAL_DEVICE_INPUT,
    HAL_DEVICE_STORAGE,
    HAL_DEVICE_AUDIO,
    HAL_DEVICE_NETWORK,
    HAL_DEVICE_TYPE_MAX
} hal_device_type_t;

typedef struct
{
    const char* name;
    hal_device_type_t type;
    uint64_t base_address;
    uint8_t irq;
    uint8_t present;
    uint32_t flags;
} hal_device_t;

void hal_initialize(void);
int hal_register_device(const hal_device_t* device);
const hal_device_t* hal_get_device(uint32_t index);
const hal_device_t* hal_find_device(hal_device_type_t type);
uint32_t hal_get_device_count(void);
uint64_t hal_get_uptime_ms(void);
void hal_cpu_halt(void);
void hal_system_reboot(void);
void hal_system_shutdown(void);

/* Seri konsol (COM1) */

void serial_initialize(void);
void serial_putc(char c);

/* Framebuffer */

typedef struct
{
    uint64_t address;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint32_t bpp;
    uint64_t size;
    uint8_t ready;
} framebuffer_info_t;

int framebuffer_initialize(uint64_t address, uint32_t width, uint32_t height,
                           uint32_t pitch, uint32_t bpp);
int framebuffer_initialize_qemu(void);
int framebuffer_initialize_ramfb(void);
int framebuffer_set_mode(uint32_t width, uint32_t height);
int framebuffer_can_set_mode(uint32_t width, uint32_t height);
const char* framebuffer_get_backend_name(void);
int framebuffer_is_ready(void);
const framebuffer_info_t* framebuffer_get_info(void);
void framebuffer_clear(uint32_t color);
void framebuffer_put_pixel(uint32_t x, uint32_t y, uint32_t color);
uint32_t framebuffer_get_pixel(uint32_t x, uint32_t y);
void framebuffer_fill_rect(uint32_t x, uint32_t y, uint32_t width,
                           uint32_t height, uint32_t color);
void framebuffer_flush(void);
void framebuffer_flush_rect(int32_t x, int32_t y, uint32_t width, uint32_t height);
void framebuffer_capture_background(void);
int framebuffer_restore_background(void);
void framebuffer_invalidate_background(void);
void framebuffer_capture_composed(void);
int framebuffer_restore_composed(void);
int framebuffer_restore_composed_rect(int32_t x, int32_t y, uint32_t width, uint32_t height);

/* Graphics */

int graphics_initialize(void);
uint32_t graphics_width(void);
uint32_t graphics_height(void);
int graphics_set_scale(uint32_t percent);
uint32_t graphics_get_scale(void);
int32_t graphics_to_logical_x(int32_t physical_x);
int32_t graphics_to_logical_y(int32_t physical_y);
void graphics_clear(uint32_t color);
void graphics_draw_pixel(int32_t x, int32_t y, uint32_t color);
void graphics_fill_rect(int32_t x, int32_t y, uint32_t width,
                        uint32_t height, uint32_t color);
void graphics_blend_rect(int32_t x, int32_t y, uint32_t width,
                         uint32_t height, uint32_t color);
void graphics_draw_rect(int32_t x, int32_t y, uint32_t width,
                        uint32_t height, uint32_t color);
void graphics_draw_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint32_t color);
void graphics_draw_char(int32_t x, int32_t y, char c, uint32_t fg, uint32_t bg,
                        uint32_t scale);
void graphics_draw_string(int32_t x, int32_t y, const char* text,
                          uint32_t fg, uint32_t bg, uint32_t scale);
void graphics_console_clear(void);
void graphics_console_putc(char c);
void graphics_console_puts(const char* text);
void graphics_console_set_color(uint32_t fg, uint32_t bg);

/* Keyboard */

typedef struct
{
    uint8_t scancode;
    uint8_t pressed;
    uint8_t shift;
    uint8_t ctrl;
    uint8_t alt;
    uint8_t extended; /* E0 prefix: arrow keys, Windows keys, etc. */
    char ascii;
} keyboard_event_t;

/* Ozel/yon tuslari (event.ascii icinde tasinir) */
#define KEY_LEFT    ((char)0x80)
#define KEY_RIGHT   ((char)0x81)
#define KEY_UP      ((char)0x82)
#define KEY_DOWN    ((char)0x83)
#define KEY_HOME    ((char)0x84)
#define KEY_END     ((char)0x85)
#define KEY_DELETE  ((char)0x86)
#define KEY_PGUP    ((char)0x87)
#define KEY_PGDN    ((char)0x88)

int keyboard_initialize(void);
void keyboard_process_scancode(uint8_t scancode);
void keyboard_poll(void);
int keyboard_get_event(keyboard_event_t* event);
char keyboard_getchar(void);
int keyboard_is_key_pressed(uint8_t scancode);
int keyboard_is_ext_key_pressed(uint8_t scancode);
void keyboard_get_state(uint8_t normal[128], uint8_t ext[128],
                        uint8_t* shift, uint8_t* ctrl, uint8_t* alt);
void keyboard_register_callback(void (*callback)(const keyboard_event_t*));

/* Global pano (Ctrl+C / Ctrl+X / Ctrl+V) */
void clipboard_set(const char* text);
const char* clipboard_get(void);

/* Mouse */

#define MOUSE_BUTTON_LEFT   0x01
#define MOUSE_BUTTON_RIGHT  0x02
#define MOUSE_BUTTON_MIDDLE 0x04

typedef struct
{
    int32_t x;
    int32_t y;
    uint8_t buttons;
    int8_t wheel;
} mouse_state_t;

typedef struct
{
    int32_t dx;
    int32_t dy;
    int32_t x;
    int32_t y;
    uint8_t buttons;
    uint8_t button_changed;
    int8_t wheel;
} mouse_event_t;

int mouse_initialize(void);
void mouse_get_state(mouse_state_t* state);
int mouse_get_event(mouse_event_t* event);
void mouse_poll(void);
/* Shared PS/2/USB mouse input: +dy moves down, positive wheel scrolls up. */
void mouse_submit_event(int32_t dx, int32_t dy, uint8_t buttons, int8_t wheel);
int mouse_is_ready(void);
void mouse_set_bounds(uint32_t width, uint32_t height);

/* Audio */

int audio_initialize(void);
int audio_is_initialized(void);
void audio_beep(uint32_t frequency, uint32_t duration_ms);
void audio_stop(void);
int audio_play_boot_wav(void);
int audio_play_wav_memory(const uint8_t* wav, size_t length);
void audio_tick(void);
int audio_play_notification(void);
int audio_play_error(void);
int audio_play_usb_connect(void);
int audio_play_usb_disconnect(void);
const char* audio_get_backend_name(void);
void audio_set_volume(uint8_t volume);
uint8_t audio_get_volume(void);
void audio_set_muted(int muted);
int audio_is_muted(void);

/* ATA */

int ata_initialize(void);
int ata_is_present(void);
uint32_t ata_get_sector_count(void);
int ata_read_sectors(uint32_t lba, uint8_t count, void* buffer);
int ata_write_sectors(uint32_t lba, uint8_t count, const void* buffer);

/* AHCI */

int ahci_initialize(void);
int ahci_is_present(void);
uint32_t ahci_get_sector_count(void);
int ahci_read_sectors(uint64_t lba, uint32_t count, void* buffer);
int ahci_write_sectors(uint64_t lba, uint32_t count, const void* buffer);

#endif /* GOROS_DRIVERS_H */
