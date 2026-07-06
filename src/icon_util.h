#ifndef FREN_ICON_UTIL_H
#define FREN_ICON_UTIL_H

#include <windows.h>

HICON icon_get_for_path(const wchar_t *path);

/* Bounded path->HICON cache for lazily rehydrating icons of entries loaded
 * from the on-disk index snapshot (which carry no HICON). UI-thread only, not
 * thread-safe. It OWNS every HICON it holds — callers must not DestroyIcon the
 * returned handle; icon_cache_free releases the lot. Ring eviction once full;
 * 128 slots comfortably covers every path painted during the boot window. */
#define ICON_CACHE_CAP 128

typedef struct {
    wchar_t path[MAX_PATH];
    HICON   icon;
} IconCacheSlot;

typedef struct {
    IconCacheSlot slots[ICON_CACHE_CAP];
    int           cursor;   /* next slot to overwrite when full */
    int           count;    /* occupied slots, <= ICON_CACHE_CAP */
} IconCache;

void  icon_cache_init(IconCache *c);
/* Cache-owned icon for `path` (extract + cache on a miss). May be NULL if
 * extraction fails (cached, so a hopeless path isn't re-probed each paint).
 * Never transfers ownership. */
HICON icon_cache_get(IconCache *c, const wchar_t *path);
void  icon_cache_free(IconCache *c);

#endif
