#ifndef FREN_WINDOW_DRAW_H
#define FREN_WINDOW_DRAW_H

#include "window.h"

/* What the launcher's drawing files share: scaling, fonts and theme colors. */

/* Layout constants are logical px; these scale one to the window's DPI. */
#define PX(v)  dpi_px((v), win->dpi)
#define PXF(v) dpi_pxf((v), win->dpi)

/* GDI drew these two bold ones as a synthesized semibold; the real Bold is closest. */
#define FONT_NAME      ((GfxFont){ PXF(24), FW_NORMAL })
#define FONT_NAME_BOLD ((GfxFont){ PXF(24), FW_BOLD })
#define FONT_TYPE      ((GfxFont){ PXF(12), FW_NORMAL })
#define FONT_ENTER     ((GfxFont){ PXF(10), FW_BOLD })
#define FONT_CHIP      ((GfxFont){ PXF(14), FW_NORMAL })

#define TEXT_LEFT_MARGIN    73
#define SEPARATOR_INSET     20

/* COLORREF (0x00BBGGRR) -> ARGB with the given alpha. */
static inline DWORD argb_from(COLORREF c, DWORD alpha)
{
    return alpha << 24 | (DWORD)GetRValue(c) << 16 | (DWORD)GetGValue(c) << 8 | GetBValue(c);
}

/* A theme COLORREF as a drawing color: solid on opaque themes, "ink" (see gfx.h) over
 * acrylic, where it brightens with the backdrop. */
static inline DWORD ink(const LauncherWindow *win, COLORREF c)
{
    return argb_from(c, win->color->opaque ? 0xFF : 0);
}

static inline COLORREF color_mix(COLORREF a, COLORREF b, float k)
{
    #define MIX(get) (int)((float)get(a) + (float)(get(b) - get(a)) * k + 0.5f)
    return RGB(MIX(GetRValue), MIX(GetGValue), MIX(GetBValue));
    #undef MIX
}

#define ICON_SIZE           48    /* app icons are extracted at this size */

/* The launcher's acrylic (or none) and corners, for windows shown beside it. */
void window_apply_visual(const LauncherWindow *win, HWND hwnd);

#endif
