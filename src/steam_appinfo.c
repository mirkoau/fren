#include "steam_appinfo.h"
#include "steam.h"
#include "file_util.h"
#include "strconv.h"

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

/* Real appinfo trees are a handful of levels deep; the cap keeps a crafted
 * or corrupt file from recursing the stack away (fail soft instead). */
#define KV_MAX_DEPTH 32

/* Recursive-descent walk of one KeyValues object's field list (terminated by
 * KV_END). `size` is the app-local end offset — callers pass the app entry's
 * own boundary so a truncated/malicious entry can never read into a sibling
 * app or past EOF. `capturing` is true only while directly inside the
 * "common" node, so STRING children named clienticon/icon are captured. */
static bool parse_kv_object(const char *buf, size_t size, size_t *pos,
                            const KvCtx *ctx, bool capturing, int depth)
{
    if (depth > KV_MAX_DEPTH) return false;
    for (;;) {
        uint8_t type;
        if (!read_bytes(buf, size, pos, &type, 1)) return false;
        if (type == KV_END) return true;

        uint32_t key_index;
        if (!read_bytes(buf, size, pos, &key_index, 4)) return false;

        switch (type) {
        case KV_NESTED: {
            bool child_capturing = ctx->has_common && key_index == ctx->idx_common;
            if (!parse_kv_object(buf, size, pos, ctx, child_capturing, depth + 1))
                return false;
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

/* Validate the file header and resolve the three key names we care about to
 * their string-table indices (KV field keys are u32 indices into this table;
 * string values stay inline). Leaves the capture buffers in `ctx` alone. */
static bool parse_header(const char *buf, size_t size, KvCtx *ctx)
{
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

    size_t tpos = (size_t)string_table_offset;
    uint32_t str_count;
    if (!read_bytes(buf, size, &tpos, &str_count, 4)) return false;

    for (uint32_t i = 0; i < str_count; i++) {
        const char *s; size_t slen;
        if (!read_cstring(buf, size, &tpos, &s, &slen)) return false;
        if (!ctx->has_common && slen == 6 && memcmp(s, "common", 6) == 0) {
            ctx->idx_common = i; ctx->has_common = true;
        } else if (!ctx->has_clienticon && slen == 10 && memcmp(s, "clienticon", 10) == 0) {
            ctx->idx_clienticon = i; ctx->has_clienticon = true;
        } else if (!ctx->has_icon && slen == 4 && memcmp(s, "icon", 4) == 0) {
            ctx->idx_icon = i; ctx->has_icon = true;
        }
    }
    return ctx->has_common;
}

/* Step to the next app entry: appid(u32) + size(u32) + `size` bytes of fixed
 * header + KV blob. Returns false at the end-of-list marker or on truncation.
 * Start iteration with *pos = 16 (just past the file header). */
static bool next_app(const char *buf, size_t size, size_t *pos,
                     unsigned *appid, size_t *start, size_t *end)
{
    uint32_t this_appid, entry_size;
    if (!read_bytes(buf, size, pos, &this_appid, 4)) return false;
    if (this_appid == 0) return false;
    if (!read_bytes(buf, size, pos, &entry_size, 4)) return false;
    if (*pos + entry_size > size) return false;
    *appid = this_appid;
    *start = *pos;
    *end   = *pos + entry_size;
    *pos   = *end;
    return true;
}

/* infoState(4) lastUpdated(4) picsToken(8) textVdfSha1(20) changeNumber(4)
 * binaryVdfSha1(20) = 60 bytes, then the root KeyValues field list. */
static bool parse_app_icons(const char *buf, size_t start, size_t end,
                            const KvCtx *ctx)
{
    size_t p = start;
    if (!skip_bytes(end, &p, 60)) return false;
    return parse_kv_object(buf, end, &p, ctx, false, 0);
}

bool steam_appinfo_find_icons(const char *buf, size_t size, unsigned appid,
                              char *clienticon_hash, size_t ci_cap,
                              char *icon_hash, size_t ic_cap)
{
    if (clienticon_hash && ci_cap) clienticon_hash[0] = '\0';
    if (icon_hash && ic_cap) icon_hash[0] = '\0';

    KvCtx ctx = {
        .clienticon_hash = clienticon_hash, .ci_cap = ci_cap,
        .icon_hash = icon_hash, .ic_cap = ic_cap,
    };
    if (!parse_header(buf, size, &ctx)) return false;

    size_t pos = 16, start, end;
    unsigned this_appid;
    while (next_app(buf, size, &pos, &this_appid, &start, &end)) {
        if (this_appid == appid) return parse_app_icons(buf, start, end, &ctx);
    }
    return false;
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

/* appinfo.vdf runs to tens of MB (every app the client has ever seen), so it's
 * parsed once into this compact appid-sorted table and the raw bytes freed. */
typedef struct {
    unsigned appid;
    char     clienticon[48];   /* SHA-1 hex = 40 chars */
    char     icon[48];
} AppIcons;

static AppIcons *g_icons = NULL;
static size_t    g_icon_count = 0;
static wchar_t   g_steam_path[MAX_PATH] = L"";
static bool      g_have_steam = false;
static INIT_ONCE g_init_once = INIT_ONCE_STATIC_INIT;

static int app_icons_cmp(const void *a, const void *b)
{
    unsigned x = ((const AppIcons *)a)->appid, y = ((const AppIcons *)b)->appid;
    return (x > y) - (x < y);
}

static void build_icon_table(const char *buf, size_t size)
{
    KvCtx ctx = {0};
    if (!parse_header(buf, size, &ctx)) return;

    size_t cap = 0, pos = 16, start, end;
    unsigned appid;
    while (next_app(buf, size, &pos, &appid, &start, &end)) {
        AppIcons rec = { .appid = appid };
        ctx.clienticon_hash = rec.clienticon; ctx.ci_cap = sizeof(rec.clienticon);
        ctx.icon_hash       = rec.icon;       ctx.ic_cap = sizeof(rec.icon);
        /* A malformed entry may still have captured a hash before failing. */
        parse_app_icons(buf, start, end, &ctx);
        if (!rec.clienticon[0] && !rec.icon[0]) continue;

        if (g_icon_count == cap) {
            size_t ncap = cap ? cap * 2 : 1024;
            AppIcons *grown = (AppIcons *)realloc(g_icons, ncap * sizeof(AppIcons));
            if (!grown) break;
            g_icons = grown;
            cap = ncap;
        }
        g_icons[g_icon_count++] = rec;
    }
    qsort(g_icons, g_icon_count, sizeof(AppIcons), app_icons_cmp);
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
        size_t size = 0;
        char *buf = file_read_all(appinfo_path, &size);
        if (buf) {
            build_icon_table(buf, size);
            free(buf);
        }
    }
    return TRUE;
}

void steam_appinfo_prewarm(void)
{
    InitOnceExecuteOnce(&g_init_once, init_appinfo, NULL, NULL);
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

#define ICON_CAND_MAX 4

/* Candidate icon files for `appid`, best first. Shared by steam_appinfo_icon
 * (loads the first that decodes) and steam_appinfo_has_icon (first that exists). */
static int icon_candidates(unsigned appid, wchar_t out[ICON_CAND_MAX][MAX_PATH],
                           bool is_ico[ICON_CAND_MAX])
{
    int n = 0;
    if (appid == 0) return 0;

    steam_appinfo_prewarm();
    if (!g_have_steam) return 0;

    AppIcons key = { .appid = appid };
    const AppIcons *rec = g_icons
        ? (const AppIcons *)bsearch(&key, g_icons, g_icon_count, sizeof(AppIcons), app_icons_cmp)
        : NULL;
    const char *clienticon = rec ? rec->clienticon : "";
    const char *icon_hash  = rec ? rec->icon : "";

    if (clienticon[0]) {
        wchar_t whash[64];
        wide_from_utf8_buf(clienticon, whash, 64);
        _snwprintf(out[n], MAX_PATH, L"%s\\steam\\games\\%s.ico", g_steam_path, whash);
        out[n][MAX_PATH - 1] = L'\0';
        is_ico[n++] = true;
    }

    if (icon_hash[0]) {
        wchar_t whash[64];
        wide_from_utf8_buf(icon_hash, whash, 64);

        _snwprintf(out[n], MAX_PATH, L"%s\\appcache\\librarycache\\%u\\%s.jpg",
                   g_steam_path, appid, whash);
        out[n][MAX_PATH - 1] = L'\0';
        is_ico[n++] = false;

        _snwprintf(out[n], MAX_PATH, L"%s\\appcache\\librarycache\\%s.jpg",
                   g_steam_path, whash);
        out[n][MAX_PATH - 1] = L'\0';
        is_ico[n++] = false;

        _snwprintf(out[n], MAX_PATH, L"%s\\appcache\\librarycache\\%u_icon.jpg",
                   g_steam_path, appid);
        out[n][MAX_PATH - 1] = L'\0';
        is_ico[n++] = false;
    }
    return n;
}

HICON steam_appinfo_icon(unsigned appid)
{
    wchar_t cand[ICON_CAND_MAX][MAX_PATH];
    bool is_ico[ICON_CAND_MAX];
    int n = icon_candidates(appid, cand, is_ico);
    for (int i = 0; i < n; i++) {
        HICON icon = is_ico[i] ? load_ico_file(cand[i]) : load_jpg_file(cand[i]);
        if (icon) return icon;
    }
    return NULL;
}

bool steam_appinfo_has_icon(unsigned appid)
{
    wchar_t cand[ICON_CAND_MAX][MAX_PATH];
    bool is_ico[ICON_CAND_MAX];
    int n = icon_candidates(appid, cand, is_ico);
    for (int i = 0; i < n; i++)
        if (GetFileAttributesW(cand[i]) != INVALID_FILE_ATTRIBUTES) return true;
    return false;
}
