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

/* Draws the four-pane Windows logo as a 32bpp alpha-blended HICON. No DLL on
   this Windows version ships it as an extractable ICO resource (the taskbar
   Start button renders it from a font glyph, not a raster asset) — so rows
   without a closer category-specific match get this instead of an unrelated
   gear/folder icon. Vector-drawn, so it's crisp at ICON_SIZE rather than an
   upscaled 16/32px DLL icon. */
static HICON create_windows_logo_icon(int size)
{
    BITMAPINFO bmi;
    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = size;
    bmi.bmiHeader.biHeight = -size; /* top-down */
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    HDC screen = GetDC(NULL);
    HDC memDC = CreateCompatibleDC(screen);
    void *bits = NULL;
    HBITMAP color = CreateDIBSection(memDC, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
    ReleaseDC(NULL, screen);
    if (!color || !bits) {
        if (color) DeleteObject(color);
        DeleteDC(memDC);
        return NULL;
    }
    memset(bits, 0, (size_t)size * size * 4);

    HBITMAP oldBmp = (HBITMAP)SelectObject(memDC, color);
    int gap = size / 12;
    if (gap < 1) gap = 1;
    int half = (size - gap) / 2;
    RECT quads[4] = {
        { 0, 0, half, half },
        { half + gap, 0, half + gap + half, half },
        { 0, half + gap, half, half + gap + half },
        { half + gap, half + gap, half + gap + half, half + gap + half },
    };
    HBRUSH brush = CreateSolidBrush(RGB(0, 120, 212)); /* Windows blue */
    for (int i = 0; i < 4; i++) FillRect(memDC, &quads[i], brush);
    DeleteObject(brush);
    SelectObject(memDC, oldBmp);
    DeleteDC(memDC);

    /* GDI's FillRect leaves the DIB's alpha byte at 0 (fully transparent)
       even where it painted opaque color — stamp alpha=255 on drawn pixels
       so the 32bpp icon composites correctly instead of vanishing. */
    DWORD *px = (DWORD *)bits;
    for (int i = 0; i < size * size; i++) {
        if (px[i] & 0x00FFFFFFu) px[i] |= 0xFF000000u;
    }

    HBITMAP mask = CreateBitmap(size, size, 1, 1, NULL);
    ICONINFO ii;
    memset(&ii, 0, sizeof(ii));
    ii.fIcon = TRUE;
    ii.hbmMask = mask;
    ii.hbmColor = color;
    HICON hIcon = CreateIconIndirect(&ii);

    DeleteObject(mask);
    DeleteObject(color);
    return hIcon;
}

static HICON hbitmap_to_hicon(HBITMAP hbm)
{
    if (!hbm) return NULL;
    BITMAP bm;
    if (!GetObjectW(hbm, sizeof(bm), &bm)) return NULL;

    HBITMAP mask = CreateBitmap(bm.bmWidth, bm.bmHeight, 1, 1, NULL);
    if (!mask) return NULL;

    ICONINFO ii = {
        .fIcon    = TRUE,
        .xHotspot = 0,
        .yHotspot = 0,
        .hbmMask  = mask,
        .hbmColor = hbm,
    };
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(mask);
    return icon;
}

/* UWP apps have no file to ask the shell about; the AppsFolder item itself
 * knows the package's tile icon. */
static HICON appsfolder_icon(const wchar_t *path)
{
    IShellItemImageFactory *fac = NULL;
    HICON icon = NULL;
    HRESULT hr = SHCreateItemFromParsingName(path, NULL, &IID_IShellItemImageFactory,
                                             (void **)&fac);
    if (FAILED(hr) || !fac) return NULL;
    HBITMAP hbmp = NULL;
    SIZE size = { 48, 48 };
    hr = fac->lpVtbl->GetImage(fac, size, SIIGBF_BIGGERSIZEOK | SIIGBF_ICONONLY, &hbmp);
    if (SUCCEEDED(hr) && hbmp) {
        icon = hbitmap_to_hicon(hbmp);
        DeleteObject(hbmp);
    }
    fac->lpVtbl->Release(fac);
    return icon;
}

/* spec is "<dll>,<idx>"; the last comma separates the index. */
static HICON indexed_icon(const wchar_t *spec)
{
    wchar_t dll[MAX_PATH];
    wcsncpy(dll, spec, MAX_PATH - 1);
    dll[MAX_PATH - 1] = L'\0';
    wchar_t *comma = wcsrchr(dll, L',');
    if (!comma) return NULL;
    *comma = L'\0';
    HICON large = NULL;
    if (ExtractIconExW(dll, _wtoi(comma + 1), &large, NULL, 1) == 0) return NULL;
    return large;
}

/* Pull a 48x48 HICON for `path` from the shell image list.
 * Falls back to the 32x32 large icon. Steam games are a steam://rungameid/
 * launch URI, not a real file — the shell can't resolve an icon for those,
 * so route them to Steam's own icon cache instead (also the path snapshot-
 * loaded Steam entries take to rehydrate their icon; see icon_cache_get). */
HICON icon_get_for_path(const wchar_t *path)
{
    if (_wcsicmp(path, ICON_SRC_WINDOWS_LOGO) == 0) return create_windows_logo_icon(48);
    if (_wcsnicmp(path, L"icon:", 5) == 0) return indexed_icon(path + 5);
    if (_wcsnicmp(path, L"shell:AppsFolder\\", 17) == 0) return appsfolder_icon(path);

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

bool icon_cache_lookup(IconCache *c, const wchar_t *path, HICON *out)
{
    int idx = find_slot(c, path, icon_path_hash(path));
    if (idx < 0) return false;
    c->slots[idx].last_used = ++c->tick;
    *out = c->slots[idx].icon;
    return true;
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
