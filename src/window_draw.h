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

/* Top of result row i as the list is scrolled in this frame. */
static inline int row_top(const LauncherWindow *win, int i)
{
    return layout_row_top(i, win->dpi) - win->scroll_y;
}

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

/* Parent folder of `path` (a drive root keeps its backslash), shortened in the
 * middle with an ellipsis to fit max_px; empty when there is no room. */
void folder_label(GfxFont font, const wchar_t *path, int max_px, int min_px, wchar_t *out, int cap);

/* The launcher's acrylic (or none) and corners, for windows shown beside it. */
void window_apply_visual(const LauncherWindow *win, HWND hwnd);

#endif
