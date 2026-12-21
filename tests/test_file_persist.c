#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>
#include "file_persist.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { printf("  FAIL: %s (line %d)\n", msg, __LINE__); fails++; } \
} while(0)

static uint32_t add(FileStore *fs, uint32_t parent, const wchar_t *name, uint16_t flags)
{
    return fs_add(fs, parent, name, (int)wcslen(name), flags);
}

/* Two roots: C:\ (serial 111) and D:\data (serial 222). */
static void build(FileStore *fs, FileRootMeta *roots, int *n)
{
    fs_init(fs);
    uint32_t c = add(fs, FS_NONE, L"C:\\", FILE_REC_DIR);
    uint32_t users = add(fs, c, L"Users", FILE_REC_DIR);
    add(fs, users, L"Caf\x00e9.txt", 0);
    uint32_t junk = add(fs, c, L"junk", FILE_REC_DIR);
    add(fs, junk, L"j.tmp", 0);
    uint32_t d = add(fs, FS_NONE, L"D:\\data", FILE_REC_DIR);
    add(fs, d, L"b.bin", FILE_REC_HIDDEN);

    memset(roots, 0, 2 * sizeof(FileRootMeta));
    wcscpy(roots[0].path, L"C:\\");
    roots[0].volume_serial = 111;
    roots[0].last_crawl = 0x01D9000000000001ull;
    roots[0].root_rec = c;
    wcscpy(roots[1].path, L"D:\\data");
    roots[1].volume_serial = 222;
    roots[1].last_crawl = 42;
    roots[1].root_rec = d;
    *n = 2;
}

static uint32_t serial_both_ok(const wchar_t *root)
{
    return root[0] == L'C' ? 111 : 222;
}

static uint32_t serial_d_changed(const wchar_t *root)
{
    return root[0] == L'C' ? 111 : 999;
}

static uint32_t serial_none(const wchar_t *root)
{
    (void)root;
    return 0;
}

static void tmp_file(wchar_t *out)
{
    wchar_t t[MAX_PATH];
    GetTempPathW(MAX_PATH, t);
    swprintf(out, MAX_PATH, L"%lsfren_persist_test_%lu.bin", t, GetCurrentProcessId());
}

static bool has_path(const FileStore *fs, const wchar_t *want)
{
    for (uint32_t i = 0; i < fs->count; i++) {
        wchar_t p[512];
        if ((fs->recs[i].flags & FILE_REC_DELETED) || fs_full_path(fs, i, p, 512) < 0) continue;
        if (wcscmp(p, want) == 0) return true;
    }
    return false;
}

static int test_round_trip(void)
{
    int fails = 0;
    printf("  test_round_trip...\n");
    wchar_t path[MAX_PATH];
    tmp_file(path);
    FileStore fs, loaded;
    FileRootMeta roots[2], lr[4];
    int n, ln = -1;
    build(&fs, roots, &n);

    fs_mark_subtree_deleted(&fs, 3);   /* C:\junk and its child */
    ASSERT(file_persist_save(path, &fs, roots, n), "save succeeds");
    ASSERT(file_persist_load(path, &loaded, lr, 4, &ln, serial_both_ok), "load succeeds");
    ASSERT(ln == 2, "two roots loaded");
    ASSERT(loaded.count == 5 && loaded.live == 5, "deleted records dropped on save");
    ASSERT(has_path(&loaded, L"C:\\Users\\Caf\x00e9.txt"), "path preserved (non-ASCII)");
    ASSERT(has_path(&loaded, L"D:\\data\\b.bin"), "second root preserved");
    ASSERT(!has_path(&loaded, L"C:\\junk\\j.tmp"), "deleted record gone");
    ASSERT(ln == 2 && wcscmp(lr[0].path, L"C:\\") == 0 && lr[0].volume_serial == 111 &&
           lr[0].last_crawl == 0x01D9000000000001ull, "root meta preserved");
    ASSERT(ln == 2 && lr[1].root_rec < loaded.count &&
           loaded.recs[lr[1].root_rec].parent == FS_NONE &&
           loaded.recs[lr[1].root_rec].name_len == 7, "root_rec remapped correctly");
    uint32_t users = fs_find_child(&loaded, lr[0].root_rec, L"users", 5);
    ASSERT(users != FS_NONE && fs_find_child(&loaded, users, L"caf\x00e9.txt", 8) != FS_NONE,
           "child map rebuilt on load");
    uint32_t b = fs_find_child(&loaded, lr[1].root_rec, L"b.bin", 5);
    ASSERT(b != FS_NONE && (loaded.recs[b].flags & FILE_REC_HIDDEN), "flags preserved");
    fs_free(&loaded);
    fs_free(&fs);
    DeleteFileW(path);
    return fails;
}

static int test_empty_store(void)
{
    int fails = 0;
    printf("  test_empty_store...\n");
    wchar_t path[MAX_PATH];
    tmp_file(path);
    FileStore fs, loaded;
    FileRootMeta lr[2];
    int ln = -1;
    fs_init(&fs);
    ASSERT(file_persist_save(path, &fs, NULL, 0), "saving an empty store works");
    ASSERT(file_persist_load(path, &loaded, lr, 2, &ln, serial_both_ok) && loaded.count == 0 && ln == 0,
           "empty store loads");
    fs_free(&loaded);
    DeleteFileW(path);
    return fails;
}

static int test_corruption(void)
{
    int fails = 0;
    printf("  test_corruption...\n");
    wchar_t path[MAX_PATH];
    tmp_file(path);
    FileStore fs, loaded;
    FileRootMeta roots[2], lr[4];
    int n, ln;
    build(&fs, roots, &n);
    ASSERT(file_persist_save(path, &fs, roots, n), "save");

    FILE *f = _wfopen(path, L"rb");
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *orig = (uint8_t *)malloc((size_t)sz);
    fread(orig, 1, (size_t)sz, f);
    fclose(f);

    ln = 7;
    ASSERT(!file_persist_load(L"Z:\\no\\such\\files.bin", &loaded, lr, 4, &ln, serial_both_ok) &&
           loaded.count == 0 && ln == 0, "missing file -> empty");
    fs_free(&loaded);

    /* every truncation point */
    int trunc_bad = 0;
    for (long cut = 0; cut < sz; cut += (sz > 200 ? 7 : 1)) {
        f = _wfopen(path, L"wb");
        fwrite(orig, 1, (size_t)cut, f);
        fclose(f);
        ln = 7;
        bool r = file_persist_load(path, &loaded, lr, 4, &ln, serial_both_ok);
        if (r || loaded.count != 0 || ln != 0) trunc_bad++;
        fs_free(&loaded);
    }
    ASSERT(trunc_bad == 0, "every truncation -> empty");

    /* single byte flips across the file */
    int flip_bad = 0;
    for (long at = 0; at < sz; at += 5) {
        uint8_t saved = orig[at];
        orig[at] ^= 0x5A;
        f = _wfopen(path, L"wb");
        fwrite(orig, 1, (size_t)sz, f);
        fclose(f);
        orig[at] = saved;
        ln = 7;
        bool r = file_persist_load(path, &loaded, lr, 4, &ln, serial_both_ok);
        if (r || loaded.count != 0 || ln != 0) flip_bad++;
        fs_free(&loaded);
    }
    ASSERT(flip_bad == 0, "byte corruption -> empty");

    /* too many roots for the caller's array */
    f = _wfopen(path, L"wb");
    fwrite(orig, 1, (size_t)sz, f);
    fclose(f);
    ASSERT(!file_persist_load(path, &loaded, lr, 1, &ln, serial_both_ok) && loaded.count == 0,
           "root list larger than caller capacity -> empty");
    fs_free(&loaded);

    /* garbage */
    f = _wfopen(path, L"wb");
    for (int i = 0; i < 4096; i++) fputc((i * 31 + 7) & 0xFF, f);
    fclose(f);
    ASSERT(!file_persist_load(path, &loaded, lr, 4, &ln, serial_both_ok) && loaded.count == 0, "garbage -> empty");
    fs_free(&loaded);

    free(orig);
    fs_free(&fs);
    DeleteFileW(path);
    return fails;
}

static int test_volume_serial_mismatch(void)
{
    int fails = 0;
    printf("  test_volume_serial_mismatch...\n");
    wchar_t path[MAX_PATH];
    tmp_file(path);
    FileStore fs, loaded;
    FileRootMeta roots[2], lr[4];
    int n, ln;
    build(&fs, roots, &n);
    ASSERT(file_persist_save(path, &fs, roots, n), "save");

    ASSERT(file_persist_load(path, &loaded, lr, 4, &ln, serial_d_changed), "load with D: changed");
    ASSERT(ln == 1 && wcscmp(lr[0].path, L"C:\\") == 0, "only the matching root remains");
    ASSERT(has_path(&loaded, L"C:\\Users\\Caf\x00e9.txt"), "C: data kept");
    ASSERT(!has_path(&loaded, L"D:\\data\\b.bin") && loaded.count == 5, "D: data discarded");
    ASSERT(ln == 1 && loaded.recs[lr[0].root_rec].parent == FS_NONE && loaded.recs[lr[0].root_rec].name_len == 3,
           "remaining root_rec valid");
    fs_free(&loaded);

    ASSERT(file_persist_load(path, &loaded, lr, 4, &ln, serial_none), "load with no volumes available");
    ASSERT(ln == 0 && loaded.count == 0, "unavailable volumes discard everything");
    fs_free(&loaded);

    fs_free(&fs);
    DeleteFileW(path);
    return fails;
}

/* The padding after an odd-sized root list can end past the data: the cursor must not
 * treat the negative remainder as a huge one. */
static int test_padding_past_end(void)
{
    int fails = 0;
    printf("  test_padding_past_end...\n");
    uint32_t img[12] = { 0x464E5246u, 1, 1, 0x100000, 0, 1, L'C', 111, 0, 0, 0 };
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < sizeof(img) - 4; i++) { h ^= ((uint8_t *)img)[i]; h *= 16777619u; }
    img[11] = h;
    FileStore fs;
    FileRootMeta lr[4];
    int ln = -1;
    ASSERT(!file_persist_load_buffer((const uint8_t *)img, sizeof(img), &fs, lr, 4, &ln, serial_both_ok) &&
           fs.count == 0 && ln == 0, "records past the end -> empty");
    return fails;
}

int test_file_persist_run(void)
{
    int fails = 0;
    printf("[file_persist]\n");
    fails += test_round_trip();
    fails += test_empty_store();
    fails += test_corruption();
    fails += test_volume_serial_mismatch();
    fails += test_padding_past_end();
    printf("[file_persist] %d failures\n\n", fails);
    return fails;
}
