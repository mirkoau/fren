#ifndef FREN_LIST_VIEW_H
#define FREN_LIST_VIEW_H

#include "window.h"

/* Draws the dropdown's list: section headers, app and file rows, the highlight. The layout is
 * LauncherWindow.list; between two layouts everything is somewhere on the way. */

void list_view_draw(LauncherWindow *win, GfxSurface *g);
/* The Enter hint, centred on `mid` and ending at `right`. `key`: filled, for the highlight. */
void list_view_draw_pill(const LauncherWindow *win, GfxSurface *g, int mid, int right, bool key);

/* Where the sections are now, and where they come to rest. */
void list_view_boxes(const LauncherWindow *win, DWORD now, SectionBox out[SECTION_COUNT]);
void list_view_rest(const LauncherWindow *win, SectionBox out[SECTION_COUNT]);
Highlight list_view_highlight(const LauncherWindow *win, DWORD now);
/* The headers as they look now: the start of the next change. */
void list_view_heads(const LauncherWindow *win, DWORD now, HeadLook out[SECTION_COUNT]);

/* What a row's icon is loaded from, or NULL if it has none or a drawn glyph. */
const wchar_t *list_view_icon_key(const LauncherWindow *win, int row);

#endif
