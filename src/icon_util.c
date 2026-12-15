#include "icon_util.h"
#include "steam_appinfo.h"

#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <commoncontrols.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

#ifndef SHIL_EXTRALARGE
#define SHIL_EXTRALARGE 2
#endif

/* Pull a 48x48 HICON for `path` from the shell image list.
 * Falls back to the 32x32 large icon. Steam games are a steam://rungameid/
 * launch URI, not a real file — the shell can't resolve an icon for those,
 * so route them to Steam's own icon cache instead (also the path snapshot-
 * loaded Steam entries take to rehydrate their icon; see icon_cache_get). */
HICON icon_get_for_path(const wchar_t *path)
{
    unsigned appid = steam_appinfo_appid_from_uri(path);
    if (appid) return steam_appinfo_icon(appid);

    SHFILEINFOW sfi = {0};
    if (!SHGetFileInfoW(path, 0, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX))
        return NULL;

    IImageList *piml = NULL;
    HRESULT hr = SHGetImageList(SHIL_EXTRALARGE, &IID_IImageList, (void **)&piml);
    if (SUCCEEDED(hr) && piml) {
        HICON icon = NULL;
        piml->lpVtbl->GetIcon(piml, sfi.iIcon, ILD_TRANSPARENT, &icon);
        piml->lpVtbl->Release(piml);
        if (icon) return icon;
    }

    sfi.hIcon = NULL;
    SHGetFileInfoW(path, 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_LARGEICON);
    return sfi.hIcon;
}

unsigned icon_path_hash(const wchar_t *path)
{
    unsigned h = 2166136261u;
    for (; *path; path++) {
        h ^= (unsigned)towlower(*path);
        h *= 16777619u;
    }
    return h;
}

#define TABLE_SIZE (ICON_CACHE_CAP * 2)

static void table_rebuild(IconCache *c)
{
    for (int i = 0; i < TABLE_SIZE; i++) c->table[i] = -1;
    for (int i = 0; i < c->count; i++) {
        unsigned p = c->slots[i].hash % TABLE_SIZE;
        while (c->table[p] >= 0) p = (p + 1) % TABLE_SIZE;
        c->table[p] = (short)i;
    }
}

static int find_slot(const IconCache *c, const wchar_t *path, unsigned h)
{
    unsigned p = h % TABLE_SIZE;
    while (c->table[p] >= 0) {
        const IconCacheSlot *s = &c->slots[c->table[p]];
        if (s->hash == h && _wcsicmp(s->path, path) == 0) return c->table[p];
        p = (p + 1) % TABLE_SIZE;
    }
    return -1;
}

void icon_cache_init(IconCache *c)
{
    memset(c, 0, sizeof(*c));
    table_rebuild(c);
}

bool icon_cache_contains(const IconCache *c, const wchar_t *path)
{
    return find_slot(c, path, icon_path_hash(path)) >= 0;
}

void icon_cache_put(IconCache *c, const wchar_t *path, HICON icon)
{
    unsigned h = icon_path_hash(path);
    int idx = find_slot(c, path, h);
    if (idx >= 0) {
        if (c->slots[idx].icon && c->slots[idx].icon != icon)
            DestroyIcon(c->slots[idx].icon);
        c->slots[idx].icon = icon;
        c->slots[idx].last_used = ++c->tick;
        return;
    }

    bool full = c->count >= ICON_CACHE_CAP;
    if (!full) {
        idx = c->count++;
    } else {
        /* Only on a miss with a full cache, so a linear scan is fine. */
        idx = 0;
        for (int i = 1; i < ICON_CACHE_CAP; i++)
            if (c->slots[i].last_used < c->slots[idx].last_used) idx = i;
        if (c->slots[idx].icon) DestroyIcon(c->slots[idx].icon);
    }
    wcsncpy(c->slots[idx].path, path, MAX_PATH - 1);
    c->slots[idx].path[MAX_PATH - 1] = L'\0';
    c->slots[idx].icon = icon;
    c->slots[idx].hash = h;
    c->slots[idx].last_used = ++c->tick;

    if (full) {
        table_rebuild(c);
    } else {
        unsigned p = h % TABLE_SIZE;
        while (c->table[p] >= 0) p = (p + 1) % TABLE_SIZE;
        c->table[p] = (short)idx;
    }
}

HICON icon_cache_get(IconCache *c, const wchar_t *path)
{
    unsigned h = icon_path_hash(path);
    int idx = find_slot(c, path, h);
    if (idx >= 0) {
        c->slots[idx].last_used = ++c->tick;
        return c->slots[idx].icon;
    }

    HICON icon = icon_get_for_path(path);   /* NULL result is cached too */
    icon_cache_put(c, path, icon);
    return icon;
}

void icon_cache_free(IconCache *c)
{
    for (int i = 0; i < c->count; i++) {
        if (c->slots[i].icon) DestroyIcon(c->slots[i].icon);
        c->slots[i].icon = NULL;
    }
    c->count = 0;
    table_rebuild(c);
}
