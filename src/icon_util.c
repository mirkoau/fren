#include "icon_util.h"
#include "steam_appinfo.h"

#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <commoncontrols.h>
#include <string.h>
#include <wchar.h>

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

void icon_cache_init(IconCache *c)
{
    memset(c, 0, sizeof(*c));
}

HICON icon_cache_get(IconCache *c, const wchar_t *path)
{
    for (int i = 0; i < c->count; i++) {
        if (_wcsicmp(c->slots[i].path, path) == 0)
            return c->slots[i].icon;
    }

    HICON icon = icon_get_for_path(path);   /* NULL result is cached too */

    int idx;
    if (c->count < ICON_CACHE_CAP) {
        idx = c->count++;
    } else {
        idx = c->cursor;
        c->cursor = (c->cursor + 1) % ICON_CACHE_CAP;
        if (c->slots[idx].icon) DestroyIcon(c->slots[idx].icon);
    }
    wcsncpy(c->slots[idx].path, path, MAX_PATH - 1);
    c->slots[idx].path[MAX_PATH - 1] = L'\0';
    c->slots[idx].icon = icon;
    return icon;
}

void icon_cache_free(IconCache *c)
{
    for (int i = 0; i < c->count; i++) {
        if (c->slots[i].icon) DestroyIcon(c->slots[i].icon);
        c->slots[i].icon = NULL;
    }
    c->count = 0;
    c->cursor = 0;
}
