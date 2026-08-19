#include "steam_appinfo.h"
#include "steam.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* GDI+ flat API (jpg icon decode fallback) — GDI+ has no C headers, and
 * GdiplusStartup is already called process-wide in main.c; see window.c for
 * the established forward-declare pattern this mirrors. */
typedef int  GpStatus;
typedef void GpBitmap;
typedef void GpImage;
GpStatus __stdcall GdipCreateBitmapFromFile(const WCHAR *filename, GpBitmap **bitmap);
GpStatus __stdcall GdipCreateHICONFromBitmap(GpBitmap *bitmap, HICON *hbmReturn);
GpStatus __stdcall GdipDisposeImage(GpImage *image);

#define STEAM_APPINFO_MAGIC 0x07564429u

/* --- Binary KeyValues (appinfo.vdf v29) parser --------------------------- */

enum {
    KV_NESTED  = 0x00,
    KV_STRING  = 0x01,
    KV_INT32   = 0x02,
    KV_FLOAT32 = 0x03,
    KV_POINTER = 0x04,
    KV_WSTRING = 0x05,
    KV_COLOR   = 0x06,
    KV_UINT64  = 0x07,
    KV_END     = 0x08,
    KV_INT64   = 0x0A,
};

static bool read_bytes(const char *buf, size_t size, size_t *pos, void *out, size_t n)
{
    if (*pos + n > size) return false;
    memcpy(out, buf + *pos, n);
    *pos += n;
    return true;
}

static bool skip_bytes(size_t size, size_t *pos, size_t n)
{
    if (*pos + n > size) return false;
    *pos += n;
    return true;
}

/* NUL-terminated string starting at *pos, within [0, size). Advances *pos
 * past the terminator. */
static bool read_cstring(const char *buf, size_t size, size_t *pos,
                         const char **out_str, size_t *out_len)
{
    size_t p = *pos;
    while (p < size && buf[p] != '\0') p++;
    if (p >= size) return false;
    *out_str = buf + *pos;
    *out_len = p - *pos;
    *pos = p + 1;
    return true;
}

typedef struct {
    unsigned idx_common, idx_clienticon, idx_icon;
    bool has_common, has_clienticon, has_icon;
    char  *clienticon_hash; size_t ci_cap;
    char  *icon_hash;       size_t ic_cap;
} KvCtx;

/* Recursive-descent walk of one KeyValues object's field list (terminated by
 * KV_END). `size` is the app-local end offset — callers pass the app entry's
 * own boundary so a truncated/malicious entry can never read into a sibling
 * app or past EOF. `capturing` is true only while directly inside the
 * "common" node, so STRING children named clienticon/icon are captured. */
static bool parse_kv_object(const char *buf, size_t size, size_t *pos,
                            const KvCtx *ctx, bool capturing)
{
    for (;;) {
        uint8_t type;
        if (!read_bytes(buf, size, pos, &type, 1)) return false;
        if (type == KV_END) return true;

        uint32_t key_index;
        if (!read_bytes(buf, size, pos, &key_index, 4)) return false;

        switch (type) {
        case KV_NESTED: {
            bool child_capturing = ctx->has_common && key_index == ctx->idx_common;
            if (!parse_kv_object(buf, size, pos, ctx, child_capturing)) return false;
            break;
        }
        case KV_STRING: {
            const char *s; size_t slen;
            if (!read_cstring(buf, size, pos, &s, &slen)) return false;
            if (capturing && ctx->has_clienticon && key_index == ctx->idx_clienticon
                && ctx->clienticon_hash && ctx->ci_cap) {
                size_t n = slen < ctx->ci_cap - 1 ? slen : ctx->ci_cap - 1;
                memcpy(ctx->clienticon_hash, s, n);
                ctx->clienticon_hash[n] = '\0';
            } else if (capturing && ctx->has_icon && key_index == ctx->idx_icon
                       && ctx->icon_hash && ctx->ic_cap) {
                size_t n = slen < ctx->ic_cap - 1 ? slen : ctx->ic_cap - 1;
                memcpy(ctx->icon_hash, s, n);
                ctx->icon_hash[n] = '\0';
            }
            break;
        }
        case KV_INT32:
        case KV_FLOAT32:
        case KV_POINTER:
        case KV_COLOR:
            if (!skip_bytes(size, pos, 4)) return false;
            break;
        case KV_UINT64:
        case KV_INT64:
            if (!skip_bytes(size, pos, 8)) return false;
            break;
        default:
            return false;  /* unsupported/unknown type: fail soft */
        }
    }
}

bool steam_appinfo_find_icons(const char *buf, size_t size, unsigned appid,
                              char *clienticon_hash, size_t ci_cap,
                              char *icon_hash, size_t ic_cap)
{
    if (clienticon_hash && ci_cap) clienticon_hash[0] = '\0';
    if (icon_hash && ic_cap) icon_hash[0] = '\0';
    if (!buf || size < 16) return false;

    size_t pos = 0;
    uint32_t magic, universe;
    int64_t string_table_offset;
    if (!read_bytes(buf, size, &pos, &magic, 4)) return false;
    if (!read_bytes(buf, size, &pos, &universe, 4)) return false;
    if (!read_bytes(buf, size, &pos, &string_table_offset, 8)) return false;
    (void)universe;
    if (magic != STEAM_APPINFO_MAGIC) return false;
    if (string_table_offset < 0 || (size_t)string_table_offset >= size) return false;

    /* Resolve the three key names we care about to their table indices —
     * KV field keys are u32 indices into this table (string values stay
     * inline, unindexed). */
    size_t tpos = (size_t)string_table_offset;
    uint32_t str_count;
    if (!read_bytes(buf, size, &tpos, &str_count, 4)) return false;

    KvCtx ctx = {
        .clienticon_hash = clienticon_hash, .ci_cap = ci_cap,
        .icon_hash = icon_hash, .ic_cap = ic_cap,
    };
    for (uint32_t i = 0; i < str_count; i++) {
        const char *s; size_t slen;
        if (!read_cstring(buf, size, &tpos, &s, &slen)) return false;
        if (!ctx.has_common && slen == 6 && memcmp(s, "common", 6) == 0) {
            ctx.idx_common = i; ctx.has_common = true;
        } else if (!ctx.has_clienticon && slen == 10 && memcmp(s, "clienticon", 10) == 0) {
            ctx.idx_clienticon = i; ctx.has_clienticon = true;
        } else if (!ctx.has_icon && slen == 4 && memcmp(s, "icon", 4) == 0) {
            ctx.idx_icon = i; ctx.has_icon = true;
        }
    }
    if (!ctx.has_common) return false;

    /* Walk app entries: appid(u32) + size(u32) + `size` bytes of fixed
     * header + KV blob. Non-matching apps are skipped in O(1) via `size`. */
    pos = 16;
    for (;;) {
        uint32_t this_appid, entry_size;
        if (!read_bytes(buf, size, &pos, &this_appid, 4)) return false;
        if (this_appid == 0) return false;  /* end of list: not found */
        if (!read_bytes(buf, size, &pos, &entry_size, 4)) return false;

        size_t entry_start = pos;
        if (entry_start + entry_size > size) return false;
        size_t entry_end = entry_start + entry_size;

        if (this_appid == appid) {
            size_t p = entry_start;
            /* infoState(4) lastUpdated(4) picsToken(8) textVdfSha1(20)
             * changeNumber(4) binaryVdfSha1(20) = 60 bytes, then the root
             * KeyValues field list up to entry_end. */
            if (!skip_bytes(size, &p, 60)) return false;
            if (p > entry_end) return false;
            return parse_kv_object(buf, entry_end, &p, &ctx, false);
        }

        pos = entry_end;
    }
}

unsigned steam_appinfo_appid_from_uri(const wchar_t *path)
{
    if (!path) return 0;
    static const wchar_t prefix[] = L"steam://rungameid/";
    size_t plen = wcslen(prefix);
    if (_wcsnicmp(path, prefix, plen) != 0) return 0;

    const wchar_t *num = path + plen;
    if (!*num) return 0;
    wchar_t *end = NULL;
    unsigned long v = wcstoul(num, &end, 10);
    if (end == num || *end != L'\0' || v == 0 || v > 0xFFFFFFFFul) return 0;
    return (unsigned)v;
}

/* --- Icon resolution: Steam's own caches, memoized for process lifetime -- */

static char    *g_appinfo_buf = NULL;
static size_t   g_appinfo_size = 0;
static wchar_t  g_steam_path[MAX_PATH] = L"";
static bool     g_have_steam = false;
static INIT_ONCE g_init_once = INIT_ONCE_STATIC_INIT;

/* Mirrors steam.c's read_file_to_bytes (kept local — steam.c doesn't expose
 * it, and duplicating ~20 lines is cheaper than widening that module's API
 * for one caller). */
static char *read_file_to_bytes(const wchar_t *path, size_t *out_size)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;

    LARGE_INTEGER fs;
    if (!GetFileSizeEx(h, &fs) || fs.QuadPart <= 0 || fs.QuadPart > 64 * 1024 * 1024) {
        CloseHandle(h);
        return NULL;
    }

    DWORD size = (DWORD)fs.QuadPart;
    char *buf = (char *)malloc(size);
    if (!buf) { CloseHandle(h); return NULL; }

    DWORD got = 0;
    if (!ReadFile(h, buf, size, &got, NULL) || got != size) {
        free(buf);
        CloseHandle(h);
        return NULL;
    }
    CloseHandle(h);
    *out_size = size;
    return buf;
}

static BOOL CALLBACK init_appinfo(PINIT_ONCE once, PVOID param, PVOID *ctx)
{
    (void)once; (void)param; (void)ctx;

    wchar_t steam_path[MAX_PATH];
    if (steam_detect(steam_path, MAX_PATH)) {
        wcsncpy(g_steam_path, steam_path, MAX_PATH - 1);
        g_steam_path[MAX_PATH - 1] = L'\0';
        g_have_steam = true;

        wchar_t appinfo_path[MAX_PATH];
        _snwprintf(appinfo_path, MAX_PATH, L"%s\\appcache\\appinfo.vdf", steam_path);
        appinfo_path[MAX_PATH - 1] = L'\0';
        g_appinfo_buf = read_file_to_bytes(appinfo_path, &g_appinfo_size);
    }
    return TRUE;
}

static HICON load_ico_file(const wchar_t *path)
{
    return (HICON)LoadImageW(NULL, path, IMAGE_ICON, 48, 48, LR_LOADFROMFILE);
}

static HICON load_jpg_file(const wchar_t *path)
{
    GpBitmap *bmp = NULL;
    if (GdipCreateBitmapFromFile(path, &bmp) != 0 || !bmp) return NULL;
    HICON icon = NULL;
    GdipCreateHICONFromBitmap(bmp, &icon);
    GdipDisposeImage(bmp);
    return icon;
}

HICON steam_appinfo_icon(unsigned appid)
{
    if (appid == 0) return NULL;

    InitOnceExecuteOnce(&g_init_once, init_appinfo, NULL, NULL);
    if (!g_have_steam) return NULL;

    char clienticon[64] = "", icon_hash[64] = "";
    if (g_appinfo_buf) {
        steam_appinfo_find_icons(g_appinfo_buf, g_appinfo_size, appid,
                                 clienticon, sizeof(clienticon),
                                 icon_hash, sizeof(icon_hash));
    }

    if (clienticon[0]) {
        wchar_t whash[64];
        MultiByteToWideChar(CP_UTF8, 0, clienticon, -1, whash, 64);
        wchar_t wpath[MAX_PATH];
        _snwprintf(wpath, MAX_PATH, L"%s\\steam\\games\\%s.ico", g_steam_path, whash);
        wpath[MAX_PATH - 1] = L'\0';
        HICON icon = load_ico_file(wpath);
        if (icon) return icon;
    }

    if (icon_hash[0]) {
        wchar_t whash[64];
        MultiByteToWideChar(CP_UTF8, 0, icon_hash, -1, whash, 64);

        wchar_t candidate[MAX_PATH];
        _snwprintf(candidate, MAX_PATH, L"%s\\appcache\\librarycache\\%u\\%s.jpg",
                  g_steam_path, appid, whash);
        candidate[MAX_PATH - 1] = L'\0';
        HICON icon = load_jpg_file(candidate);
        if (icon) return icon;

        _snwprintf(candidate, MAX_PATH, L"%s\\appcache\\librarycache\\%s.jpg",
                  g_steam_path, whash);
        candidate[MAX_PATH - 1] = L'\0';
        icon = load_jpg_file(candidate);
        if (icon) return icon;

        _snwprintf(candidate, MAX_PATH, L"%s\\appcache\\librarycache\\%u_icon.jpg",
                  g_steam_path, appid);
        candidate[MAX_PATH - 1] = L'\0';
        icon = load_jpg_file(candidate);
        if (icon) return icon;
    }

    return NULL;
}
