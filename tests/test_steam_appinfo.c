#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "steam_appinfo.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { \
        printf("  FAIL: %s (line %d)\n", msg, __LINE__); \
        fails++; \
    } \
} while(0)

/* --- Minimal builder for a synthetic v29 appinfo.vdf image ---------------
 * Mirrors the layout documented in steam_appinfo.c: 16-byte header, app
 * entries (appid/size/fixed-60-byte-header/KV blob), terminated by
 * appid==0, followed by a string table (u32 count + NUL-terminated keys)
 * that KV field keys index into. */

typedef struct { unsigned char buf[8192]; size_t len; } ByteBuf;

static void bb_u8(ByteBuf *b, uint8_t v)  { b->buf[b->len++] = v; }
static void bb_bytes(ByteBuf *b, const void *p, size_t n) { memcpy(b->buf + b->len, p, n); b->len += n; }
static void bb_u32(ByteBuf *b, uint32_t v) { bb_bytes(b, &v, 4); }
static void bb_i64(ByteBuf *b, int64_t v)  { bb_bytes(b, &v, 8); }
static void bb_cstr(ByteBuf *b, const char *s) { bb_bytes(b, s, strlen(s) + 1); }
static void bb_zeros(ByteBuf *b, size_t n) { memset(b->buf + b->len, 0, n); b->len += n; }
static void bb_patch_i64(ByteBuf *b, size_t at, int64_t v) { memcpy(b->buf + at, &v, 8); }

/* Key indices into the string table this test builds (see build_appinfo). */
enum { IDX_APPINFO = 1, IDX_COMMON = 2, IDX_CLIENTICON = 3, IDX_ICON = 4 };

static void kv_nested_begin(ByteBuf *b, uint32_t key_idx) { bb_u8(b, 0x00); bb_u32(b, key_idx); }
static void kv_string(ByteBuf *b, uint32_t key_idx, const char *value) {
    bb_u8(b, 0x01); bb_u32(b, key_idx); bb_cstr(b, value);
}
static void kv_end(ByteBuf *b) { bb_u8(b, 0x08); }

/* Fixed 60-byte per-app header (infoState/lastUpdated/picsToken/textVdfSha1/
 * changeNumber/binaryVdfSha1) — contents are irrelevant to the parser, which
 * skips them unconditionally. */
static void app_fixed_header(ByteBuf *b) { bb_zeros(b, 60); }

/* Appends one app entry (appid + size + fixed header + KV blob) to `b`.
 * `clienticon`/`icon` may be NULL to omit that key from common{}. */
static void append_app(ByteBuf *b, unsigned appid, const char *clienticon, const char *icon)
{
    ByteBuf kv = {0};
    kv_nested_begin(&kv, IDX_APPINFO);
      kv_nested_begin(&kv, IDX_COMMON);
        if (clienticon) kv_string(&kv, IDX_CLIENTICON, clienticon);
        if (icon)        kv_string(&kv, IDX_ICON, icon);
      kv_end(&kv);   /* close common */
    kv_end(&kv);     /* close appinfo */
    kv_end(&kv);     /* close root field list */

    bb_u32(b, appid);
    bb_u32(b, (uint32_t)(60 + kv.len));
    app_fixed_header(b);
    bb_bytes(b, kv.buf, kv.len);
}

/* Builds a full image: header + two apps (381210 with both hashes, 999999
 * with icon only) + end marker + string table. Returns total length. */
static size_t build_appinfo(ByteBuf *b)
{
    b->len = 0;
    bb_u32(b, 0x07564429u);  /* magic */
    bb_u32(b, 1);            /* universe */
    size_t offset_patch_at = b->len;
    bb_i64(b, 0);            /* stringTableOffset placeholder, patched below */

    append_app(b, 381210, "deadbeef1234", "cafef00d5678");
    append_app(b, 999999, NULL, "onlyicon0000");
    bb_u32(b, 0);            /* end of app list */

    size_t string_table_offset = b->len;
    bb_patch_i64(b, offset_patch_at, (int64_t)string_table_offset);

    static const char *keys[] = { "zzz_filler", "appinfo", "common", "clienticon", "icon" };
    bb_u32(b, 5);
    for (int i = 0; i < 5; i++) bb_cstr(b, keys[i]);

    return b->len;
}

static int test_finds_both_hashes(void)
{
    int fails = 0;
    printf("  test_finds_both_hashes...\n");

    ByteBuf b;
    size_t size = build_appinfo(&b);

    char clienticon[64], icon[64];
    bool found = steam_appinfo_find_icons((const char *)b.buf, size, 381210,
                                          clienticon, sizeof(clienticon),
                                          icon, sizeof(icon));
    ASSERT(found, "381210 should be found");
    ASSERT(strcmp(clienticon, "deadbeef1234") == 0, "clienticon hash should match");
    ASSERT(strcmp(icon, "cafef00d5678") == 0, "icon hash should match");
    return fails;
}

static int test_missing_clienticon_falls_back_to_icon(void)
{
    int fails = 0;
    printf("  test_missing_clienticon_falls_back_to_icon...\n");

    ByteBuf b;
    size_t size = build_appinfo(&b);

    char clienticon[64], icon[64];
    bool found = steam_appinfo_find_icons((const char *)b.buf, size, 999999,
                                          clienticon, sizeof(clienticon),
                                          icon, sizeof(icon));
    ASSERT(found, "999999 should be found");
    ASSERT(clienticon[0] == '\0', "clienticon should be empty when absent");
    ASSERT(strcmp(icon, "onlyicon0000") == 0, "icon hash should still be captured");
    return fails;
}

static int test_appid_not_present(void)
{
    int fails = 0;
    printf("  test_appid_not_present...\n");

    ByteBuf b;
    size_t size = build_appinfo(&b);

    char clienticon[64] = "x", icon[64] = "y";
    bool found = steam_appinfo_find_icons((const char *)b.buf, size, 123456,
                                          clienticon, sizeof(clienticon),
                                          icon, sizeof(icon));
    ASSERT(!found, "unknown appid should not be found");
    ASSERT(clienticon[0] == '\0', "output buffer should be cleared even on miss");
    ASSERT(icon[0] == '\0', "output buffer should be cleared even on miss");
    return fails;
}

static int test_bad_magic_rejected(void)
{
    int fails = 0;
    printf("  test_bad_magic_rejected...\n");

    ByteBuf b;
    size_t size = build_appinfo(&b);
    b.buf[0] = 0xFF;  /* corrupt magic */

    bool found = steam_appinfo_find_icons((const char *)b.buf, size, 381210, NULL, 0, NULL, 0);
    ASSERT(!found, "corrupted magic should fail closed");
    return fails;
}

static int test_truncated_buffer_no_overrun(void)
{
    int fails = 0;
    printf("  test_truncated_buffer_no_overrun...\n");

    ByteBuf b;
    size_t full = build_appinfo(&b);

    /* Truncate at several points; must fail closed, never read/crash past
     * the shortened buffer (run this under ASan/valgrind-equivalent trust:
     * a crash here is the failure signal, a clean `false` is success). */
    size_t cuts[] = { 4, 15, 16, 40, full / 2, full - 1 };
    for (size_t i = 0; i < sizeof(cuts) / sizeof(cuts[0]); i++) {
        char clienticon[64], icon[64];
        bool found = steam_appinfo_find_icons((const char *)b.buf, cuts[i], 381210,
                                              clienticon, sizeof(clienticon),
                                              icon, sizeof(icon));
        ASSERT(!found, "truncated buffer should never report found");
    }
    return fails;
}

static int test_appid_from_uri(void)
{
    int fails = 0;
    printf("  test_appid_from_uri...\n");

    ASSERT(steam_appinfo_appid_from_uri(L"steam://rungameid/381210") == 381210u,
           "well-formed URI should extract appid");
    ASSERT(steam_appinfo_appid_from_uri(L"steam://rungameid/0") == 0,
           "appid 0 should not be treated as valid");
    ASSERT(steam_appinfo_appid_from_uri(L"C:\\Games\\foo.exe") == 0,
           "non-Steam path should return 0");
    ASSERT(steam_appinfo_appid_from_uri(L"steam://rungameid/381210x") == 0,
           "trailing garbage should reject");
    ASSERT(steam_appinfo_appid_from_uri(L"steam://rungameid/") == 0,
           "missing digits should return 0");
    ASSERT(steam_appinfo_appid_from_uri(NULL) == 0,
           "NULL path should return 0");
    return fails;
}

/* A pathologically nested KV blob must fail soft at the depth cap rather than
 * recurse the stack away. */
static int test_deep_nesting_fails_soft(void)
{
    int fails = 0;
    printf("  test_deep_nesting_fails_soft...\n");

    static ByteBuf b;
    b.len = 0;
    bb_u32(&b, 0x07564429u);
    bb_u32(&b, 1);
    size_t patch_at = b.len;
    bb_i64(&b, 0);

    enum { DEPTH = 1000 };   /* 5 bytes/level; well past any real tree */
    bb_u32(&b, 381210);
    bb_u32(&b, (uint32_t)(60 + DEPTH * 5 + DEPTH + 1));
    app_fixed_header(&b);
    for (int i = 0; i < DEPTH; i++) kv_nested_begin(&b, IDX_APPINFO);
    for (int i = 0; i <= DEPTH; i++) kv_end(&b);
    bb_u32(&b, 0);

    bb_patch_i64(&b, patch_at, (int64_t)b.len);
    static const char *keys[] = { "zzz_filler", "appinfo", "common", "clienticon", "icon" };
    bb_u32(&b, 5);
    for (int i = 0; i < 5; i++) bb_cstr(&b, keys[i]);

    char ci[64], ic[64];
    ASSERT(!steam_appinfo_find_icons((const char *)b.buf, b.len, 381210,
                                     ci, sizeof(ci), ic, sizeof(ic)),
           "over-deep nesting is rejected");
    return fails;
}

int test_steam_appinfo_run(void)
{
    int fails = 0;
    printf("[steam_appinfo]\n");
    fails += test_deep_nesting_fails_soft();
    fails += test_finds_both_hashes();
    fails += test_missing_clienticon_falls_back_to_icon();
    fails += test_appid_not_present();
    fails += test_bad_magic_rejected();
    fails += test_truncated_buffer_no_overrun();
    fails += test_appid_from_uri();
    printf("[steam_appinfo] %d failures\n\n", fails);
    return fails;
}
