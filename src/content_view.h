#ifndef FREN_CONTENT_VIEW_H
#define FREN_CONTENT_VIEW_H

#include "window.h"

/* How the launcher shows text search: rows, the mode tag and the status line. */

/* Builds what document `doc` of win->content shows, so that its current match is visible. */
void content_view_build_row(LauncherWindow *win, int doc);
void content_view_draw_row(const LauncherWindow *win, GfxSurface *g, int row);
/* "In documents", unless the query text reaches it. */
void content_view_draw_tag(const LauncherWindow *win, GfxSurface *g, int query_right);
void content_view_draw_status(const LauncherWindow *win, GfxSurface *g);

#endif
