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

/* Writes fs as slot 0 of path and closes it again. */
static bool save(const wchar_t *path, const FileStore *fs, const FileRootMeta *roots, int n)
{
    static FileRootMeta copy[FILE_PERSIST_MAX_ROOTS];
    FileImage img = { -1, 0 };
    FileStore out;
    if (n) memcpy(copy, roots, (size_t)n * sizeof(FileRootMeta));
    bool ok = file_persist_rewrite(path, fs, copy, &n, &img, &out);
    fs_free(&out);
    return ok;
}

static bool load(const wchar_t *path, FileStore *fs, FileRootMeta *roots, int max, int *n, FileSerialFn serial)
{
    FileImage img;
    return file_persist_load(path, fs, roots, max, n, &img, serial);
}

static void slot_file(const wchar_t *path, int slot, wchar_t *out)
{
    file_persist_slot_path(path, slot, out, MAX_PATH);
}

static void clean(const wchar_t *path)
{
    wchar_t f[MAX_PATH];
    for (int i = 0; i < 2; i++) { slot_file(path, i, f); DeleteFileW(f); }
}

static bool has_path(const FileStore *fs, const wchar_t *want)
{
    for (uint32_t i = 0; i < fs->count; i++) {
        wchar_t p[512];
        if (fs_deleted(fs, i) || fs_full_path(fs, i, p, 512) < 0) continue;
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
    ASSERT(save(path, &fs, roots, n), "save succeeds");
    ASSERT(load(path, &loaded, lr, 4, &ln, serial_both_ok), "load succeeds");
    ASSERT(ln == 2, "two roots loaded");
    ASSERT(loaded.count == 5 && loaded.live == 5, "deleted records dropped on save");
    ASSERT(has_path(&loaded, L"C:\\Users\\Caf\x00e9.txt"), "path preserved (non-ASCII)");
    ASSERT(has_path(&loaded, L"D:\\data\\b.bin"), "second root preserved");
    ASSERT(!has_path(&loaded, L"C:\\junk\\j.tmp"), "deleted record gone");
    ASSERT(ln == 2 && wcscmp(lr[0].path, L"C:\\") == 0 && lr[0].volume_serial == 111 &&
           lr[0].last_crawl == 0x01D9000000000001ull, "root meta preserved");
    ASSERT(ln == 2 && lr[1].root_rec < loaded.count &&
           fs_rec(&loaded, lr[1].root_rec)->parent == FS_NONE &&
           fs_rec(&loaded, lr[1].root_rec)->name_len == 7, "root_rec remapped correctly");
    uint32_t users = fs_find_child(&loaded, lr[0].root_rec, L"users", 5);
    ASSERT(users != FS_NONE && fs_find_child(&loaded, users, L"caf\x00e9.txt", 8) != FS_NONE,
           "child map rebuilt on load");
    uint32_t b = fs_find_child(&loaded, lr[1].root_rec, L"b.bin", 5);
    ASSERT(b != FS_NONE && (fs_flags(&loaded, b) & FILE_REC_HIDDEN), "flags preserved");
    fs_free(&loaded);
    fs_free(&fs);
    clean(path);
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
    ASSERT(save(path, &fs, NULL, 0), "saving an empty store works");
    ASSERT(load(path, &loaded, lr, 2, &ln, serial_both_ok) && loaded.count == 0 && ln == 0,
           "empty store loads");
    fs_free(&loaded);
    clean(path);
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
    ASSERT(save(path, &fs, roots, n), "save");

    wchar_t file[MAX_PATH];
    slot_file(path, 0, file);
    FILE *f = _wfopen(file, L"rb");
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *orig = (uint8_t *)malloc((size_t)sz);
    fread(orig, 1, (size_t)sz, f);
    fclose(f);

    ln = 7;
    ASSERT(!load(L"Z:\\no\\such\\files.bin", &loaded, lr, 4, &ln, serial_both_ok) &&
           loaded.count == 0 && ln == 0, "missing file -> empty");
    fs_free(&loaded);

    /* every truncation point */
    int trunc_bad = 0;
    for (long cut = 0; cut < sz; cut += (sz > 200 ? 7 : 1)) {
        f = _wfopen(file, L"wb");
        fwrite(orig, 1, (size_t)cut, f);
        fclose(f);
        ln = 7;
        bool r = load(path, &loaded, lr, 4, &ln, serial_both_ok);
        if (r || loaded.count != 0 || ln != 0) trunc_bad++;
        fs_free(&loaded);
    }
    ASSERT(trunc_bad == 0, "every truncation -> empty");

    /* single byte flips across the file */
    int flip_bad = 0;
    for (long at = 0; at < sz; at += 5) {
        uint8_t saved = orig[at];
        orig[at] ^= 0x5A;
        f = _wfopen(file, L"wb");
        fwrite(orig, 1, (size_t)sz, f);
        fclose(f);
        orig[at] = saved;
        ln = 7;
        bool r = load(path, &loaded, lr, 4, &ln, serial_both_ok);
        if (r || loaded.count != 0 || ln != 0) flip_bad++;
        fs_free(&loaded);
    }
    ASSERT(flip_bad == 0, "byte corruption -> empty");

    /* too many roots for the caller's array */
    f = _wfopen(file, L"wb");
    fwrite(orig, 1, (size_t)sz, f);
    fclose(f);
    ASSERT(!load(path, &loaded, lr, 1, &ln, serial_both_ok) && loaded.count == 0,
           "root list larger than caller capacity -> empty");
    fs_free(&loaded);

    /* garbage */
    f = _wfopen(file, L"wb");
    for (int i = 0; i < 4096; i++) fputc((i * 31 + 7) & 0xFF, f);
    fclose(f);
    ASSERT(!load(path, &loaded, lr, 4, &ln, serial_both_ok) && loaded.count == 0, "garbage -> empty");
    fs_free(&loaded);

    free(orig);
    fs_free(&fs);
    clean(path);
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
    ASSERT(save(path, &fs, roots, n), "save");

    ASSERT(load(path, &loaded, lr, 4, &ln, serial_d_changed), "load with D: changed");
    ASSERT(ln == 1 && wcscmp(lr[0].path, L"C:\\") == 0, "only the matching root remains");
    ASSERT(has_path(&loaded, L"C:\\Users\\Caf\x00e9.txt"), "C: data kept");
    ASSERT(!has_path(&loaded, L"D:\\data\\b.bin") && loaded.live == 5, "D: data discarded");
    ASSERT(ln == 1 && fs_rec(&loaded, lr[0].root_rec)->parent == FS_NONE && fs_rec(&loaded, lr[0].root_rec)->name_len == 3,
           "remaining root_rec valid");
    fs_free(&loaded);

    ASSERT(load(path, &loaded, lr, 4, &ln, serial_none), "load with no volumes available");
    ASSERT(ln == 0 && loaded.live == 0, "unavailable volumes discard everything");
    fs_free(&loaded);

    fs_free(&fs);
    clean(path);
    return fails;
}

/* Changes on top of a mapped image, folded into the next one: what the indexer does. */
static int test_rewrite_cycle(void)
{
    int fails = 0;
    printf("  test_rewrite_cycle...\n");
    wchar_t path[MAX_PATH], f0[MAX_PATH], f1[MAX_PATH];
    tmp_file(path);
    slot_file(path, 0, f0);
    slot_file(path, 1, f1);
    FileStore fs, a, b, c;
    FileRootMeta roots[4];
    FileImage img = { -1, 0 };
    int n;
    build(&fs, roots, &n);
    ASSERT(file_persist_rewrite(path, &fs, roots, &n, &img, &a) && img.slot == 0 && img.seq == 1, "first image");
    fs_free(&fs);
    ASSERT(a.base_mapped && a.base_count == 7 && a.count == 7 && !a.recs, "opened as a mapping, nothing on the heap");

    uint32_t users = fs_find_child(&a, roots[0].root_rec, L"USERS", 5);
    uint32_t junk = fs_find_child(&a, roots[0].root_rec, L"junk", 4);
    ASSERT(users != FS_NONE && junk != FS_NONE, "lookups use the stored table");
    uint32_t added = add(&a, users, L"new \x4e2d.txt", 0);
    ASSERT(added == 7 && fs_find_child(&a, users, L"NEW \x4e2d.txt", 9) == added, "added record found over the image");
    fs_mark_subtree_deleted(&a, junk);
    ASSERT(a.live == 6 && fs_find_child(&a, roots[0].root_rec, L"junk", 4) == FS_NONE, "image record deleted");
    uint32_t junk2 = add(&a, roots[0].root_rec, L"junk", FILE_REC_DIR);
    ASSERT(fs_find_child(&a, roots[0].root_rec, L"junk", 4) == junk2, "and created again");

    ASSERT(file_persist_rewrite(path, &a, roots, &n, &img, &b) && img.slot == 1 && img.seq == 2,
           "second image goes to the other file while the first is mapped");
    ASSERT(b.generation != a.generation, "records were renumbered");
    fs_free(&a);
    ASSERT(b.count == 7 && b.live == 7 && n == 2, "deleted records are gone");
    ASSERT(has_path(&b, L"C:\\Users\\new \x4e2d.txt") && has_path(&b, L"C:\\junk") &&
           !has_path(&b, L"C:\\junk\\j.tmp") && has_path(&b, L"D:\\data\\b.bin"), "contents carried over");
    wchar_t root[16];
    fs_name(&b, roots[1].root_rec, root, 16);
    ASSERT(wcscmp(root, L"D:\\data") == 0, "root_rec follows");

    /* Both files exist, as after a crash: the newer wins, and a damaged one falls back. */
    int ln;
    FileImage li;
    FileRootMeta lr[4];
    ASSERT(file_persist_load(path, &c, lr, 4, &ln, &li, serial_both_ok) && li.slot == 1 && li.seq == 2, "newest image wins");
    fs_free(&c);
    fs_free(&b);
    FILE *f = _wfopen(f1, L"r+b");
    fseek(f, 100, SEEK_SET);
    fputc(0xEE, f);
    fclose(f);
    ASSERT(file_persist_load(path, &c, lr, 4, &ln, &li, serial_both_ok) && li.slot == 0 && has_path(&c, L"C:\\junk\\j.tmp"),
           "a damaged newest image falls back to the older one");
    file_persist_drop_others(path, &li);
    ASSERT(GetFileAttributesW(f0) != INVALID_FILE_ATTRIBUTES && GetFileAttributesW(f1) == INVALID_FILE_ATTRIBUTES,
           "the other file is deleted");

    /* No room to write: the store in use must be left alone. */
    FileImage before = li;
    ASSERT(!file_persist_rewrite(L"Z:\\no\\such\\files.bin", &c, lr, &ln, &li, &a) && a.count == 0 &&
           li.slot == before.slot && ln == 2 && has_path(&c, L"C:\\junk"), "a failed rewrite changes nothing");
    fs_compact(&c);
    ASSERT(!c.base_mem && c.count == 7 && has_path(&c, L"C:\\Users\\Caf\x00e9.txt"), "compaction moves an image to the heap");
    fs_free(&c);
    clean(path);
    return fails;
}

/* A valid checksum must not make impossible sizes believable. */
static int test_impossible_sizes(void)
{
    int fails = 0;
    printf("  test_impossible_sizes...\n");
    uint64_t img[40] = { 0 };
    uint32_t *h = (uint32_t *)img;
    FileRootMeta lr[4];
    FileStore fs;
    int bad = 0;
    for (int t = 0; t < 6; t++) {
        int ln = -1;
        memset(img, 0, sizeof(img));
        h[0] = 0x464E5246u; h[1] = 2;
        h[4] = t == 0 ? 1 : 0;                       /* a root list that isn't there */
        h[5] = t == 1 ? 0x10000000u : t == 2 ? 3 : 0;
        h[6] = t == 3 ? 0xFFFFFFF0u : 0;
        h[7] = t == 4 ? 0 : t == 5 ? 0x80000000u : fs_map_size(h[5]);
        if (t == 0) h[8] = 1000;
        img[39] = file_persist_checksum((const uint8_t *)img, sizeof(img) - 8);
        if (file_persist_load_buffer((const uint8_t *)img, sizeof(img), &fs, lr, 4, &ln, NULL, serial_both_ok) ||
            fs.count != 0 || ln != 0) bad++;
        fs_free(&fs);
    }
    ASSERT(bad == 0, "every one is refused");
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
    fails += test_rewrite_cycle();
    fails += test_impossible_sizes();
    printf("[file_persist] %d failures\n\n", fails);
    return fails;
}
