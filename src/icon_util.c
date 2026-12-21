#include "icon_util.h"
#include "steam_appinfo.h"

#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <commoncontrols.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

#ifndef SHIL_EXTRALARGE
#define SHIL_EXTRALARGE 2
#endif
#ifndef SHIL_JUMBO
#define SHIL_JUMBO 4
#endif
#define ICON_BASE_PX 48   /* the drawn icon size at 96 DPI */

/* steam_appinfo.c decodes Steam's JPEG icons with GDI+, its only user; started on the
 * first Steam icon (any thread) and left running until exit. */
typedef struct {
    UINT32 GdiplusVersion;
    void  *DebugEventCallback;
    BOOL   SuppressBackgroundThread;
    BOOL   SuppressExternalCodecs;
} GdiplusStartupInput;
int __stdcall GdiplusStartup(ULONG_PTR *, const GdiplusStartupInput *, void *);

static INIT_ONCE g_gdip_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK gdiplus_start(INIT_ONCE *once, void *param, void **ctx)
{
    (void)once; (void)param; (void)ctx;
    static ULONG_PTR token;
    GdiplusStartupInput in = { 1, NULL, FALSE, FALSE };
    GdiplusStartup(&token, &in, NULL);
    return TRUE;
}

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
static HICON appsfolder_icon(const wchar_t *path, int px)
{
    IShellItemImageFactory *fac = NULL;
    HICON icon = NULL;
    HRESULT hr = SHCreateItemFromParsingName(path, NULL, &IID_IShellItemImageFactory,
                                             (void **)&fac);
    if (FAILED(hr) || !fac) return NULL;
    HBITMAP hbmp = NULL;
    SIZE size = { px, px };
    hr = fac->lpVtbl->GetImage(fac, size, SIIGBF_BIGGERSIZEOK | SIIGBF_ICONONLY, &hbmp);
    if (SUCCEEDED(hr) && hbmp) {
        icon = hbitmap_to_hicon(hbmp);
        DeleteObject(hbmp);
    }
    fac->lpVtbl->Release(fac);
    return icon;
}

/* spec is "<dll>,<idx>"; the last comma separates the index. */
static HICON indexed_icon(const wchar_t *spec, int px)
{
    wchar_t dll[MAX_PATH];
    wcsncpy(dll, spec, MAX_PATH - 1);
    dll[MAX_PATH - 1] = L'\0';
    wchar_t *comma = wcsrchr(dll, L',');
    if (!comma) return NULL;
    *comma = L'\0';
    HICON large = NULL;
    /* ExtractIconEx only knows the 32px image; at 96 DPI that stays as is. */
    if (px > ICON_BASE_PX) {
        UINT id;
        if (PrivateExtractIconsW(dll, _wtoi(comma + 1), px, px, &large, &id, 1, 0) == 1 && large)
            return large;
        large = NULL;
    }
    if (ExtractIconExW(dll, _wtoi(comma + 1), &large, NULL, 1) == 0) return NULL;
    return large;
}

void icon_downscale(const DWORD *src, int sw, int sh, DWORD *dst, int dw, int dh)
{
    for (int y = 0; y < dh; y++) {
        double y0 = (double)y * sh / dh, y1 = (double)(y + 1) * sh / dh;
        for (int x = 0; x < dw; x++) {
            double x0 = (double)x * sw / dw, x1 = (double)(x + 1) * sw / dw;
            double c[3] = { 0 }, a = 0, area = 0;
            for (int sy = (int)y0; sy < sh && sy < y1; sy++) {
                double hy = (sy + 1 < y1 ? sy + 1 : y1) - (sy > y0 ? sy : y0);
                for (int sx = (int)x0; sx < sw && sx < x1; sx++) {
                    double wt = hy * ((sx + 1 < x1 ? sx + 1 : x1) - (sx > x0 ? sx : x0));
                    DWORD p = src[sy * sw + sx];
                    double pa = (p >> 24) * wt;   /* weight color by alpha: no dark fringes */
                    for (int k = 0; k < 3; k++) c[k] += ((p >> (8 * k)) & 0xFF) * pa;
                    a += pa;
                    area += wt;
                }
            }
            DWORD out = 0;
            if (a > 0) {
                for (int k = 0; k < 3; k++) out |= (DWORD)(c[k] / a + 0.5) << (8 * k);
                out |= (DWORD)(a / area + 0.5) << 24;
            }
            dst[y * dw + x] = out;
        }
    }
}

/* The icon's 32bpp color plane, or NULL when it has none with alpha. Caller frees. */
static DWORD *icon_pixels(HICON icon, int *w, int *h)
{
    ICONINFO ii;
    BITMAP bm = { 0 };
    DWORD *px = NULL;
    bool alpha = false;
    if (!GetIconInfo(icon, &ii)) return NULL;
    if (ii.hbmColor && GetObjectW(ii.hbmColor, sizeof(bm), &bm) && bm.bmBitsPixel == 32) {
        size_t n = (size_t)bm.bmWidth * bm.bmHeight;
        BITMAPINFO bi = { .bmiHeader = { sizeof(BITMAPINFOHEADER), bm.bmWidth, -bm.bmHeight,
                                         1, 32, BI_RGB } };
        HDC dc = GetDC(NULL);
        px = (DWORD *)malloc(n * sizeof(DWORD));
        if (px && GetDIBits(dc, ii.hbmColor, 0, bm.bmHeight, px, &bi, DIB_RGB_COLORS))
            for (size_t i = 0; i < n && !alpha; i++) alpha = (px[i] >> 24) != 0;
        ReleaseDC(NULL, dc);
    }
    if (ii.hbmColor) DeleteObject(ii.hbmColor);
    if (ii.hbmMask) DeleteObject(ii.hbmMask);
    if (!alpha) { free(px); return NULL; }
    *w = bm.bmWidth;
    *h = bm.bmHeight;
    return px;
}

/* `icon` scaled down to px x px (takes ownership; returned as is when it already fits).
 * With padded != NULL, sets it when the image only fills a corner or the middle of its
 * canvas: what the shell's 256px list returns for apps that ship no 256px image. */
static HICON icon_fit(HICON icon, int px, bool *padded)
{
    int w, h;
    if (padded) *padded = false;
    DWORD *src = icon_pixels(icon, &w, &h);
    if (!src) return icon;
    if (padded) {
        int l = w, r = -1, t = h, b = -1;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                if (src[y * w + x] >> 24) {
                    if (x < l) l = x;
                    if (x > r) r = x;
                    if (y < t) t = y;
                    if (y > b) b = y;
                }
        *padded = r - l < w / 2 && b - t < h / 2;
    }
    HICON out = NULL;
    if (w > px && h > px) {
        BITMAPINFO bi = { .bmiHeader = { sizeof(BITMAPINFOHEADER), px, -px, 1, 32, BI_RGB } };
        void *bits = NULL;
        HBITMAP bmp = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
        if (bmp) {
            icon_downscale(src, w, h, (DWORD *)bits, px, px);
            out = hbitmap_to_hicon(bmp);
            DeleteObject(bmp);
        }
    }
    free(src);
    if (!out) return icon;
    DestroyIcon(icon);
    return out;
}

static HICON list_icon(int list, int index, int *size)
{
    IImageList *piml = NULL;
    HICON icon = NULL;
    int cy;
    *size = 0;
    if (FAILED(SHGetImageList(list, &IID_IImageList, (void **)&piml)) || !piml) return NULL;
    piml->lpVtbl->GetIconSize(piml, size, &cy);
    piml->lpVtbl->GetIcon(piml, index, ILD_TRANSPARENT, &icon);
    piml->lpVtbl->Release(piml);
    return icon;
}

/* Pull an HICON for `path` from the shell image list: the 48px list when that is big
 * enough, else the 256px one scaled down.
 * Falls back to the 32x32 large icon. Steam games are a steam://rungameid/
 * launch URI, not a real file — the shell can't resolve an icon for those,
 * so route them to Steam's own icon cache instead (also the path snapshot-
 * loaded Steam entries take to rehydrate their icon; see icon_cache_get). */
HICON icon_get_for_path(const wchar_t *path, int px)
{
    if (_wcsicmp(path, ICON_SRC_WINDOWS_LOGO) == 0) return create_windows_logo_icon(px);
    if (_wcsnicmp(path, L"icon:", 5) == 0) return indexed_icon(path + 5, px);
    if (_wcsnicmp(path, L"shell:AppsFolder\\", 17) == 0) return appsfolder_icon(path, px);

    unsigned appid = steam_appinfo_appid_from_uri(path);
    if (appid) {
        InitOnceExecuteOnce(&g_gdip_once, gdiplus_start, NULL, NULL);
        return steam_appinfo_icon(appid);
    }

    SHFILEINFOW sfi = {0};
    if (!SHGetFileInfoW(path, 0, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX))
        return NULL;

    int size;
    HICON icon = list_icon(SHIL_EXTRALARGE, sfi.iIcon, &size);
    if (icon && size < px) {
        int big_size;
        bool padded = false;
        HICON big = list_icon(SHIL_JUMBO, sfi.iIcon, &big_size);
        if (big) big = icon_fit(big, px, &padded);
        if (big && !padded) {
            DestroyIcon(icon);
            return big;
        }
        if (big) DestroyIcon(big);
    }
    /* The process is DPI aware, so the "48px" list can be larger than px on a mixed setup. */
    if (icon) return size > px ? icon_fit(icon, px, NULL) : icon;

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

static void destroy_cached(IconCache *c, int i)
{
    HICON icon = c->slots[i].icon;
    c->slots[i].icon = NULL;
    if (!icon) return;
    if (c->on_destroy) c->on_destroy(icon);
    DestroyIcon(icon);
}

void icon_cache_put(IconCache *c, const wchar_t *path, HICON icon)
{
    unsigned h = icon_path_hash(path);
    int idx = find_slot(c, path, h);
    if (idx >= 0) {
        if (c->slots[idx].icon != icon) destroy_cached(c, idx);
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
        destroy_cached(c, idx);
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

HICON icon_cache_get(IconCache *c, const wchar_t *path, int px)
{
    unsigned h = icon_path_hash(path);
    int idx = find_slot(c, path, h);
    if (idx >= 0) {
        c->slots[idx].last_used = ++c->tick;
        return c->slots[idx].icon;
    }

    HICON icon = icon_get_for_path(path, px);   /* NULL result is cached too */
    icon_cache_put(c, path, icon);
    return icon;
}

void icon_cache_free(IconCache *c)
{
    for (int i = 0; i < c->count; i++) {
        destroy_cached(c, i);
    }
    c->count = 0;
    table_rebuild(c);
}
