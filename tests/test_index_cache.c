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

/* A private temp path for a scratch index.json. */
static void temp_json_path(wchar_t *out, int cch)
{
    wchar_t dir[MAX_PATH];
    GetTempPathW(MAX_PATH, dir);
    GetTempFileNameW(dir, L"fic", 0, out);   /* creates a unique file */
    (void)cch;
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

static int test_round_trip(void)
{
    int fails = 0;
    printf("  test_round_trip...\n");

    Index *save = (Index *)calloc(1, sizeof(Index));
    Index *load = (Index *)calloc(1, sizeof(Index));
    ASSERT(save && load, "alloc Index");
    if (!save || !load) { free(save); free(load); return fails; }

    set_entry(&save->entries[0], L"Firefox", L"C:\\Apps\\firefox.exe",
              L"Mozilla Corporation", L"Firefox", INDEX_TYPE_APP,
              ENTRY_SOURCE_TRUSTED);
    set_entry(&save->entries[1], L"notes.txt", L"D:\\docs\\notes.txt",
              L"", L"", INDEX_TYPE_FILE, ENTRY_SOURCE_TRUSTED);
    set_entry(&save->entries[2], L"Orphan", L"C:\\Program Files\\orphan.exe",
              L"Acme", L"Orphan Tool", INDEX_TYPE_APP, ENTRY_SOURCE_SPECULATIVE);
    wcscpy_s(save->entries[2].icon_src, MAX_PATH, L"icon:C:\\Windows\\System32\\imageres.dll,63");
    save->count = 3;

    wchar_t path[MAX_PATH];
    temp_json_path(path, MAX_PATH);
    index_cache_save_to(save, path);

    bool ok = index_cache_load_from(load, path);
    ASSERT(ok, "load returns true for a valid snapshot");
    ASSERT(load->count == 3, "count round-trips");

    ASSERT(wcscmp(load->entries[0].name, L"Firefox") == 0, "name[0] preserved");
    ASSERT(wcscmp(load->entries[0].path, L"C:\\Apps\\firefox.exe") == 0, "path[0] preserved");
    ASSERT(wcscmp(load->entries[0].company, L"Mozilla Corporation") == 0, "company[0] preserved");
    ASSERT(wcscmp(load->entries[0].description, L"Firefox") == 0, "description[0] preserved");
    ASSERT(load->entries[0].type == INDEX_TYPE_APP, "type[0] preserved");
    ASSERT(load->entries[0].source == ENTRY_SOURCE_TRUSTED, "source[0] preserved");

    ASSERT(load->entries[1].type == INDEX_TYPE_FILE, "type[1] (file) preserved");
    ASSERT(load->entries[1].company[0] == L'\0', "empty company round-trips empty");

    ASSERT(load->entries[2].source == ENTRY_SOURCE_SPECULATIVE, "source[2] (speculative) preserved");
    ASSERT(wcscmp(load->entries[2].path, L"C:\\Program Files\\orphan.exe") == 0, "path[2] preserved");

    ASSERT(wcscmp(load->entries[2].icon_src, L"icon:C:\\Windows\\System32\\imageres.dll,63") == 0,
           "icon_src[2] round-trips");
    ASSERT(load->entries[0].icon_src[0] == L'\0', "empty icon_src stays empty");

    _wremove(path);
    free(save);
    free(load);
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

    bool ok = index_cache_load_from(load, L"Z:\\no\\such\\index.json");
    ASSERT(!ok, "missing file -> false");
    ASSERT(load->count == 0, "missing file -> count reset to 0");

    free(load);
    return fails;
}

static int test_corrupt_and_version(void)
{
    int fails = 0;
    printf("  test_corrupt_and_version...\n");

    Index *load = (Index *)calloc(1, sizeof(Index));
    ASSERT(load, "alloc");
    if (!load) return fails;

    wchar_t path[MAX_PATH];
    temp_json_path(path, MAX_PATH);

    /* Corrupt / non-JSON. */
    FILE *f = _wfopen(path, L"wb");
    ASSERT(f != NULL, "open temp for write");
    if (f) { fputs("{ this is not valid json ]]", f); fclose(f); }
    load->count = 7;
    ASSERT(!index_cache_load_from(load, path), "corrupt JSON -> false");
    ASSERT(load->count == 0, "corrupt JSON -> count 0");

    /* Wrong version. */
    f = _wfopen(path, L"wb");
    if (f) { fputs("{\"version\":999,\"entries\":[]}", f); fclose(f); }
    load->count = 7;
    ASSERT(!index_cache_load_from(load, path), "version mismatch -> false");
    ASSERT(load->count == 0, "version mismatch -> count 0");

    /* Valid version but empty entries -> false (nothing to show), count 0. */
    f = _wfopen(path, L"wb");
    if (f) { fputs("{\"version\":1,\"entries\":[]}", f); fclose(f); }
    load->count = 7;
    ASSERT(!index_cache_load_from(load, path), "empty entries -> false");
    ASSERT(load->count == 0, "empty entries -> count 0");

    _wremove(path);
    free(load);
    return fails;
}

static int test_v1_snapshot_still_loads(void)
{
    int fails = 0;
    printf("  test_v1_snapshot_still_loads...\n");

    Index *load = (Index *)calloc(1, sizeof(Index));
    ASSERT(load, "alloc");
    if (!load) return fails;

    wchar_t path[MAX_PATH];
    temp_json_path(path, MAX_PATH);
    FILE *f = _wfopen(path, L"wb");
    if (f) {
        fputs("{\"version\":1,\"entries\":[{\"name\":\"Old\",\"path\":\"C:\\\\old.exe\","
              "\"type\":0,\"source\":0}]}", f);
        fclose(f);
    }
    ASSERT(index_cache_load_from(load, path), "v1 snapshot loads");
    ASSERT(load->count == 1, "v1 count");
    ASSERT(wcscmp(load->entries[0].name, L"Old") == 0, "v1 name");
    ASSERT(load->entries[0].icon_src[0] == L'\0', "v1 missing icon_src -> empty");

    _wremove(path);
    free(load);
    return fails;
}

int test_index_cache_run(void)
{
    int fails = 0;
    printf("[index_cache]\n");
    fails += test_round_trip();
    fails += test_missing_file();
    fails += test_corrupt_and_version();
    fails += test_v1_snapshot_still_loads();
    printf("[index_cache] %d failures\n\n", fails);
    return fails;
}
