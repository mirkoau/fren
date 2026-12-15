#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <stdlib.h>
#include <stddef.h>
#include <string.h>
#include "usn_parse.h"
#include "usn_index.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { printf("  FAIL: %s (line %d)\n", msg, __LINE__); fails++; } \
} while(0)

/* The pure parser mirrors USN_RECORD_V2's layout; pin it to the real struct. */
_Static_assert(offsetof(USN_RECORD_V2, FileReferenceNumber) == 8, "frn offset");
_Static_assert(offsetof(USN_RECORD_V2, ParentFileReferenceNumber) == 16, "parent offset");
_Static_assert(offsetof(USN_RECORD_V2, Usn) == 24, "usn offset");
_Static_assert(offsetof(USN_RECORD_V2, Reason) == 40, "reason offset");
_Static_assert(offsetof(USN_RECORD_V2, FileAttributes) == 52, "attrs offset");
_Static_assert(offsetof(USN_RECORD_V2, FileNameLength) == 56, "name length offset");
_Static_assert(offsetof(USN_RECORD_V2, FileNameOffset) == 58, "name offset offset");
_Static_assert(offsetof(USN_RECORD_V2, FileName) == 60, "name start");
_Static_assert(USNP_REASON_FILE_CREATE == USN_REASON_FILE_CREATE, "create");
_Static_assert(USNP_REASON_FILE_DELETE == USN_REASON_FILE_DELETE, "delete");
_Static_assert(USNP_REASON_RENAME_OLD == USN_REASON_RENAME_OLD_NAME, "rename old");
_Static_assert(USNP_REASON_RENAME_NEW == USN_REASON_RENAME_NEW_NAME, "rename new");

#define DIR  USNP_ATTR_DIRECTORY

/* Builds one synthetic V2 record; returns its (8-aligned) size. */
static size_t build(uint8_t *buf, uint64_t frn, uint64_t parent, uint32_t reason, uint32_t attrs,
                    const wchar_t *name)
{
    size_t nbytes = wcslen(name) * 2;
    size_t rlen = (60 + nbytes + 7) & ~(size_t)7;
    memset(buf, 0, rlen);
    USN_RECORD_V2 h = { 0 };
    h.RecordLength = (DWORD)rlen;
    h.MajorVersion = 2;
    h.FileReferenceNumber = frn;
    h.ParentFileReferenceNumber = parent;
    h.Usn = 1234;
    h.Reason = reason;
    h.FileAttributes = attrs;
    h.FileNameLength = (WORD)nbytes;
    h.FileNameOffset = 60;
    memcpy(buf, &h, 60);
    memcpy(buf + 60, name, nbytes);
    return rlen;
}

static UsnRec rec(uint64_t frn, uint64_t parent, uint32_t reason, uint32_t attrs, const wchar_t *name)
{
    uint8_t b[600];
    UsnRec r;
    size_t used;
    size_t n = build(b, frn, parent, reason, attrs, name);
    int rc = usn_parse_record(b, n, &r, &used);
    if (rc != 1) { memset(&r, 0, sizeof(r)); }
    return r;
}

static void path_of(const UsnIndex *ix, uint64_t frn, wchar_t *out)
{
    uint32_t r = usn_index_find(ix, frn);
    out[0] = L'\0';
    if (r != FS_NONE) fs_full_path(&ix->fs, r, out, MAX_PATH);
}

static int test_parse(void)
{
    int fails = 0;
    printf("  test_parse...\n");
    uint8_t b[1024];
    UsnRec r;
    size_t used = 0;

    size_t n = build(b, 0x100000000005ULL, 5, USN_REASON_FILE_CREATE | USN_REASON_CLOSE, DIR, L"Docs");
    ASSERT(usn_parse_record(b, n, &r, &used) == 1, "valid record parses");
    ASSERT(used == n, "advances by RecordLength");
    ASSERT(r.frn == 0x100000000005ULL && r.parent_frn == 5, "frn / parent");
    ASSERT(r.reason == (USN_REASON_FILE_CREATE | USN_REASON_CLOSE) && (r.attrs & DIR), "reason / attrs");
    ASSERT(r.name_len == 4 && wcscmp(r.name, L"Docs") == 0, "name copied and terminated");

    /* two records back to back after the 8-byte header, read at an odd offset */
    uint8_t two[1100];
    memset(two, 0, sizeof(two));
    uint64_t next = 777;
    memcpy(two + 1, &next, 8);
    size_t a = build(two + 9, 10, 5, 0, 0, L"a.txt");
    size_t c = build(two + 9 + a, 11, 5, 0, 0, L"bb");
    uint64_t got = 0;
    ASSERT(usn_buffer_header(two + 1, 8 + a + c, &got) && got == 777, "buffer header (unaligned)");
    ASSERT(usn_parse_record(two + 9, a + c, &r, &used) == 1 && r.frn == 10, "first of two (unaligned)");
    ASSERT(usn_parse_record(two + 9 + used, a + c - used, &r, &used) == 1 && r.frn == 11, "second of two");
    ASSERT(!usn_buffer_header(two, 7, &got), "header needs 8 bytes");

    /* truncated: record claims more than is available */
    ASSERT(usn_parse_record(b, n - 8, &r, &used) == -1, "truncated buffer");
    ASSERT(usn_parse_record(b, 4, &r, &used) == -1, "tiny buffer");

    uint8_t m[1024];
    memcpy(m, b, n);
    DWORD z = 0;
    memcpy(m, &z, 4);
    ASSERT(usn_parse_record(m, n, &r, &used) == -1, "RecordLength 0 can't loop forever");
    DWORD odd = (DWORD)n + 1;
    memcpy(m, &odd, 4);
    ASSERT(usn_parse_record(m, n + 1, &r, &used) == -1, "unaligned RecordLength");
    DWORD big = 0x7FFFFFF8;
    memcpy(m, &big, 4);
    ASSERT(usn_parse_record(m, n, &r, &used) == -1, "RecordLength beyond buffer");

    memcpy(m, b, n);
    WORD w = 3;
    memcpy(m + 56, &w, 2);
    ASSERT(usn_parse_record(m, n, &r, &used) == -1, "odd FileNameLength");
    w = 0;
    memcpy(m + 56, &w, 2);
    ASSERT(usn_parse_record(m, n, &r, &used) == -1, "empty name");
    w = 600;
    memcpy(m + 56, &w, 2);
    ASSERT(usn_parse_record(m, n, &r, &used) == -1, "name longer than NTFS allows");
    memcpy(m + 56, b + 56, 2);
    w = 16;
    memcpy(m + 58, &w, 2);
    ASSERT(usn_parse_record(m, n, &r, &used) == -1, "name offset inside the header");
    w = 70;
    memcpy(m + 58, &w, 2);
    ASSERT(usn_parse_record(m, n, &r, &used) == -1, "name runs past RecordLength");

    n = build(m, 1, 5, 0, 0, L"a\\b");
    ASSERT(usn_parse_record(m, n, &r, &used) == -1, "backslash in a name rejected");
    n = build(m, 1, 5, 0, 0, L"ab");
    memset(m + 60, 0, 2);
    ASSERT(usn_parse_record(m, n, &r, &used) == -1, "NUL in a name rejected");

    /* names that could redirect a rebuilt path are skipped (0), never indexed */
    const wchar_t *illegal[] = { L".", L"..", L"a/b", L"a:b", L"a*", L"a?", L"a\"b", L"a<b", L"a>b", L"a|b", L"a\tb" };
    for (size_t i = 0; i < sizeof(illegal) / sizeof(illegal[0]); i++) {
        n = build(m, 1, 5, 0, 0, illegal[i]);
        r.frn = 99;
        ASSERT(usn_parse_record(m, n, &r, &used) == 0 && used == n && r.frn == 99, "illegal name skipped");
    }
    n = build(m, 1, 5, 0, 0, L"...");
    ASSERT(usn_parse_record(m, n, &r, &used) == 1, "'...' is a legal name");
    n = build(m, 1, 5, 0, 0, L".hidden");
    ASSERT(usn_parse_record(m, n, &r, &used) == 1, "leading dot is legal");

    n = build(m, 1, 5, 0, 0, L"ab");
    WORD maj = 3;
    memcpy(m + 4, &maj, 2);
    r.frn = 99;
    ASSERT(usn_parse_record(m, n, &r, &used) == 0 && used == n && r.frn == 99, "other major version skipped");

    wchar_t longname[300];
    for (int i = 0; i < 299; i++) longname[i] = L'x';
    longname[299] = 0;
    uint8_t lb[700];
    n = build(lb, 1, 5, 0, 0, longname);
    ASSERT(usn_parse_record(lb, n, &r, &used) == -1, "299-char name rejected");
    longname[255] = 0;
    n = build(lb, 1, 5, 0, 0, longname);
    ASSERT(usn_parse_record(lb, n, &r, &used) == 1 && r.name_len == 255, "255-char name accepted");
    return fails;
}

#define ROOT_FRN 0x5ULL

static int test_enum(void)
{
    int fails = 0;
    printf("  test_enum...\n");
    UsnIndex ix;
    usn_index_init(&ix);
    UsnRec recs[6];
    memset(recs, 0, sizeof(recs));
    struct { uint64_t frn, parent; uint32_t attrs; const wchar_t *name; } src[] = {
        { 40, 30, 0, L"deep.txt" }, { 30, 20, DIR, L"Sub" }, { ROOT_FRN, ROOT_FRN, DIR, L"." },
        { 20, ROOT_FRN, DIR, L"Docs" }, { 50, ROOT_FRN, USNP_ATTR_HIDDEN | USNP_ATTR_SYSTEM, L"$MFT" },
        { 60, 999, 0, L"orphan" }
    };
    usn_index_begin(&ix, L"C:\\", ROOT_FRN);
    for (int i = 0; i < 6; i++) {
        recs[i] = rec(src[i].frn, src[i].parent, 0, src[i].attrs, src[i].name);
        if (wcscmp(src[i].name, L".") == 0) {   /* the parser skips "."; hand-build the MFT's root record */
            recs[i] = (UsnRec){ .frn = src[i].frn, .parent_frn = src[i].parent, .attrs = src[i].attrs, .name_len = 1 };
            recs[i].name[0] = L'.';
        }
        ASSERT(usn_index_enum_add(&ix, &recs[i]), "enum_add");
    }
    ASSERT(usn_index_enum_finish(&ix), "enum_finish");

    wchar_t p[MAX_PATH];
    path_of(&ix, 40, p);
    ASSERT(wcscmp(p, L"C:\\Docs\\Sub\\deep.txt") == 0, "child fed before its parents resolves");
    path_of(&ix, 20, p);
    ASSERT(wcscmp(p, L"C:\\Docs") == 0, "directory path");
    path_of(&ix, 60, p);
    ASSERT(wcscmp(p, L"C:\\orphan") == 0, "unknown parent hangs off the root");
    path_of(&ix, ROOT_FRN, p);
    ASSERT(wcscmp(p, L"C:\\") == 0, "root frn maps to the root record, not '.'");
    ASSERT(ix.fs.count == 6, "root + 5 entries (the '.' record is skipped)");
    uint32_t mft = usn_index_find(&ix, 50);
    ASSERT(mft != FS_NONE && (ix.fs.recs[mft].flags & (FILE_REC_HIDDEN | FILE_REC_SYSTEM)) ==
           (FILE_REC_HIDDEN | FILE_REC_SYSTEM), "attribute flags mapped");
    uint32_t sub = usn_index_find(&ix, 30);
    ASSERT(sub != FS_NONE && (ix.fs.recs[sub].flags & FILE_REC_DIR), "directory flag mapped");
    for (uint32_t i = 0; i < ix.fs.count; i++)
        ASSERT(ix.fs.recs[i].parent == FS_NONE || ix.fs.recs[i].parent < i, "parent index below child");
    ASSERT(usn_index_find(&ix, 12345) == FS_NONE, "unknown frn");
    usn_index_free(&ix);

    /* a parent cycle and a self-parent must terminate and stay reachable */
    usn_index_init(&ix);
    usn_index_begin(&ix, L"C:\\", ROOT_FRN);
    UsnRec a = rec(70, 71, 0, DIR, L"a"), b = rec(71, 70, 0, DIR, L"b"), s = rec(72, 72, 0, 0, L"self");
    usn_index_enum_add(&ix, &a); usn_index_enum_add(&ix, &b); usn_index_enum_add(&ix, &s);
    ASSERT(usn_index_enum_finish(&ix), "cycle enumeration finishes");
    ASSERT(usn_index_find(&ix, 70) != FS_NONE && usn_index_find(&ix, 71) != FS_NONE &&
           usn_index_find(&ix, 72) != FS_NONE, "cyclic entries still indexed");
    for (uint32_t i = 0; i < ix.fs.count; i++)
        ASSERT(ix.fs.recs[i].parent == FS_NONE || ix.fs.recs[i].parent < i, "cycle: parent below child");
    usn_index_free(&ix);
    return fails;
}

static int test_apply(void)
{
    int fails = 0;
    printf("  test_apply...\n");
    UsnIndex ix;
    usn_index_init(&ix);
    usn_index_begin(&ix, L"C:\\", ROOT_FRN);
    UsnRec d = rec(20, ROOT_FRN, 0, DIR, L"Docs");
    UsnRec sd = rec(30, 20, 0, DIR, L"Sub");
    UsnRec f = rec(40, 30, 0, 0, L"deep.txt");
    usn_index_enum_add(&ix, &d); usn_index_enum_add(&ix, &sd); usn_index_enum_add(&ix, &f);
    usn_index_enum_finish(&ix);
    wchar_t p[MAX_PATH];

    /* create */
    UsnRec c = rec(100, 20, USN_REASON_FILE_CREATE, 0, L"New.txt");
    ASSERT(usn_index_apply(&ix, &c) == USN_APPLY_ADDED, "create adds");
    path_of(&ix, 100, p);
    ASSERT(wcscmp(p, L"C:\\Docs\\New.txt") == 0, "created path");
    ASSERT(usn_index_apply(&ix, &c) == USN_APPLY_IGNORED, "replayed create is idempotent");
    ASSERT(ix.fs.live == 5, "live count");

    /* a create under an unknown parent can't be placed */
    UsnRec lost = rec(101, 9999, USN_REASON_FILE_CREATE, 0, L"lost.txt");
    ASSERT(usn_index_apply(&ix, &lost) == USN_APPLY_REENUM && ix.needs_reenum, "unknown parent -> re-enumerate");
    ix.needs_reenum = false;

    /* reasons we don't act on */
    UsnRec old = rec(100, 20, USN_REASON_RENAME_OLD_NAME, 0, L"New.txt");
    ASSERT(usn_index_apply(&ix, &old) == USN_APPLY_IGNORED, "rename-old half ignored");
    UsnRec cl = rec(100, 20, USN_REASON_CLOSE, 0, L"New.txt");
    ASSERT(usn_index_apply(&ix, &cl) == USN_APPLY_IGNORED, "unrelated reason ignored");

    /* rename a file in place */
    UsnRec rn = rec(100, 20, USN_REASON_RENAME_NEW_NAME, 0, L"Renamed.txt");
    ASSERT(usn_index_apply(&ix, &rn) == USN_APPLY_RENAMED, "rename");
    path_of(&ix, 100, p);
    ASSERT(wcscmp(p, L"C:\\Docs\\Renamed.txt") == 0, "renamed path");
    ASSERT(fs_find_child(&ix.fs, usn_index_find(&ix, 20), L"new.txt", 7) == FS_NONE, "old name gone from the child map");
    ASSERT(fs_find_child(&ix.fs, usn_index_find(&ix, 20), L"RENAMED.TXT", 11) == usn_index_find(&ix, 100), "new name found");

    /* rename a directory: its children follow */
    UsnRec rd = rec(30, 20, USN_REASON_RENAME_NEW_NAME, DIR, L"Renamed Dir");
    ASSERT(usn_index_apply(&ix, &rd) == USN_APPLY_RENAMED, "directory rename");
    path_of(&ix, 40, p);
    ASSERT(wcscmp(p, L"C:\\Docs\\Renamed Dir\\deep.txt") == 0, "children keep following a renamed directory");

    /* move a directory to a parent with a lower index (the root) */
    UsnRec mv = rec(30, ROOT_FRN, USN_REASON_RENAME_NEW_NAME, DIR, L"Moved");
    ASSERT(usn_index_apply(&ix, &mv) == USN_APPLY_RENAMED, "directory move to a lower-index parent");
    path_of(&ix, 40, p);
    ASSERT(wcscmp(p, L"C:\\Moved\\deep.txt") == 0, "children follow a moved directory");

    /* move a directory under a record created later: cannot keep parent < child */
    UsnRec newdir = rec(200, ROOT_FRN, USN_REASON_FILE_CREATE, DIR, L"Later");
    usn_index_apply(&ix, &newdir);
    UsnRec mv2 = rec(30, 200, USN_REASON_RENAME_NEW_NAME, DIR, L"Moved");
    ASSERT(usn_index_apply(&ix, &mv2) == USN_APPLY_REENUM && ix.needs_reenum, "move under a later record -> re-enumerate");
    ix.needs_reenum = false;
    /* ...but a plain file can be moved there */
    UsnRec mvf = rec(40, 200, USN_REASON_RENAME_NEW_NAME, 0, L"deep.txt");
    ASSERT(usn_index_apply(&ix, &mvf) == USN_APPLY_RENAMED, "file move under a later record re-adds");
    path_of(&ix, 40, p);
    ASSERT(wcscmp(p, L"C:\\Later\\deep.txt") == 0, "moved file path");

    /* delete */
    UsnRec del = rec(100, 20, USN_REASON_FILE_DELETE | USN_REASON_CLOSE, 0, L"Renamed.txt");
    ASSERT(usn_index_apply(&ix, &del) == USN_APPLY_REMOVED, "delete");
    ASSERT(usn_index_find(&ix, 100) == FS_NONE, "deleted frn gone");
    ASSERT(usn_index_apply(&ix, &del) == USN_APPLY_IGNORED, "delete of an unknown frn ignored");
    UsnRec both = rec(300, 20, USN_REASON_FILE_CREATE | USN_REASON_FILE_DELETE, 0, L"tmp");
    ASSERT(usn_index_apply(&ix, &both) == USN_APPLY_IGNORED, "create+delete before we saw it");

    /* recreate the same frn after deletion */
    UsnRec again = rec(100, 20, USN_REASON_FILE_CREATE, 0, L"Back.txt");
    ASSERT(usn_index_apply(&ix, &again) == USN_APPLY_ADDED, "frn reused after delete");
    path_of(&ix, 100, p);
    ASSERT(wcscmp(p, L"C:\\Docs\\Back.txt") == 0, "recreated path");

    /* deleting a directory removes its subtree from lookups and the store */
    UsnRec deld = rec(30, ROOT_FRN, USN_REASON_FILE_DELETE, DIR, L"Moved");
    ASSERT(usn_index_apply(&ix, &deld) == USN_APPLY_REMOVED, "directory delete");
    ASSERT(usn_index_find(&ix, 30) == FS_NONE, "directory gone");
    /* the root can't be deleted by a stray record */
    UsnRec delroot = rec(ROOT_FRN, ROOT_FRN, USN_REASON_FILE_DELETE, DIR, L"x");
    ASSERT(usn_index_apply(&ix, &delroot) == USN_APPLY_IGNORED, "root is protected");
    usn_index_free(&ix);
    return fails;
}

static int test_compact(void)
{
    int fails = 0;
    printf("  test_compact...\n");
    UsnIndex ix;
    usn_index_init(&ix);
    usn_index_begin(&ix, L"C:\\", ROOT_FRN);
    UsnRec d = rec(20, ROOT_FRN, 0, DIR, L"Keep");
    usn_index_enum_add(&ix, &d);
    for (int i = 0; i < 40; i++) {
        wchar_t nm[32];
        _snwprintf(nm, 32, L"f%d.txt", i);
        UsnRec r = rec(1000 + i, 20, 0, 0, nm);
        usn_index_enum_add(&ix, &r);
    }
    usn_index_enum_finish(&ix);
    ASSERT(!usn_index_compact(&ix), "nothing to compact yet");

    for (int i = 0; i < 30; i++) {
        UsnRec r = rec(1000 + i, 20, USN_REASON_FILE_DELETE, 0, L"x");
        usn_index_apply(&ix, &r);
    }
    uint32_t gen = ix.fs.generation;
    ASSERT(usn_index_compact(&ix), "compacts once >25% is deleted");
    ASSERT(ix.fs.generation != gen && ix.fs.count == 12, "dropped deleted records (root + dir + 10 files)");
    ASSERT(!ix.needs_reenum, "no re-enumeration needed");
    wchar_t p[MAX_PATH];
    path_of(&ix, 1035, p);
    ASSERT(wcscmp(p, L"C:\\Keep\\f35.txt") == 0, "survivors keep their frn mapping");
    ASSERT(usn_index_find(&ix, 1005) == FS_NONE, "deleted stays gone");
    UsnRec n = rec(2000, 20, USN_REASON_FILE_CREATE, 0, L"after.txt");
    ASSERT(usn_index_apply(&ix, &n) == USN_APPLY_ADDED, "apply works after compaction");
    path_of(&ix, 2000, p);
    ASSERT(wcscmp(p, L"C:\\Keep\\after.txt") == 0, "post-compaction path");

    UsnIndex other;
    usn_index_init(&other);
    usn_index_move(&other, &ix);
    ASSERT(usn_index_find(&other, 2000) != FS_NONE && ix.fs.count == 0, "move transfers ownership");
    usn_index_free(&other);
    usn_index_free(&ix);
    return fails;
}

static int test_fs_rename(void)
{
    int fails = 0;
    printf("  test_fs_rename...\n");
    FileStore fs;
    fs_init(&fs);
    uint32_t root = fs_add(&fs, FS_NONE, L"C:\\", 3, FILE_REC_DIR);
    uint32_t a = fs_add(&fs, root, L"a", 1, FILE_REC_DIR);
    uint32_t b = fs_add(&fs, a, L"b.txt", 5, 0);
    ASSERT(fs_rename(&fs, b, root, L"c.TXT", 5), "rename + move");
    wchar_t p[MAX_PATH];
    fs_full_path(&fs, b, p, MAX_PATH);
    ASSERT(wcscmp(p, L"C:\\c.TXT") == 0, "path after rename");
    ASSERT(fs_find_child(&fs, root, L"c.txt", 5) == b && fs_find_child(&fs, a, L"b.txt", 5) == FS_NONE, "map updated");
    ASSERT(!fs_rename(&fs, a, b, L"x", 1), "parent above the record is refused");
    ASSERT(!fs_rename(&fs, a, FS_NONE, L"x", 1), "roots can't be created by rename");
    ASSERT(!fs_rename(&fs, a, root, L"", 0), "empty name refused");
    fs_free(&fs);
    return fails;
}

int test_usn_run(void)
{
    int fails = 0;
    printf("[usn]\n");
    fails += test_parse();
    fails += test_enum();
    fails += test_apply();
    fails += test_compact();
    fails += test_fs_rename();
    printf("[usn] %d failures\n\n", fails);
    return fails;
}
