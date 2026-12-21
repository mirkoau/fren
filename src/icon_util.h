#ifndef FREN_ICON_UTIL_H
#define FREN_ICON_UTIL_H

#include <windows.h>
#include <stdbool.h>

/* Pseudo-paths accepted by icon_get_for_path (IndexEntry.icon_src):
 *   icon:<dll path>,<index>   positional ExtractIconEx icon
 *   ICON_SRC_WINDOWS_LOGO     procedurally drawn four-pane Windows logo
 * Real paths, shell:AppsFolder\<PFN>!<AppId> (UWP) and steam://rungameid/<id>
 * are routed too. */
#define ICON_SRC_WINDOWS_LOGO L"fren:windows-logo"

/* Icon for `path`, extracted to be drawn at px x px: never upscaled when the source has a
 * larger image, and scaled down to exactly px when only a larger one exists. */
HICON icon_get_for_path(const wchar_t *path, int px);

/* Area-average downscale of top-down, straight-alpha 32bpp pixels. dw <= sw, dh <= sh. */
void icon_downscale(const DWORD *src, int sw, int sh, DWORD *dst, int dw, int dh);

/* Bounded path->HICON cache for lazily rehydrating icons. UI-thread only, not
 * thread-safe. It OWNS every HICON it holds — callers must not DestroyIcon the
 * returned handle; icon_cache_free releases the lot. Hashed lookup (FNV-1a of
 * the lowercased path); when full, the least-recently-used slot is evicted. */
#define ICON_CACHE_CAP 512

typedef struct {
    wchar_t  path[MAX_PATH];
    HICON    icon;
    unsigned hash;
    unsigned last_used;
} IconCacheSlot;

typedef struct {
    IconCacheSlot slots[ICON_CACHE_CAP];
    short         table[ICON_CACHE_CAP * 2];  /* slot index or -1; open addressing */
    unsigned      tick;                       /* bumped on every get/put */
    int           count;                      /* occupied slots, <= ICON_CACHE_CAP */
    void        (*on_destroy)(HICON);         /* optional: called before each DestroyIcon */
} IconCache;

/* Case-insensitive FNV-1a of a path (the cache key). */
unsigned icon_path_hash(const wchar_t *path);

void  icon_cache_init(IconCache *c);
/* Cache-owned icon for `path` (extract + cache on a miss). May be NULL if
 * extraction fails (cached, so a hopeless path isn't re-probed each paint).
 * Never transfers ownership. */
HICON icon_cache_get(IconCache *c, const wchar_t *path, int px);
/* Insert `icon` for `path`, taking ownership. An existing slot for the same
 * path has its old icon destroyed and replaced. */
void  icon_cache_put(IconCache *c, const wchar_t *path, HICON icon);
bool  icon_cache_contains(const IconCache *c, const wchar_t *path);
/* Non-extracting lookup: true if `path` is cached (even as a NULL icon), with
 * the cache-owned icon in *out. A miss never touches the shell. */
bool  icon_cache_lookup(IconCache *c, const wchar_t *path, HICON *out);
void  icon_cache_free(IconCache *c);

#endif
