#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "file_store.h"
#include "fold.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { printf("  FAIL: %s (line %d)\n", msg, __LINE__); fails++; } \
} while(0)

static uint32_t add(FileStore *fs, uint32_t parent, const wchar_t *name, uint16_t flags)
{
    return fs_add(fs, parent, name, (int)wcslen(name), flags);
}

static int test_tree_and_paths(void)
{
    int fails = 0;
    printf("  test_tree_and_paths...\n");
    FileStore fs;
    fs_init(&fs);
    uint32_t root = add(&fs, FS_NONE, L"C:\\", FILE_REC_DIR);
    uint32_t users = add(&fs, root, L"Users", FILE_REC_DIR);
    uint32_t doc = add(&fs, users, L"Report.TXT", 0);
    uint32_t sub = add(&fs, FS_NONE, L"D:\\data", FILE_REC_DIR);
    uint32_t f2 = add(&fs, sub, L"a.bin", FILE_REC_HIDDEN);

    wchar_t p[260];
    ASSERT(fs_full_path(&fs, doc, p, 260) == 19 && wcscmp(p, L"C:\\Users\\Report.TXT") == 0,
           "root ending in backslash has no doubled separator");
    ASSERT(fs_full_path(&fs, f2, p, 260) > 0 && wcscmp(p, L"D:\\data\\a.bin") == 0, "root without backslash");
    ASSERT(fs_full_path(&fs, root, p, 260) == 3 && wcscmp(p, L"C:\\") == 0, "root path itself");
    ASSERT(fs.live == 5 && fs.count == 5, "live count");
    _Static_assert(sizeof(FileRec) == 16, "FileRec is 16 bytes");

    ASSERT(fs_find_child(&fs, users, L"report.txt", 10) == doc, "find_child is case-insensitive");
    ASSERT(fs_find_child(&fs, root, L"Users", 5) == users, "find_child finds dir");
    ASSERT(fs_find_child(&fs, root, L"nope", 4) == FS_NONE, "find_child miss");
    ASSERT(fs_find_child(&fs, users, L"Users", 5) == FS_NONE, "find_child respects parent");
    ASSERT(fs_add(&fs, 999, L"x", 1, 0) == FS_NONE, "bad parent rejected");
    ASSERT(fs_add(&fs, root, L"", 0, 0) == FS_NONE, "empty name rejected");
    fs_free(&fs);
    return fails;
}

static int test_long_path_rejected(void)
{
    int fails = 0;
    printf("  test_long_path_rejected...\n");
    FileStore fs;
    fs_init(&fs);
    uint32_t r = add(&fs, FS_NONE, L"C:\\", FILE_REC_DIR);
    uint32_t f = add(&fs, r, L"abcdefghij", 0);
    wchar_t p[14];
    ASSERT(fs_full_path(&fs, f, p, 13) == -1, "13-char path does not fit in cap 13");
    ASSERT(fs_full_path(&fs, f, p, 14) == 13, "fits in cap 14");
    fs_free(&fs);
    return fails;
}

static int test_delete_and_find(void)
{
    int fails = 0;
    printf("  test_delete_and_find...\n");
    FileStore fs;
    fs_init(&fs);
    uint32_t root = add(&fs, FS_NONE, L"C:\\", FILE_REC_DIR);
    uint32_t d = add(&fs, root, L"d", FILE_REC_DIR);
    uint32_t dd = add(&fs, d, L"inner", FILE_REC_DIR);
    uint32_t ff = add(&fs, dd, L"f.txt", 0);
    uint32_t other = add(&fs, root, L"other", 0);

    fs_mark_deleted(&fs, other);
    fs_mark_deleted(&fs, other);   /* idempotent */
    ASSERT(fs.live == 4, "single delete decrements live once");
    ASSERT(fs_find_child(&fs, root, L"other", 5) == FS_NONE, "deleted rec not findable");
    uint32_t again = add(&fs, root, L"other", 0);
    ASSERT(fs_find_child(&fs, root, L"other", 5) == again, "re-add after delete is findable");

    fs_mark_subtree_deleted(&fs, d);
    ASSERT((fs_deleted(&fs, ff)) && (fs_deleted(&fs, dd)),
           "subtree deleted");
    ASSERT(!(fs_deleted(&fs, again)) && !(fs_deleted(&fs, root)),
           "siblings and parent untouched");
    ASSERT(fs.live == 2, "live after subtree delete");
    fs_free(&fs);
    return fails;
}

static int test_compact(void)
{
    int fails = 0;
    printf("  test_compact...\n");
    FileStore fs;
    fs_init(&fs);
    uint32_t root = add(&fs, FS_NONE, L"C:\\", FILE_REC_DIR);
    uint32_t keep = add(&fs, root, L"keep", FILE_REC_DIR);
    uint32_t junk = add(&fs, root, L"junk", FILE_REC_DIR);
    for (int i = 0; i < 20; i++) {
        wchar_t n[16];
        swprintf(n, 16, L"j%d", i);
        add(&fs, junk, n, 0);
    }
    uint32_t kf = add(&fs, keep, L"file.txt", 0);
    ASSERT(!fs_needs_compact(&fs), "no compaction needed yet");
    fs_mark_subtree_deleted(&fs, junk);
    ASSERT(fs_needs_compact(&fs), "compaction needed after big delete");

    uint32_t gen = fs.generation;
    (void)kf;
    fs_compact(&fs);
    ASSERT(fs.generation == gen + 1, "generation bumped");
    ASSERT(fs.count == 3 && fs.live == 3, "only live records remain");
    uint32_t k = fs_find_child(&fs, 0, L"keep", 4);
    ASSERT(k != FS_NONE, "map rebuilt");
    uint32_t f = k == FS_NONE ? FS_NONE : fs_find_child(&fs, k, L"file.txt", 8);
    wchar_t p[64];
    ASSERT(f != FS_NONE && fs_full_path(&fs, f, p, 64) > 0 && wcscmp(p, L"C:\\keep\\file.txt") == 0,
           "path preserved after compact");
    ASSERT(fs_find_child(&fs, 0, L"junk", 4) == FS_NONE, "junk gone");
    fs_free(&fs);
    return fails;
}

static int test_append_store(void)
{
    int fails = 0;
    printf("  test_append_store...\n");
    FileStore main_fs, job;
    fs_init(&main_fs);
    fs_init(&job);
    uint32_t root = add(&main_fs, FS_NONE, L"C:\\", FILE_REC_DIR);
    add(&main_fs, root, L"top.txt", 0);

    uint32_t jd = add(&job, FS_NONE, L"Sub", FILE_REC_DIR);
    uint32_t jf = add(&job, jd, L"deep.txt", 0);
    (void)jf;
    uint32_t base = fs_append_store(&main_fs, &job, root);
    ASSERT(base == 2, "append returns base index");
    ASSERT(main_fs.count == 4 && main_fs.live == 4, "counts merged");
    uint32_t sub = fs_find_child(&main_fs, root, L"sub", 3);
    ASSERT(sub == base, "appended root is a child of new parent");
    uint32_t deep = sub == FS_NONE ? FS_NONE : fs_find_child(&main_fs, sub, L"deep.txt", 8);
    wchar_t p[64];
    ASSERT(deep != FS_NONE && fs_full_path(&main_fs, deep, p, 64) > 0 &&
           wcscmp(p, L"C:\\Sub\\deep.txt") == 0, "appended path resolves");
    fs_free(&job);
    fs_free(&main_fs);
    return fails;
}

static int test_many_records(void)
{
    int fails = 0;
    printf("  test_many_records...\n");
    FileStore fs;
    fs_init(&fs);
    uint32_t root = add(&fs, FS_NONE, L"C:\\", FILE_REC_DIR);
    int bad = 0;
    for (int i = 0; i < 100000; i++) {
        wchar_t n[24];
        swprintf(n, 24, L"file_%d.dat", i);
        if (add(&fs, root, n, 0) == FS_NONE) bad++;
    }
    ASSERT(bad == 0, "100k adds succeed");
    int miss = 0;
    for (int i = 0; i < 100000; i += 97) {
        wchar_t n[24];
        swprintf(n, 24, L"FILE_%d.DAT", i);
        if (fs_find_child(&fs, root, n, (int)wcslen(n)) == FS_NONE) miss++;
    }
    ASSERT(miss == 0, "100k lookups find everything");
    fs_trim(&fs);
    ASSERT(fs_find_child(&fs, root, L"file_5.dat", 10) != FS_NONE, "store intact after trim");
    add(&fs, root, L"one_more.dat", 0);
    ASSERT(fs.cap < fs.count + fs.count / 8, "one add after a trim doesn't double the records");
    ASSERT(fs.names_cap < fs.names_len + fs.names_len / 8, "nor the name pools");
    fs_mark_deleted(&fs, fs_find_child(&fs, root, L"file_5.dat", 10));
    fs_compact(&fs);
    ASSERT(fs.cap == fs.count && fs.names_cap == fs.names_len, "compaction leaves no slack");
    ASSERT(fs_find_child(&fs, root, L"file_99999.dat", 14) != FS_NONE, "store intact after compaction");
    size_t bytes = (size_t)fs.cap * sizeof(FileRec) + (size_t)fs.names_cap + (size_t)fs.map_cap * 4;
    printf("    (%.1f bytes/file for ~13-char names)\n", (double)bytes / 100000.0);
    fs_free(&fs);
    return fails;
}

static int test_name_encoding(void)
{
    int fails = 0;
    printf("  test_name_encoding...\n");
    static wchar_t name[FS_NAME_MAX], back[FS_NAME_BYTES], want[FS_NAME_MAX];
    static uint8_t enc[FS_NAME_BYTES + 8];
    int bad = 0;
    /* Every UTF-16 unit, unpaired surrogates included: NTFS allows them all. */
    for (int base = 1; base < 0x10000; base += FS_NAME_MAX) {
        int n = 0;
        for (; n < FS_NAME_MAX && base + n < 0x10000; n++) name[n] = (wchar_t)(base + n);
        int bytes = fs_encode_name(name, n, enc);
        if (bytes > 3 * n || fs_decode_name(enc, bytes, back) != n || wmemcmp(back, name, (size_t)n) != 0) bad++;
        fold_chars(want, name, n);
        if (fs_decode_folded(enc, bytes, back) != n || wmemcmp(back, want, (size_t)n) != 0) bad++;
    }
    ASSERT(bad == 0, "every character survives, and folds as fold.c does");

    uint8_t junk[7] = { 0xE1, 0x80, 0xFF, 0xC3, 0x80, 0x41, 0xE2 };   /* ends inside a character */
    ASSERT(fs_decode_name(junk, 7, back) <= 7 && fs_decode_folded(junk, 7, back) <= 7, "damaged bytes stay in bounds");

    FileStore fs;
    fs_init(&fs);
    static wchar_t longest[FS_NAME_MAX + 2];
    for (int i = 0; i <= FS_NAME_MAX; i++) longest[i] = 0x4E2D;
    uint32_t r = add(&fs, FS_NONE, L"C:\\", FILE_REC_DIR);
    ASSERT(fs_add(&fs, r, longest, FS_NAME_MAX + 1, 0) == FS_NONE, "over-long name rejected");
    uint32_t l = fs_add(&fs, r, longest, FS_NAME_MAX, 0);
    ASSERT(l != FS_NONE && fs_find_child(&fs, r, longest, FS_NAME_MAX) == l, "longest name works");
    wchar_t shortened[5];
    ASSERT(fs_name(&fs, l, shortened, 5) == 4 && shortened[4] == 0, "fs_name cuts to fit");
    fs_free(&fs);
    return fails;
}

int test_file_store_run(void)
{
    int fails = 0;
    printf("[file_store]\n");
    fails += test_tree_and_paths();
    fails += test_long_path_rejected();
    fails += test_delete_and_find();
    fails += test_compact();
    fails += test_append_store();
    fails += test_many_records();
    fails += test_name_encoding();
    printf("[file_store] %d failures\n\n", fails);
    return fails;
}
