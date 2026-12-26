#include "kernel.h"
#include "win32.h"
#include "win32_internal.h"

/* GOROS 2.4 - gdi32.dll Uyumluluk Katmani
 * Ekrana yazı, şekil (dikdörtgen, elips, çizgi) ve piksel çizdirme.
 * Tüm çizimler GOROS framebuffer / grafik primitifleri üzerinden yapılır.
 */

static BOOL g32_DeleteDC(HDC hdc);

typedef struct
{
    uint32_t text_color;
    uint32_t bk_color;
    int      bk_mode;
    int      text_align;
    int      pen_style;
    uint32_t pen_color;
    int      brush_style;
    uint32_t brush_color;
    int      font_height;
    HGDIOBJ  pen;
    HGDIOBJ  brush;
    HGDIOBJ  font;
    int32_t  origin_x;
    int32_t  origin_y;
    int32_t  cur_x;
    int32_t  cur_y;
} w32_dc_t;

static w32_dc_t dc_state[W32_MAX_HANDLES];

uint32_t colorref_to_argb(COLORREF c)
{
    return 0xFF000000U | ((c & 0x000000FFU) << 16) | (c & 0x0000FF00U) |
           ((c >> 16) & 0x000000FFU);
}

COLORREF argb_to_colorref(uint32_t c)
{
    return ((c >> 16) & 0xFFU) | (c & 0xFF00U) | ((c & 0xFFU) << 16);
}

static w32_dc_t* dc_for(HDC hdc)
{
    win32_handle_t* e = w32_get_handle(hdc, W32_HANDLE_DC);
    if (e == NULL) return NULL;
    return &dc_state[(uintptr_t)hdc - 4];
}

static void dc_init(w32_dc_t* dc)
{
    const goros_theme_t* theme = theme_get();
    memset(dc, 0, sizeof(*dc));
    dc->text_color  = (theme != NULL) ? theme->text : 0xFFE6E6E6;
    dc->bk_color    = (theme != NULL) ? theme->window_background : 0xFFF0F0F0;
    dc->bk_mode     = OPAQUE;
    dc->text_align  = TA_LEFT | TA_TOP;
    dc->pen_color   = 0xFF000000;
    dc->brush_color = 0xFFFFFFFF;
    dc->font_height = 14;
    dc->pen         = (HGDIOBJ)(uintptr_t)(STOCK_BASE + BLACK_PEN);
    dc->brush       = (HGDIOBJ)(uintptr_t)(STOCK_BASE + WHITE_BRUSH);
    dc->font        = (HGDIOBJ)(uintptr_t)(STOCK_BASE + DEFAULT_GUI_FONT);
}

static HDC g32_CreateCompatibleDC(HDC hdc)
{
    GOROS_UNUSED(hdc);
    int h = w32_alloc_handle(W32_HANDLE_DC);
    if (h < 0) return NULL;
    dc_init(&dc_state[h - 4]);
    return (HDC)(uintptr_t)h;
}

static HDC g32_GetDC(HWND hwnd)
{
    int h = w32_alloc_handle(W32_HANDLE_DC);
    if (h < 0) return NULL;
    dc_init(&dc_state[h - 4]);
    win32_handle_t* e = &w32_handles[h - 4];
    e->extra = (uint64_t)(uintptr_t)hwnd;
    gui_window_t* win = w32_gui_from_window(hwnd);
    if (win != NULL)
    {
        dc_state[h - 4].origin_x = win->x;
        dc_state[h - 4].origin_y = win->y + (int32_t)GUI_TITLEBAR_HEIGHT;
    }
    return (HDC)(uintptr_t)h;
}

HDC w32_gdi_get_window_dc(HWND hwnd)
{
    return g32_GetDC(hwnd);
}

void w32_gdi_release_dc(HDC hdc, HWND hwnd)
{
    GOROS_UNUSED(hwnd);
    g32_DeleteDC(hdc);
}

static BOOL g32_DeleteDC(HDC hdc)
{
    win32_handle_t* e = w32_get_handle(hdc, W32_HANDLE_DC);
    if (e == NULL) return FALSE;
    w32_free_handle((int)(uintptr_t)hdc);
    return TRUE;
}

static int g32_SaveDC(HDC hdc)
{
    w32_dc_t* dc = dc_for(hdc);
    if (dc == NULL) return 0;
    int h = w32_alloc_handle(W32_HANDLE_DC);
    if (h < 0) return 0;
    dc_state[h - 4] = *dc;
    return h;
}

static BOOL g32_RestoreDC(HDC hdc, int nSavedDC)
{
    win32_handle_t* e = w32_get_handle((HANDLE)(uintptr_t)nSavedDC, W32_HANDLE_DC);
    if (dc_for(hdc) == NULL || e == NULL) return FALSE;
    *dc_for(hdc) = dc_state[nSavedDC - 4];
    w32_free_handle(nSavedDC);
    return TRUE;
}

HGDIOBJ g32_GetStockObject(int iObject)
{
    return (HGDIOBJ)(uintptr_t)(STOCK_BASE + iObject);
}

static int g32_GetObjectW(HGDIOBJ h, int cb, void* buf)
{
    uintptr_t v = (uintptr_t)h;
    if (v == 0) return 0;
    if (v >= STOCK_BASE && v < STOCK_BASE + 32)
    {
        int kind = (int)(v - STOCK_BASE);
        if (kind == BLACK_PEN && cb >= 24)
        {
            memset(buf, 0, 24);
            uint32_t* p = (uint32_t*)buf;
            p[0] = 1; /* PS_SOLID */
            p[5] = 0x000000;
            return 24;
        }
        if (cb >= 16)
        {
            memset(buf, 0, 16);
            uint32_t* p = (uint32_t*)buf;
            p[0] = (kind == WHITE_BRUSH || kind == NULL_BRUSH) ? 0 : 1;
            return 16;
        }
        return 0;
    }
    win32_handle_t* e = w32_get_handle(h, W32_HANDLE_GDI);
    if (e == NULL) return 0;
    if (e->extra == GDI_OBJ_FONT && cb >= (int)sizeof(LOGFONTW))
    {
        LOGFONTW* lf = (LOGFONTW*)buf;
        memset(lf, 0, sizeof(*lf));
        lf->lfHeight = (LONG)e->offset;
        lf->lfWeight = FW_NORMAL;
        w32_utf8_to_wide("GOROS Sans", lf->lfFaceName, LF_FACESIZE);
        return (int)sizeof(LOGFONTW);
    }
    return 0;
}

static HGDIOBJ g32_SelectObject(HDC hdc, HGDIOBJ hgdiobj)
{
    w32_dc_t* dc = dc_for(hdc);
    if (dc == NULL || hgdiobj == NULL) return NULL;
    uintptr_t v = (uintptr_t)hgdiobj;
    HGDIOBJ old = NULL;

    if (v >= STOCK_BASE && v < STOCK_BASE + 32)
    {
        int idx = (int)(v - STOCK_BASE);
        if (idx == BLACK_PEN || idx == WHITE_PEN || idx == NULL_PEN)
        {
            old = dc->pen;
            dc->pen = hgdiobj;
            dc->pen_color = (idx == WHITE_PEN) ? 0xFFFFFFFFU :
                            (idx == NULL_PEN) ? 0 : 0xFF000000U;
            dc->pen_style = (idx == NULL_PEN) ? 5 : 0;
            return old;
        }
        if (idx <= NULL_BRUSH || idx == DC_BRUSH)
        {
            old = dc->brush;
            dc->brush = hgdiobj;
            dc->brush_color = (idx == WHITE_BRUSH || idx == NULL_BRUSH || idx == DC_BRUSH) ?
                              0xFFFFFFFFU : 0xFF000000U;
            dc->brush_style = (idx == NULL_BRUSH) ? 5 : 0;
            return old;
        }
        old = dc->font;
        dc->font = hgdiobj;
        dc->font_height = (idx == SYSTEM_FONT || idx == DEFAULT_GUI_FONT) ? 14 : 12;
        return old;
    }

    win32_handle_t* e = w32_get_handle(hgdiobj, W32_HANDLE_GDI);
    if (e == NULL) return NULL;

    if (e->extra == GDI_OBJ_PEN)
    {
        old = dc->pen;
        dc->pen = hgdiobj;
        dc->pen_style = (int)e->count;
        dc->pen_color = colorref_to_argb((COLORREF)e->offset);
    }
    else if (e->extra == GDI_OBJ_BRUSH)
    {
        old = dc->brush;
        dc->brush = hgdiobj;
        dc->brush_style = (int)e->count;
        dc->brush_color = colorref_to_argb((COLORREF)e->offset);
    }
    else if (e->extra == GDI_OBJ_FONT)
    {
        old = dc->font;
        dc->font = hgdiobj;
        dc->font_height = (int)e->offset;
    }
    else
    {
        return NULL;
    }
    return old;
}

static BOOL g32_DeleteObject(HGDIOBJ h)
{
    uintptr_t v = (uintptr_t)h;
    if (v >= STOCK_BASE && v < STOCK_BASE + 32) return TRUE;
    win32_handle_t* e = w32_get_handle(h, W32_HANDLE_GDI);
    if (e == NULL) return FALSE;
    w32_free_handle((int)v);
    return TRUE;
}

static HPEN g32_CreatePen(int fnPenStyle, int nWidth, COLORREF crColor)
{
    int h = w32_alloc_handle(W32_HANDLE_GDI);
    if (h < 0) return NULL;
    win32_handle_t* e = &w32_handles[h - 4];
    e->extra = GDI_OBJ_PEN;
    e->count = fnPenStyle;
    e->offset = crColor;
    return (HPEN)(uintptr_t)h;
}

static HBRUSH g32_CreateSolidBrush(COLORREF crColor)
{
    int h = w32_alloc_handle(W32_HANDLE_GDI);
    if (h < 0) return NULL;
    win32_handle_t* e = &w32_handles[h - 4];
    e->extra = GDI_OBJ_BRUSH;
    e->count = 0;
    e->offset = crColor;
    return (HBRUSH)(uintptr_t)h;
}

static HBRUSH g32_CreateHatchBrush(int iHatchStyle, COLORREF crColor)
{ return g32_CreateSolidBrush(crColor); }

static HFONT g32_CreateFontW(int cHeight, int cWidth, int cEscapement, int cOrientation,
                             int cWeight, DWORD bItalic, DWORD bUnderline, DWORD bStrikeOut,
                             DWORD iCharSet, DWORD iOutPrecision, DWORD iClipPrecision,
                             DWORD iQuality, DWORD iPitchAndFamily, PCWSTR pszFaceName)
{
    GOROS_UNUSED(cWidth); GOROS_UNUSED(cEscapement); GOROS_UNUSED(cOrientation);
    GOROS_UNUSED(cWeight); GOROS_UNUSED(bItalic); GOROS_UNUSED(bUnderline);
    GOROS_UNUSED(bStrikeOut); GOROS_UNUSED(iCharSet); GOROS_UNUSED(iOutPrecision);
    GOROS_UNUSED(iClipPrecision); GOROS_UNUSED(iQuality); GOROS_UNUSED(iPitchAndFamily);
    GOROS_UNUSED(pszFaceName);
    int h = w32_alloc_handle(W32_HANDLE_GDI);
    if (h < 0) return NULL;
    win32_handle_t* e = &w32_handles[h - 4];
    e->extra = GDI_OBJ_FONT;
    e->offset = (cHeight < 0) ? -cHeight : cHeight;
    if (e->offset == 0) e->offset = 14;
    return (HFONT)(uintptr_t)h;
}

static HFONT g32_CreateFontA(int cHeight, int cWidth, int cEscapement, int cOrientation,
                             int cWeight, DWORD bItalic, DWORD bUnderline, DWORD bStrikeOut,
                             DWORD iCharSet, DWORD iOutPrecision, DWORD iClipPrecision,
                             DWORD iQuality, DWORD iPitchAndFamily, PCSTR pszFaceName)
{
    WCHAR wide[LF_FACESIZE];
    if (pszFaceName != NULL) w32_utf8_to_wide(pszFaceName, wide, LF_FACESIZE);
    return g32_CreateFontW(cHeight, cWidth, cEscapement, cOrientation, cWeight,
                           bItalic, bUnderline, bStrikeOut, iCharSet, iOutPrecision,
                           iClipPrecision, iQuality, iPitchAndFamily,
                           (pszFaceName != NULL) ? wide : NULL);
}

static HFONT g32_CreateFontIndirectW(const LOGFONTW* lf)
{
    if (lf == NULL) return NULL;
    return g32_CreateFontW(lf->lfHeight, lf->lfWidth, lf->lfEscapement, lf->lfOrientation,
                           lf->lfWeight, lf->lfItalic, lf->lfUnderline, lf->lfStrikeOut,
                           lf->lfCharSet, lf->lfOutPrecision, lf->lfClipPrecision,
                           lf->lfQuality, lf->lfPitchAndFamily, lf->lfFaceName);
}

static HBITMAP g32_CreateBitmap(int nWidth, int nHeight, UINT cPlanes, UINT cBitsPerPel,
                                const void* lpvBits)
{
    GOROS_UNUSED(lpvBits);
    int h = w32_alloc_handle(W32_HANDLE_GDI);
    if (h < 0) return NULL;
    win32_handle_t* e = &w32_handles[h - 4];
    e->extra = GDI_OBJ_BITMAP;
    e->offset = ((uint64_t)(uint32_t)nWidth << 32) | (uint32_t)nHeight;
    e->count = (int32_t)cBitsPerPel;
    (void)cPlanes;
    return (HBITMAP)(uintptr_t)h;
}

static HBITMAP g32_CreateCompatibleBitmap(HDC hdc, int cx, int cy)
{
    GOROS_UNUSED(hdc);
    return g32_CreateBitmap(cx, cy, 1, 32, NULL);
}

static int g32_GetDeviceCaps(HDC hdc, int nIndex)
{
    GOROS_UNUSED(hdc);
    switch (nIndex)
    {
    case 0: return (int)graphics_width();   /* HORZRES */
    case 1: return (int)graphics_height();  /* VERTRES */
    case 2: return 96;                      /* LOGPIXELSX */
    case 3: return 96;                      /* LOGPIXELSY */
    case 4: return 32;                      /* BITSPIXEL */
    case 5: return 1;                       /* PLANES */
    case 6: return (int)graphics_width();
    case 7: return (int)graphics_height();
    case 10: return 1;                      /* NUMCOLORS placeholder */
    case 12: return 32;                     /* SIZEPALETTE */
    case 88: return 1200;                   /* DESKTOPHORZRES */
    case 89: return 900;                    /* DESKTOPVERTRES */
    default: return 0;
    }
}

static COLORREF g32_SetTextColor(HDC hdc, COLORREF crColor)
{
    w32_dc_t* dc = dc_for(hdc);
    if (dc == NULL) return 0xFFFFFFFFU;
    COLORREF old = argb_to_colorref(dc->text_color);
    dc->text_color = colorref_to_argb(crColor);
    return old;
}

static COLORREF g32_GetTextColor(HDC hdc)
{
    w32_dc_t* dc = dc_for(hdc);
    return (dc != NULL) ? argb_to_colorref(dc->text_color) : 0xFFFFFFFFU;
}

static COLORREF g32_SetBkColor(HDC hdc, COLORREF crColor)
{
    w32_dc_t* dc = dc_for(hdc);
    if (dc == NULL) return 0xFFFFFFFFU;
    COLORREF old = argb_to_colorref(dc->bk_color);
    dc->bk_color = colorref_to_argb(crColor);
    return old;
}

static COLORREF g32_GetBkColor(HDC hdc)
{
    w32_dc_t* dc = dc_for(hdc);
    return (dc != NULL) ? argb_to_colorref(dc->bk_color) : 0xFFFFFFFFU;
}

static int g32_SetBkMode(HDC hdc, int iBkMode)
{
    w32_dc_t* dc = dc_for(hdc);
    if (dc == NULL) return 0;
    int old = dc->bk_mode;
    dc->bk_mode = iBkMode;
    return old;
}

static int g32_GetBkMode(HDC hdc)
{
    w32_dc_t* dc = dc_for(hdc);
    return (dc != NULL) ? dc->bk_mode : OPAQUE;
}

static UINT g32_SetTextAlign(HDC hdc, UINT iAlign)
{
    w32_dc_t* dc = dc_for(hdc);
    if (dc == NULL) return 0;
    UINT old = (UINT)dc->text_align;
    dc->text_align = (int)iAlign;
    return old;
}

static int g32_font_scale(const w32_dc_t* dc)
{
    if (dc->font_height <= 11) return 1;
    if (dc->font_height <= 20) return 2;
    return 3;
}

int w32_gdi_text_width(const WCHAR* text, int len)
{
    if (text == NULL) return 0;
    int n = (len < 0) ? (int)w32_wide_len(text) : len;
    return n * 6;
}

/* ==================== Cizim primitifleri ==================== */

void w32_gdi_text(HDC hdc, int x, int y, const WCHAR* text, int len)
{
    w32_dc_t* dc = dc_for(hdc);
    if (dc == NULL || text == NULL) return;
    int scale = g32_font_scale(dc);
    int n = (len < 0) ? (int)w32_wide_len(text) : len;
    if (n <= 0) return;

    char* utf8 = (char*)win32_heap_alloc((size_t)n * 4 + 4, 1);
    if (utf8 == NULL) return;
    size_t bytes = w32_wide_to_utf8(text, utf8, (size_t)n * 4 + 3);
    int w = (int)bytes * 6 * scale;
    if (dc->text_align & TA_CENTER) x -= w / 2;
    else if (dc->text_align & TA_RIGHT) x -= w;

    if (dc->bk_mode == OPAQUE)
        graphics_fill_rect(dc->origin_x + x, dc->origin_y + y,
                           (uint32_t)(w > 0 ? w : 1), (uint32_t)(7 * scale), dc->bk_color);
    graphics_draw_string(dc->origin_x + x, dc->origin_y + y, utf8,
                         dc->text_color, dc->bk_mode == OPAQUE ? dc->bk_color : 0,
                         (uint32_t)scale);
    win32_heap_free(utf8);
}

void w32_gdi_rect(HDC hdc, int x, int y, int w, int h, int filled, uint32_t color)
{
    w32_dc_t* dc = dc_for(hdc);
    if (dc == NULL) return;
    int32_t ax = dc->origin_x + x;
    int32_t ay = dc->origin_y + y;
    if (filled)
        graphics_fill_rect(ax, ay, (uint32_t)(w > 0 ? w : 0), (uint32_t)(h > 0 ? h : 0), color);
    else
        graphics_draw_rect(ax, ay, (uint32_t)(w > 0 ? w : 0), (uint32_t)(h > 0 ? h : 0), color);
}

void w32_gdi_line(HDC hdc, int x0, int y0, int x1, int y1, uint32_t color)
{
    w32_dc_t* dc = dc_for(hdc);
    if (dc == NULL) return;
    graphics_draw_line(dc->origin_x + x0, dc->origin_y + y0,
                       dc->origin_x + x1, dc->origin_y + y1, color);
}

void w32_gdi_pixel(HDC hdc, int x, int y, uint32_t color)
{
    w32_dc_t* dc = dc_for(hdc);
    if (dc == NULL) return;
    graphics_draw_pixel(dc->origin_x + x, dc->origin_y + y, color);
}

uint32_t w32_gdi_get_pixel(HDC hdc, int x, int y)
{
    w32_dc_t* dc = dc_for(hdc);
    if (dc == NULL) return 0;
    const framebuffer_info_t* info = framebuffer_get_info();
    if (!info->ready) return 0;
    uint32_t px = (uint32_t)(dc->origin_x + x);
    uint32_t py = (uint32_t)(dc->origin_y + y);
    if (px >= info->width || py >= info->height) return 0;
    uint32_t raw = framebuffer_get_pixel(px, py);
    return argb_to_colorref(raw);
}

void w32_gdi_ellipse(HDC hdc, int x, int y, int w, int h, int filled, uint32_t color)
{
    w32_dc_t* dc = dc_for(hdc);
    if (dc == NULL || w <= 0 || h <= 0) return;
    int cx = x + w / 2;
    int cy = y + h / 2;
    int rx = w / 2;
    int ry = h / 2;
    if (rx == 0 || ry == 0) return;

    int64_t rx2 = (int64_t)rx * rx;
    int64_t ry2 = (int64_t)ry * ry;
    for (int j = 0; j < h; j++)
    {
        int dy = j - ry;
        int64_t span = rx2 - (rx2 * dy * dy) / ry2;
        if (span < 0) continue;
        int half = (int)math_isqrt((uint64_t)span);
        if (filled)
        {
            graphics_fill_rect(dc->origin_x + cx - half, dc->origin_y + y + j,
                               (uint32_t)(half * 2 + 1), 1, color);
        }
        else
        {
            graphics_draw_pixel(dc->origin_x + cx - half, dc->origin_y + y + j, color);
            graphics_draw_pixel(dc->origin_x + cx + half, dc->origin_y + y + j, color);
        }
    }
}

static BOOL g32_TextOutW(HDC hdc, int x, int y, PCWSTR lpString, int cchString)
{
    w32_gdi_text(hdc, x, y, lpString, cchString);
    return TRUE;
}

static BOOL g32_TextOutA(HDC hdc, int x, int y, PCSTR lpString, int cchString)
{
    if (lpString == NULL) return FALSE;
    int n = (cchString < 0) ? (int)strlen(lpString) : cchString;
    WCHAR* w = (WCHAR*)win32_heap_alloc((size_t)n * 2 + 4, 1);
    if (w == NULL) return FALSE;
    w32_utf8_to_wide(lpString, w, (size_t)n + 1);
    BOOL rc = g32_TextOutW(hdc, x, y, w, n);
    win32_heap_free(w);
    return rc;
}

static BOOL g32_ExtTextOutW(HDC hdc, int x, int y, UINT fuOptions, const RECT* lprc,
                            PCWSTR lpString, UINT cbCount, const int* lpDx)
{
    GOROS_UNUSED(fuOptions); GOROS_UNUSED(lprc); GOROS_UNUSED(lpDx);
    return g32_TextOutW(hdc, x, y, lpString, (int)cbCount);
}

static BOOL g32_ExtTextOutA(HDC hdc, int x, int y, UINT fuOptions, const RECT* lprc,
                            PCSTR lpString, UINT cbCount, const int* lpDx)
{
    GOROS_UNUSED(fuOptions); GOROS_UNUSED(lprc); GOROS_UNUSED(lpDx);
    return g32_TextOutA(hdc, x, y, lpString, (int)cbCount);
}

static BOOL g32_GetTextExtentPoint32W(HDC hdc, PCWSTR lpString, int cch, SIZE* psiz)
{
    w32_dc_t* dc = dc_for(hdc);
    if (psiz == NULL || lpString == NULL) return FALSE;
    int scale = (dc != NULL) ? g32_font_scale(dc) : 1;
    int n = (cch < 0) ? (int)w32_wide_len(lpString) : cch;
    psiz->cx = (LONG)(n * 6 * scale);
    psiz->cy = (LONG)(7 * scale);
    return TRUE;
}

static BOOL g32_GetTextExtentPoint32A(HDC hdc, PCSTR lpString, int cch, SIZE* psiz)
{
    if (lpString == NULL || psiz == NULL) return FALSE;
    w32_dc_t* dc = dc_for(hdc);
    int scale = (dc != NULL) ? g32_font_scale(dc) : 1;
    int n = (cch < 0) ? (int)strlen(lpString) : cch;
    psiz->cx = (LONG)(n * 6 * scale);
    psiz->cy = (LONG)(7 * scale);
    return TRUE;
}

static BOOL g32_GetTextMetricsW(HDC hdc, TEXTMETRICW* lptm)
{
    w32_dc_t* dc = dc_for(hdc);
    if (lptm == NULL) return FALSE;
    memset(lptm, 0, sizeof(*lptm));
    int scale = (dc != NULL) ? g32_font_scale(dc) : 1;
    lptm->tmHeight = 7 * scale;
    lptm->tmAscent = 6 * scale;
    lptm->tmDescent = scale;
    lptm->tmAveCharWidth = 6 * scale;
    lptm->tmMaxCharWidth = 6 * scale;
    lptm->tmFirstChar = 32;
    lptm->tmLastChar = 126;
    return TRUE;
}

static BOOL g32_MoveToEx(HDC hdc, int x, int y, POINT* lpPoint)
{
    w32_dc_t* dc = dc_for(hdc);
    if (dc == NULL) return FALSE;
    if (lpPoint != NULL) { lpPoint->x = dc->cur_x; lpPoint->y = dc->cur_y; }
    dc->cur_x = x;
    dc->cur_y = y;
    return TRUE;
}

static BOOL g32_LineTo(HDC hdc, int x, int y)
{
    w32_dc_t* dc = dc_for(hdc);
    if (dc == NULL) return FALSE;
    uint32_t c = (dc->pen_style == 5) ? dc->bk_color : dc->pen_color;
    w32_gdi_line(hdc, dc->cur_x, dc->cur_y, x, y, c);
    dc->cur_x = x;
    dc->cur_y = y;
    return TRUE;
}

static BOOL g32_Rectangle(HDC hdc, int left, int top, int right, int bottom)
{
    w32_dc_t* dc = dc_for(hdc);
    if (dc == NULL) return FALSE;
    int w = right - left;
    int h = bottom - top;
    if (w <= 0 || h <= 0) return TRUE;
    if (dc->brush_style != 5)
        w32_gdi_rect(hdc, left, top, w, h, 1, dc->brush_color);
    if (dc->pen_style != 5)
        w32_gdi_rect(hdc, left, top, w, h, 0, dc->pen_color);
    return TRUE;
}

static BOOL g32_Ellipse(HDC hdc, int left, int top, int right, int bottom)
{
    w32_dc_t* dc = dc_for(hdc);
    if (dc == NULL) return FALSE;
    int w = right - left, h = bottom - top;
    if (dc->brush_style != 5)
        w32_gdi_ellipse(hdc, left, top, w, h, 1, dc->brush_color);
    if (dc->pen_style != 5)
        w32_gdi_ellipse(hdc, left, top, w, h, 0, dc->pen_color);
    return TRUE;
}

static BOOL g32_RoundRect(HDC hdc, int left, int top, int right, int bottom, int w, int h)
{ GOROS_UNUSED(w); GOROS_UNUSED(h); return g32_Rectangle(hdc, left, top, right, bottom); }

static COLORREF g32_SetPixelV(HDC hdc, int x, int y, COLORREF crColor)
{
    w32_gdi_pixel(hdc, x, y, colorref_to_argb(crColor));
    return crColor;
}

static COLORREF g32_SetPixel(HDC hdc, int x, int y, COLORREF crColor)
{
    COLORREF old = (COLORREF)w32_gdi_get_pixel(hdc, x, y);
    g32_SetPixelV(hdc, x, y, crColor);
    return old;
}

static COLORREF g32_GetPixel(HDC hdc, int x, int y)
{
    return (COLORREF)w32_gdi_get_pixel(hdc, x, y);
}

static BOOL g32_PatBlt(HDC hdc, int x, int y, int w, int h, DWORD dwRop)
{
    w32_dc_t* dc = dc_for(hdc);
    if (dc == NULL) return FALSE;
    uint32_t color = (dwRop == WHITENESS) ? 0xFFFFFFFFU :
                     (dwRop == BLACKNESS) ? 0xFF000000U :
                     (dc->brush_style != 5 ? dc->brush_color : dc->bk_color);
    w32_gdi_rect(hdc, x, y, w, h, 1, color);
    return TRUE;
}

static BOOL g32_BitBlt(HDC hdcDest, int x, int y, int w, int h,
                       HDC hdcSrc, int xSrc, int ySrc, DWORD dwRop)
{
    GOROS_UNUSED(hdcSrc); GOROS_UNUSED(xSrc); GOROS_UNUSED(ySrc);
    return g32_PatBlt(hdcDest, x, y, w, h, dwRop);
}

static BOOL g32_SetViewportOrgEx(HDC hdc, int x, int y, POINT* lpPoint)
{
    w32_dc_t* dc = dc_for(hdc);
    if (dc == NULL) return FALSE;
    if (lpPoint != NULL) { lpPoint->x = dc->origin_x; lpPoint->y = dc->origin_y; }
    win32_handle_t* e = w32_get_handle(hdc, W32_HANDLE_DC);
    if (e != NULL)
    {
        gui_window_t* wptr = w32_gui_from_window((HWND)(uintptr_t)e->extra);
        if (wptr != NULL)
        {
            dc->origin_x = wptr->x + x;
            dc->origin_y = wptr->y + (int32_t)GUI_TITLEBAR_HEIGHT + y;
            return TRUE;
        }
    }
    dc->origin_x = x;
    dc->origin_y = y;
    return TRUE;
}

static int g32_SetMapMode(HDC hdc, int iMapMode) { GOROS_UNUSED(hdc); return iMapMode; }
static int g32_GetMapMode(HDC hdc) { GOROS_UNUSED(hdc); return 1; /* MM_TEXT */ }

static BOOL g32_Polygon(HDC hdc, const POINT* apt, int cpt)
{
    w32_dc_t* dc = dc_for(hdc);
    if (dc == NULL || apt == NULL || cpt < 2) return FALSE;

    if (dc->brush_style != 5 && cpt >= 3)
    {
        int min_y = apt[0].y, max_y = apt[0].y;
        for (int i = 1; i < cpt; i++)
        {
            if (apt[i].y < min_y) min_y = apt[i].y;
            if (apt[i].y > max_y) max_y = apt[i].y;
        }
        int xs[32];
        for (int y = min_y; y <= max_y; y++)
        {
            int n = 0;
            for (int i = 0; i < cpt && n < 32; i++)
            {
                int j = (i + 1) % cpt;
                int y0 = apt[i].y, y1 = apt[j].y;
                if ((y0 <= y && y1 > y) || (y1 <= y && y0 > y))
                {
                    int x = apt[i].x + (int)((int64_t)(y - y0) * (apt[j].x - apt[i].x) / (y1 - y0));
                    xs[n++] = x;
                }
            }
            for (int a = 0; a < n; a++)
                for (int b = a + 1; b < n; b++)
                    if (xs[b] < xs[a]) { int t = xs[a]; xs[a] = xs[b]; xs[b] = t; }
            for (int k = 0; k + 1 < n; k += 2)
                w32_gdi_rect(hdc, xs[k], y, xs[k + 1] - xs[k] + 1, 1, 1, dc->brush_color);
        }
    }

    if (dc->pen_style != 5)
    {
        for (int i = 0; i < cpt; i++)
        {
            int j = (i + 1) % cpt;
            w32_gdi_line(hdc, apt[i].x, apt[i].y, apt[j].x, apt[j].y, dc->pen_color);
        }
    }
    return TRUE;
}

/* ==================== gdi32.dll Export Tablosu ==================== */

const win32_export_t win32_gdi32_exports[] = {
    { "GetStockObject",           (uint64_t)(uintptr_t)g32_GetStockObject },
    { "GetDeviceCaps",            (uint64_t)(uintptr_t)g32_GetDeviceCaps },
    { "CreateCompatibleDC",       (uint64_t)(uintptr_t)g32_CreateCompatibleDC },
    { "DeleteDC",                 (uint64_t)(uintptr_t)g32_DeleteDC },
    { "GetDC",                    (uint64_t)(uintptr_t)g32_GetDC },
    { "ReleaseDC",                (uint64_t)(uintptr_t)w32_gdi_release_dc },
    { "SaveDC",                   (uint64_t)(uintptr_t)g32_SaveDC },
    { "RestoreDC",                (uint64_t)(uintptr_t)g32_RestoreDC },
    { "SelectObject",             (uint64_t)(uintptr_t)g32_SelectObject },
    { "GetObjectW",               (uint64_t)(uintptr_t)g32_GetObjectW },
    { "GetObjectA",               (uint64_t)(uintptr_t)g32_GetObjectW },
    { "DeleteObject",             (uint64_t)(uintptr_t)g32_DeleteObject },
    { "CreatePen",                (uint64_t)(uintptr_t)g32_CreatePen },
    { "CreateSolidBrush",         (uint64_t)(uintptr_t)g32_CreateSolidBrush },
    { "CreateHatchBrush",         (uint64_t)(uintptr_t)g32_CreateHatchBrush },
    { "CreateFontW",              (uint64_t)(uintptr_t)g32_CreateFontW },
    { "CreateFontA",              (uint64_t)(uintptr_t)g32_CreateFontA },
    { "CreateFontIndirectW",      (uint64_t)(uintptr_t)g32_CreateFontIndirectW },
    { "CreateFontIndirectA",      (uint64_t)(uintptr_t)g32_CreateFontIndirectW },
    { "CreateBitmap",             (uint64_t)(uintptr_t)g32_CreateBitmap },
    { "CreateCompatibleBitmap",   (uint64_t)(uintptr_t)g32_CreateCompatibleBitmap },
    { "SetTextColor",             (uint64_t)(uintptr_t)g32_SetTextColor },
    { "GetTextColor",             (uint64_t)(uintptr_t)g32_GetTextColor },
    { "SetBkColor",               (uint64_t)(uintptr_t)g32_SetBkColor },
    { "GetBkColor",               (uint64_t)(uintptr_t)g32_GetBkColor },
    { "SetBkMode",                (uint64_t)(uintptr_t)g32_SetBkMode },
    { "GetBkMode",                (uint64_t)(uintptr_t)g32_GetBkMode },
    { "SetTextAlign",             (uint64_t)(uintptr_t)g32_SetTextAlign },
    { "TextOutW",                 (uint64_t)(uintptr_t)g32_TextOutW },
    { "TextOutA",                 (uint64_t)(uintptr_t)g32_TextOutA },
    { "ExtTextOutW",              (uint64_t)(uintptr_t)g32_ExtTextOutW },
    { "ExtTextOutA",              (uint64_t)(uintptr_t)g32_ExtTextOutA },
    { "GetTextExtentPoint32W",    (uint64_t)(uintptr_t)g32_GetTextExtentPoint32W },
    { "GetTextExtentPoint32A",    (uint64_t)(uintptr_t)g32_GetTextExtentPoint32A },
    { "GetTextMetricsW",          (uint64_t)(uintptr_t)g32_GetTextMetricsW },
    { "GetTextMetricsA",          (uint64_t)(uintptr_t)g32_GetTextMetricsW },
    { "MoveToEx",                 (uint64_t)(uintptr_t)g32_MoveToEx },
    { "LineTo",                   (uint64_t)(uintptr_t)g32_LineTo },
    { "Rectangle",                (uint64_t)(uintptr_t)g32_Rectangle },
    { "Ellipse",                  (uint64_t)(uintptr_t)g32_Ellipse },
    { "RoundRect",                (uint64_t)(uintptr_t)g32_RoundRect },
    { "SetPixel",                 (uint64_t)(uintptr_t)g32_SetPixel },
    { "SetPixelV",                (uint64_t)(uintptr_t)g32_SetPixelV },
    { "GetPixel",                 (uint64_t)(uintptr_t)g32_GetPixel },
    { "PatBlt",                   (uint64_t)(uintptr_t)g32_PatBlt },
    { "BitBlt",                   (uint64_t)(uintptr_t)g32_BitBlt },
    { "SetViewportOrgEx",         (uint64_t)(uintptr_t)g32_SetViewportOrgEx },
    { "SetMapMode",               (uint64_t)(uintptr_t)g32_SetMapMode },
    { "GetMapMode",               (uint64_t)(uintptr_t)g32_GetMapMode },
    { "Polygon",                  (uint64_t)(uintptr_t)g32_Polygon },
    { NULL, 0 }
};
