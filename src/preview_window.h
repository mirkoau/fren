#ifndef FREN_PREVIEW_WINDOW_H
#define FREN_PREVIEW_WINDOW_H

#include "window.h"

/* The document preview beside the launcher: a window of its own that never takes the focus.
 * Clicks and the wheel go to the launcher. */

/* Shows the document around its current match next to a launcher that is, or will be,
 * `height` px high. Nothing shows if there is no room. `doc` isn't kept. */
void preview_window_show(LauncherWindow *win, const ContentDoc *doc, int height);
void preview_window_hide(bool at_once);     /* else it fades out */
void preview_window_set_alpha(BYTE alpha);   /* follows the launcher's fade */
void preview_window_destroy(void);           /* recreated when next shown */

#ifdef FREN_TESTS
void preview_window_draw(LauncherWindow *win, const ContentDoc *doc, GfxSurface *g, int w, int h);
HWND preview_window_hwnd(void);
#endif

#endif
