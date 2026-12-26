#include "kernel.h"

/* GOROS Aero temasi: Windows 7 benzeri mavi/cam arayuzu. */

static theme_mode_t current_mode = THEME_MODE_LIGHT;

static const goros_theme_t dark_theme =
{
    .desktop_background   = 0xFF101B31,
    .desktop_secondary    = 0xFF1A2B49,
    .window_background    = 0xFF1B2433,
    .window_border        = 0xFF31425C,
    .window_border_active = 0xFF66B8F4,
    .titlebar_background  = 0xFF30435C,
    .titlebar_active      = 0xFF286AA8,
    .titlebar_text        = 0xFFF5FAFF,
    .text                 = 0xFFEAF2FC,
    .text_dim             = 0xFFAABAD0,
    .accent               = 0xFF55A9E8,
    .taskbar_background   = 0xD91A3555,
    .taskbar_text         = 0xFFF5FAFF,
    .taskbar_active       = 0xFF285C8D,
    .button_background    = 0xFF30435C,
    .button_hover         = 0xFF3E5D7D,
    .button_pressed       = 0xFF1F4F7A,
    .border               = 0xFF506783,
    .shadow               = 0x99030A16,
    .error                = 0xFFE5484D,
    .success              = 0xFF30A46C,
    .warning              = 0xFFF5A524,
    .cursor               = 0xFFFFFFFF,
    .selection            = 0xFF315F91
};

static const goros_theme_t light_theme =
{
    .desktop_background   = 0xFF0D4B86,
    .desktop_secondary    = 0xFFB8D9F4,
    .window_background    = 0xFFF4F8FC,
    .window_border         = 0xFF7899B6,
    .window_border_active  = 0xFF4D8FC6,
    .titlebar_background   = 0xFFB8D8EE,
    .titlebar_active       = 0xFF6AA4D0,
    .titlebar_text         = 0xFF102D49,
    .text                  = 0xFF1B2D40,
    .text_dim              = 0xFF627B91,
    .accent                = 0xFF2678B9,
    .taskbar_background    = 0xD92C5D86,
    .taskbar_text          = 0xFFF7FBFF,
    .taskbar_active        = 0xFF397EAF,
    .button_background     = 0xFFE2EDF6,
    .button_hover          = 0xFFC7E2F7,
    .button_pressed        = 0xFF9CC8E9,
    .border                = 0xFF9DB4C9,
    .shadow                = 0x88071324,
    .error                 = 0xFFC62A2F,
    .success               = 0xFF18794E,
    .warning               = 0xFFAD5700,
    .cursor                = 0xFF111111,
    .selection             = 0xFFB8D9F4
};

void theme_initialize(void)
{
    const char* mode = config_get("system.theme", "light");
    current_mode = (mode != NULL && strcmp(mode, "dark") == 0)
                       ? THEME_MODE_DARK
                       : THEME_MODE_LIGHT;
}

const goros_theme_t* theme_get(void)
{
    return (current_mode == THEME_MODE_LIGHT) ? &light_theme : &dark_theme;
}

void theme_set_mode(theme_mode_t mode)
{
    current_mode = (mode == THEME_MODE_LIGHT) ? THEME_MODE_LIGHT : THEME_MODE_DARK;
    config_set("system.theme", (current_mode == THEME_MODE_LIGHT) ? "light" : "dark");
    desktop_invalidate_background();
    compositor_invalidate();
}

theme_mode_t theme_get_mode(void)
{
    return current_mode;
}
