#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <windows.h>
#include "index_cache.h"
#include "search.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { printf("  FAIL: %s (line %d)\n", msg, __LINE__); fails++; } \
} while(0)

/* A private temp path for a scratch snapshot. */
static void temp_path(wchar_t *out)
{
    wchar_t dir[MAX_PATH];
    GetTempPathW(MAX_PATH, dir);
    GetTempFileNameW(dir, L"fic", 0, out);   /* creates a unique file */
}

static void set_entry(IndexEntry *e, const wchar_t *name, const wchar_t *path,
                      const wchar_t *company, const wchar_t *desc,
                      int type, EntrySource source)
{
    memset(e, 0, sizeof(*e));
    wcscpy_s(e->name, 260, name);
    wcscpy_s(e->path, MAX_PATH, path);
    wcscpy_s(e->company, 128, company);
    wcscpy_s(e->description, 256, desc);
    e->type = type;
    e->source = source;
}

static void fill_sample(Index *save)
{
    if (!index_reserve(save, 3)) return;
    set_entry(&save->entries[0], L"Firefox", L"C:\\Apps\\firefox.exe",
              L"Mozilla Corporation", L"Firefox", INDEX_TYPE_APP,
              ENTRY_SOURCE_TRUSTED);
    set_entry(&save->entries[1], L"notes.txt", L"D:\\docs\\notes.txt",
              L"", L"", INDEX_TYPE_FILE, ENTRY_SOURCE_TRUSTED);
    set_entry(&save->entries[2], L"Orphan \u00e9\u4e2d", L"C:\\Program Files\\orphan.exe",
              L"Acme", L"Orphan Tool", INDEX_TYPE_APP, ENTRY_SOURCE_SPECULATIVE);
    wcscpy_s(save->entries[2].icon_src, MAX_PATH, L"icon:C:\\Windows\\System32\\imageres.dll,63");
    wcscpy_s(save->entries[0].alt_name, 64, L"ff");
    save->count = 3;
}

static void write_bytes(const wchar_t *path, const void *data, size_t n)
{
    FILE *f = _wfopen(path, L"wb");
    if (f) { fwrite(data, 1, n, f); fclose(f); }
}

static unsigned char *read_bytes(const wchar_t *path, size_t *n)
{
    FILE *f = _wfopen(path, L"rb");
    if (!f) { *n = 0; return NULL; }
    fseek(f, 0, SEEK_END);
    *n = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *b = (unsigned char *)malloc(*n ? *n : 1);
    if (b && *n) fread(b, 1, *n, f);
    fclose(f);
    return b;
}

static int test_round_trip(void)
{
    int fails = 0;
    printf("  test_round_trip...\n");

    Index *save = (Index *)calloc(1, sizeof(Index));
    Index *load = (Index *)calloc(1, sizeof(Index));
    ASSERT(save && load, "alloc Index");
    if (!save || !load) { index_free(save); index_free(load); return fails; }

    fill_sample(save);
    wchar_t path[MAX_PATH];
    temp_path(path);
    ASSERT(index_cache_save_to(save, path), "first save writes the file");

    ASSERT(index_cache_load_from(load, path), "load returns true for a valid snapshot");
    ASSERT(load->count == 3, "count round-trips");

    ASSERT(wcscmp(load->entries[0].name, L"Firefox") == 0, "name[0] preserved");
    ASSERT(wcscmp(load->entries[0].path, L"C:\\Apps\\firefox.exe") == 0, "path[0] preserved");
    ASSERT(wcscmp(load->entries[0].company, L"Mozilla Corporation") == 0, "company[0] preserved");
    ASSERT(wcscmp(load->entries[0].description, L"Firefox") == 0, "description[0] preserved");
    ASSERT(load->entries[0].type == INDEX_TYPE_APP, "type[0] preserved");
    ASSERT(load->entries[0].source == ENTRY_SOURCE_TRUSTED, "source[0] preserved");
    ASSERT(load->entries[0].icon_src[0] == L'\0', "empty icon_src stays empty");
    ASSERT(wcscmp(load->entries[0].alt_name, L"ff") == 0, "alt_name round-trips");

    ASSERT(load->entries[1].type == INDEX_TYPE_FILE, "type[1] (file) preserved");
    ASSERT(load->entries[1].company[0] == L'\0', "empty company round-trips empty");

    ASSERT(load->entries[2].source == ENTRY_SOURCE_SPECULATIVE, "source[2] (speculative) preserved");
    ASSERT(wcscmp(load->entries[2].name, L"Orphan \u00e9\u4e2d") == 0, "non-ASCII name preserved");
    ASSERT(wcscmp(load->entries[2].icon_src, L"icon:C:\\Windows\\System32\\imageres.dll,63") == 0,
           "icon_src[2] round-trips");

    /* index_finalize ran: search keys exist for loaded entries. */
    ASSERT(load->keys[0].name_len == 7, "search keys built on load");

    _wremove(path);
    index_free(save);
    index_free(load);
    return fails;
}

static int test_missing_file(void)
{
    int fails = 0;
    printf("  test_missing_file...\n");

    Index *load = (Index *)calloc(1, sizeof(Index));
    ASSERT(load, "alloc");
    if (!load) return fails;
    load->count = 999;   /* load must reset this */

    ASSERT(!index_cache_load_from(load, L"Z:\\no\\such\\index.bin"), "missing file -> false");
    ASSERT(load->count == 0, "missing file -> count reset to 0");

    index_free(load);
    return fails;
}

static int test_corrupt_files(void)
{
    int fails = 0;
    printf("  test_corrupt_files...\n");

    Index *save = (Index *)calloc(1, sizeof(Index));
    Index *load = (Index *)calloc(1, sizeof(Index));
    ASSERT(save && load, "alloc");
    if (!save || !load) { index_free(save); index_free(load); return fails; }

    fill_sample(save);
    wchar_t path[MAX_PATH];
    temp_path(path);
    index_cache_save_to(save, path);

    size_t n = 0;
    unsigned char *good = read_bytes(path, &n);
    ASSERT(good && n > 40, "read back the snapshot");
    if (!good) { index_free(save); index_free(load); return fails; }

    /* Truncated file. */
    write_bytes(path, good, n - 7);
    load->count = 5;
    ASSERT(!index_cache_load_from(load, path), "truncated -> false");
    ASSERT(load->count == 0, "truncated -> count 0");

    /* Wrong magic. */
    unsigned char *bad = (unsigned char *)malloc(n);
    memcpy(bad, good, n);
    bad[0] = 'X';
    write_bytes(path, bad, n);
    ASSERT(!index_cache_load_from(load, path), "wrong magic -> false");
    ASSERT(load->count == 0, "wrong magic -> count 0");

    /* Wrong version. */
    memcpy(bad, good, n);
    bad[4] = 99;
    write_bytes(path, bad, n);
    ASSERT(!index_cache_load_from(load, path), "wrong version -> false");

    /* A length field larger than the field's capacity (name_len = 5000), with
     * the hash recomputed so only the range check can reject it. */
    memcpy(bad, good, n);
    uint16_t huge = 5000;
    memcpy(bad + 20 + 2, &huge, 2);            /* record 0: name_len */
    {
        uint64_t h = 1469598103934665603ull;
        for (size_t i = 20; i < n; i++) { h ^= bad[i]; h *= 1099511628211ull; }
        memcpy(bad + 12, &h, 8);
    }
    write_bytes(path, bad, n);
    ASSERT(!index_cache_load_from(load, path), "oversized length -> false");
    ASSERT(load->count == 0, "oversized length -> count 0");

    /* Flipped payload byte: hash mismatch. */
    memcpy(bad, good, n);
    bad[n - 1] ^= 0xFF;
    write_bytes(path, bad, n);
    ASSERT(!index_cache_load_from(load, path), "bad content hash -> false");

    /* Count larger than the records present. */
    memcpy(bad, good, n);
    uint32_t big = 9;
    memcpy(bad + 8, &big, 4);
    write_bytes(path, bad, n);
    ASSERT(!index_cache_load_from(load, path), "count beyond data -> false");

    _wremove(path);
    free(bad);
    free(good);
    index_free(save);
    index_free(load);
    return fails;
}

static int test_unchanged_save_skips_write(void)
{
    int fails = 0;
    printf("  test_unchanged_save_skips_write...\n");

    Index *save = (Index *)calloc(1, sizeof(Index));
    ASSERT(save, "alloc");
    if (!save) return fails;
    fill_sample(save);

    wchar_t path[MAX_PATH];
    temp_path(path);
    ASSERT(index_cache_save_to(save, path), "first save writes");

    WIN32_FILE_ATTRIBUTE_DATA a1, a2;
    GetFileAttributesExW(path, GetFileExInfoStandard, &a1);
    Sleep(30);
    ASSERT(!index_cache_save_to(save, path), "identical index -> not written");
    GetFileAttributesExW(path, GetFileExInfoStandard, &a2);
    ASSERT(CompareFileTime(&a1.ftLastWriteTime, &a2.ftLastWriteTime) == 0,
           "file untouched by the skipped save");

    wcscpy_s(save->entries[1].name, 260, L"renamed.txt");
    ASSERT(index_cache_save_to(save, path), "changed index -> written");

    /* Deleting the file forces a rewrite even though the content is unchanged. */
    _wremove(path);
    ASSERT(index_cache_save_to(save, path), "missing file -> rewritten");

    _wremove(path);
    index_free(save);
    return fails;
}

static int test_legacy_json_migration(void)
{
    int fails = 0;
    printf("  test_legacy_json_migration...\n");

    Index *load = (Index *)calloc(1, sizeof(Index));
    ASSERT(load, "alloc");
    if (!load) return fails;

    wchar_t path[MAX_PATH];
    temp_path(path);
    const char *json =
        "{\"version\":1,\"entries\":[{\"name\":\"Old\",\"path\":\"C:\\\\old.exe\","
        "\"type\":0,\"source\":0}]}";
    write_bytes(path, json, strlen(json));
    ASSERT(index_cache_load_json_from(load, path), "v1 JSON snapshot loads");
    ASSERT(load->count == 1, "v1 count");
    ASSERT(wcscmp(load->entries[0].name, L"Old") == 0, "v1 name");
    ASSERT(load->entries[0].icon_src[0] == L'\0', "v1 missing icon_src -> empty");

    json = "{\"version\":2,\"entries\":[{\"name\":\"New\",\"path\":\"C:\\\\new.exe\","
           "\"icon_src\":\"C:\\\\other.exe\",\"type\":0,\"source\":0}]}";
    write_bytes(path, json, strlen(json));
    ASSERT(index_cache_load_json_from(load, path), "v2 JSON snapshot loads");
    ASSERT(wcscmp(load->entries[0].icon_src, L"C:\\other.exe") == 0, "v2 icon_src");

    json = "{\"version\":999,\"entries\":[]}";
    write_bytes(path, json, strlen(json));
    ASSERT(!index_cache_load_json_from(load, path), "unknown JSON version -> false");
    ASSERT(load->count == 0, "unknown version -> count 0");

    _wremove(path);
    index_free(load);
    return fails;
}

int test_index_cache_run(void)
{
    int fails = 0;
    printf("[index_cache]\n");
    fails += test_round_trip();
    fails += test_missing_file();
    fails += test_corrupt_files();
    fails += test_unchanged_save_skips_write();
    fails += test_legacy_json_migration();
    printf("[index_cache] %d failures\n\n", fails);
    return fails;
}
