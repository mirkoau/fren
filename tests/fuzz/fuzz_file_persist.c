#include "fuzz.h"
#include "file_persist.h"

static uint32_t serial(const wchar_t *root) { return root[0] == L'C' ? 111 : 0; }

static void check_store(const FileStore *fs, const FileRootMeta *roots, int nr)
{
    uint32_t live = 0;
    for (uint32_t i = 0; i < fs->count; i++) {
        const FileRec *r = &fs->recs[i];
        CHECK(r->parent == FS_NONE || r->parent < i);
        CHECK(r->name_len > 0 && (uint64_t)r->name_off + r->name_len <= fs->names_len);
        wchar_t path[MAX_PATH];
        int n = fs_full_path(fs, i, path, MAX_PATH);
        CHECK(n == -1 || (n > 0 && n < MAX_PATH && path[n] == L'\0'));
        if (r->flags & FILE_REC_DELETED) continue;
        live++;
        CHECK(fs_find_child(fs, r->parent, fs_name(fs, i), r->name_len) != FS_NONE);
    }
    CHECK(live == fs->live);
    for (int i = 0; i < nr; i++) {
        CHECK(roots[i].root_rec < fs->count && fs->recs[roots[i].root_rec].parent == FS_NONE);
        CHECK(roots[i].volume_serial == 111);
        CHECK(wcsnlen(roots[i].path, FILE_ROOT_PATH_MAX) < FILE_ROOT_PATH_MAX);
    }
}

static void load(const uint8_t *data, size_t size)
{
    static FileRootMeta roots[FILE_PERSIST_MAX_ROOTS];
    FileStore fs;
    int nr = -1;
    if (!file_persist_load_buffer(data, size, &fs, roots, FILE_PERSIST_MAX_ROOTS, &nr, serial)) {
        CHECK(fs.count == 0 && fs.recs == NULL && nr == 0);
        return;
    }
    CHECK(nr >= 0 && nr <= FILE_PERSIST_MAX_ROOTS);
    check_store(&fs, roots, nr);

    /* The store must stay usable, not just readable. */
    if (fs.count) {
        fs_add(&fs, 0, L"new.txt", 7, 0);
        fs_mark_subtree_deleted(&fs, fs.count / 2);
        check_store(&fs, NULL, 0);
        fs_compact(&fs);
        check_store(&fs, NULL, 0);
        CHECK(fs.live == fs.count);
    }
    fs_free(&fs);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    uint8_t *copy = (uint8_t *)malloc(size ? size : 1);   /* aligned, exact size */
    CHECK(copy != NULL);
    if (size) memcpy(copy, data, size);
    load(copy, size);
    if (size >= 4) {
        /* Again with a valid checksum so mutations reach the parser. */
        uint32_t h = 2166136261u;
        for (size_t i = 0; i < size - 4; i++) { h ^= copy[i]; h *= 16777619u; }
        memcpy(copy + size - 4, &h, 4);
        load(copy, size);
    }
    free(copy);
    return 0;
}
