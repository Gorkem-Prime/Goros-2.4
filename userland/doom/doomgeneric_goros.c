#include "../user_syscall.h"
#include <stdint.h>
#include <stddef.h>

/* GOROS 2.4 - doomgeneric Platform Katmani
 *
 * Ring 3 uzerinde int 0x80 sistem cagrilarini kullanarak:
 *   - Framebuffer sorgulama ve blit (SYS_FB_INFO / SYS_FB_BLIT)
 *   - Gercek zamanli basili tus + ok tuslari + fare (SYS_INPUT_STATE)
 *   - Yedek karakter okuma (SYS_READ)
 *   - Ses efektleri (SYS_AUDIO_BEEP)
 *   - Zamanlama (SYS_UPTIME / SYS_SLEEP)
 * saglar.
 */

#define GOROS_DG_RESX 640
#define GOROS_DG_RESY 400

uint32_t* DG_ScreenBuffer = NULL;
static uint32_t dg_static_fb[GOROS_DG_RESX * GOROS_DG_RESY];
static goros_fb_user_info_t dg_fb_info;
static int dg_initialized = 0;

void DG_Init(void)
{
    if (dg_initialized)
        return;

    DG_ScreenBuffer = dg_static_fb;
    for (uint32_t i = 0; i < GOROS_DG_RESX * GOROS_DG_RESY; i++)
        dg_static_fb[i] = 0xFF000000U;

    dg_fb_info.width  = GOROS_DG_RESX;
    dg_fb_info.height = GOROS_DG_RESY;
    dg_fb_info.pitch  = GOROS_DG_RESX * 4U;
    dg_fb_info.bpp    = 32;
    sys_fb_info(&dg_fb_info);

    dg_initialized = 1;
}

void DG_DrawFrame(void)
{
    if (!dg_initialized || DG_ScreenBuffer == NULL)
        return;

    sys_fb_blit(DG_ScreenBuffer, GOROS_DG_RESX, GOROS_DG_RESY);
}

void DG_SleepMs(uint32_t ms)
{
    if (ms > 0)
        sys_sleep((uint64_t)ms);
}

uint32_t DG_GetTicksMs(void)
{
    return (uint32_t)sys_uptime();
}

int DG_GetKey(int* pressed, unsigned char* key)
{
    char ch = 0;
    int64_t n = sys_read(&ch, 1);
    if (n <= 0 || ch == 0)
        return 0;

    if (pressed != NULL)
        *pressed = 1;
    if (key != NULL)
        *key = (unsigned char)ch;
    return 1;
}

int DG_PollInput(goros_input_state_t* out)
{
    if (out == NULL)
        return 0;
    return (sys_input_state(out) == 0) ? 1 : 0;
}

void DG_Beep(uint32_t freq_hz, uint32_t duration_ms)
{
    sys_audio_beep(freq_hz, duration_ms);
}

void DG_SetWindowTitle(const char* title)
{
    (void)title;
}

uint32_t DG_GetWidth(void)
{
    return GOROS_DG_RESX;
}

uint32_t DG_GetHeight(void)
{
    return GOROS_DG_RESY;
}
