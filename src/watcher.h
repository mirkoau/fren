#ifndef FREN_WATCHER_H
#define FREN_WATCHER_H

#include <windows.h>
#include <stdbool.h>
#include "segments.h"
#include "config.h"

/* Change watching for the app tier: filesystem and registry notifications that
 * tell the indexer thread which ScanSource went stale. A signalled source is
 * debounced (DirtyState) before it is rescanned, so an installer writing
 * hundreds of files triggers one refresh, not hundreds. */

#define WATCH_QUIET_MS     1500    /* a source must be quiet this long ... */
#define WATCH_MAX_WAIT_MS  10000   /* ... but never waits longer than this from its first signal */
#define WATCH_MAX_HANDLES  60      /* WaitForMultipleObjects allows 64, minus wake_event + slack */

typedef struct {
    bool       dirty;
    ULONGLONG  first_signal;   /* GetTickCount64() of the first signal since the last rescan */
    ULONGLONG  last_signal;    /* ... of the most recent one */
} DirtyState;

/* Record a signal at `now`: first signal starts the cap clock, every signal
 * restarts the quiet clock. */
void dirty_mark(DirtyState *s, ULONGLONG now);

/* True once the source has been quiet for WATCH_QUIET_MS or has waited
 * WATCH_MAX_WAIT_MS since its first signal. */
bool dirty_due(const DirtyState *s, ULONGLONG now);

/* Milliseconds until the earliest dirty source becomes due (0 = already due),
 * or INFINITE when nothing is dirty. */
DWORD watcher_next_timeout(const DirtyState *s, int n, ULONGLONG now);

typedef struct Watcher Watcher;

/* Opens notification handles for every enabled source in `cfg`. Handles that
 * can't be created (missing dir, no access) are silently skipped; the next full
 * rebuild recreates the set. */
Watcher *watcher_create(const FrenConfig *cfg);
void     watcher_destroy(Watcher *w);   /* NULL ok */

/* Copies the waitable handles into out[0..cap) and returns how many. Index i
 * here is the `item` argument of watcher_on_signal. NULL watcher -> 0. */
int watcher_collect(const Watcher *w, HANDLE *out, int cap);

/* Call when handle `item` signalled: re-arms the one-shot notification and
 * returns the source to mark dirty. */
ScanSource watcher_on_signal(Watcher *w, int item);

#endif
