#ifndef FREN_CONTENT_VIEW_H
#define FREN_CONTENT_VIEW_H

#include "window.h"

/* How the launcher shows text search: the mode tag and the status line. */

/* "In documents", unless the query text reaches it. */
void content_view_draw_tag(const LauncherWindow *win, GfxSurface *g, int query_right);
void content_view_draw_status(const LauncherWindow *win, GfxSurface *g);

#endif
