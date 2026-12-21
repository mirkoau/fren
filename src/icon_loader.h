#ifndef FREN_ICON_LOADER_H
#define FREN_ICON_LOADER_H

#include <windows.h>

/* Result posted to the UI thread (lParam of the notify message). The UI takes
 * ownership: icon_cache_put(path, icon) then free(). icon may be NULL (the
 * extraction failed; still cached so it isn't re-requested). */
typedef struct {
    wchar_t path[MAX_PATH];
    int     px;     /* the size it was requested at */
    HICON   icon;
} IconLoadResult;

/* Starts the worker thread; results are posted to notify_hwnd as `msg`. */
void icon_loader_start(HWND notify_hwnd, UINT msg);

/* Queue `path` (an icon_get_for_path source) at `px` pixels. Duplicates of a queued or
 * in-flight path are dropped; when the queue is full the OLDEST request is
 * dropped, since the newest keystroke's rows matter most. UI thread only. */
void icon_loader_request(const wchar_t *path, int px);

/* Joins the worker and frees any results still sitting in the UI queue. */
void icon_loader_stop(void);

#endif
