/* Writes usn.bin: golden vectors from the C USN parser and index (usn_parse.c, usn_index.c)
 * for the Rust port. Those C files go away once the port is in, so this can only be rebuilt
 * from the commit that introduced it. Usage: svc_usn_golden <file> */
#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "usn_parse.h"
#include "usn_index.h"

static uint32_t g_rng = 0x1234567u;
static uint32_t rnd(uint32_t n)
{
    g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5;
    return g_rng % n;
}
static FILE *f;
static void w8(uint8_t v) { fwrite(&v, 1, 1, f); }
static void w16(uint16_t v) { fwrite(&v, 2, 1, f); }
static void w32(uint32_t v) { fwrite(&v, 4, 1, f); }
static void w64(uint64_t v) { fwrite(&v, 8, 1, f); }
static void wstr(const wchar_t *s, int n) { w16((uint16_t)n); fwrite(s, 2, (size_t)n, f); }

static size_t build(uint8_t *b, uint64_t frn, uint64_t parent, const wchar_t *name, int n)
{
    size_t rlen = (60 + (size_t)n * 2 + 7) & ~(size_t)7;
    memset(b, 0, rlen);
    USN_RECORD_V2 h = { 0 };
    h.RecordLength = (DWORD)rlen; h.MajorVersion = (WORD)(rnd(8) ? 2 : 3);
    h.FileReferenceNumber = frn; h.ParentFileReferenceNumber = parent;
    h.Usn = rnd(1u << 30); h.Reason = rnd(0xFFFFFFFFu); h.FileAttributes = rnd(0xFFFF);
    h.FileNameLength = (WORD)(n * 2); h.FileNameOffset = 60;
    memcpy(b, &h, 60);
    memcpy(b + 60, name, (size_t)n * 2);
    return rlen;
}

static void gen_parse(void)
{
    const uint32_t count = 2000;
    w32(count);
    for (uint32_t i = 0; i < count; i++) {
        uint8_t b[1024];
        wchar_t nm[256];
        int n = rnd(20) ? 1 + (int)rnd(12) : 240 + (int)rnd(16);
        static const wchar_t odd[] = L".\\/:*?\"<>|\t\x1f\x7f\x00e9\xd83d ";
        for (int k = 0; k < n; k++) { bool plain = rnd(15) != 0; nm[k] = plain ? (wchar_t)(L'a' + rnd(26)) : odd[rnd(16)]; }
        uint64_t frn = rnd(1u << 31);
        frn |= (uint64_t)rnd(99) << 48;
        size_t len = build(b, frn, rnd(1u << 31), nm, n);
        if (i % 2) {
            static const uint8_t spots[] = { 0, 1, 2, 3, 4, 5, 56, 57, 58, 59 };
            for (int k = 1 + (int)rnd(2); k > 0; k--) {
                bool field = rnd(2) != 0;
                uint32_t at = field ? spots[rnd(10)] : rnd((uint32_t)len);
                if (field) b[at] = (uint8_t)rnd(256);
                else b[at] ^= (uint8_t)(1u << rnd(8));
            }
            if (rnd(4) == 0) len = rnd((uint32_t)len + 1);
        }
        UsnRec r;
        size_t used = 0;
        int rc = usn_parse_record(b, len, &r, &used);
        w32((uint32_t)len); fwrite(b, 1, len, f);
        w32((uint32_t)rc); w32(rc < 0 ? 0 : (uint32_t)used);
        if (rc == 1) { w64(r.frn); w64(r.parent_frn); w64((uint64_t)r.usn); w32(r.reason); w32(r.attrs); wstr(r.name, r.name_len); }
    }
}

/* An FRN is a directory iff it is a multiple of 3, and only directories (or the root, or
 * something unknown) are parents. Lowercase names only: C treats a rename that differs just by case/accents as a no-op,
 * which the port deliberately does not. */
static UsnRec make_rec(uint64_t nfrn)
{
    UsnRec r;
    memset(&r, 0, sizeof(r));
    r.frn = 5 + rnd((uint32_t)nfrn);
    bool known = rnd(30) != 0;
    r.parent_frn = known ? 6 + 3 * rnd((uint32_t)nfrn / 3) : 900000 + rnd(5);
    if (rnd(6) == 0) r.parent_frn = 5;
    if (r.frn % 3 == 0) r.attrs |= USNP_ATTR_DIRECTORY;
    if (rnd(9) == 0) r.attrs |= USNP_ATTR_HIDDEN;
    if (rnd(9) == 0) r.attrs |= USNP_ATTR_SYSTEM;
    wchar_t c = (wchar_t)(L'a' + rnd(5));
    uint32_t num = rnd(40);
    r.name_len = _snwprintf(r.name, USNP_MAX_NAME, L"%c%u.%c", c, num, rnd(9) ? L'x' : 0x65e5);
    return r;
}
static void put_rec(const UsnRec *r) { w64(r->frn); w64(r->parent_frn); w32(r->reason); w32(r->attrs); wstr(r->name, r->name_len); }

static void gen_index(void)
{
    const uint32_t scenarios = 12;
    w32(scenarios);
    for (uint32_t s = 0; s < scenarios; s++) {
        uint32_t nfrn = s % 3 == 0 ? 60 : 400, nenum = s % 4 == 3 ? 0 : nfrn / 2, nops = s % 3 == 0 ? 300 : 600;
        UsnIndex ix;
        usn_index_init(&ix);
        usn_index_begin(&ix, L"C:\\", 5);
        w32(nenum);
        for (uint32_t i = 0; i < nenum; i++) {
            UsnRec r = make_rec(nfrn);
            put_rec(&r);
            usn_index_enum_add(&ix, &r);
        }
        w8(usn_index_enum_finish(&ix));
        w32(nops);
        for (uint32_t i = 0; i < nops; i++) {
            UsnRec r = make_rec(nfrn);
            static const uint32_t why[] = { USNP_REASON_FILE_CREATE, USNP_REASON_FILE_CREATE, USNP_REASON_FILE_CREATE | USNP_REASON_CLOSE,
                USNP_REASON_FILE_DELETE | USNP_REASON_CLOSE, USNP_REASON_FILE_DELETE | USNP_REASON_FILE_CREATE,
                USNP_REASON_RENAME_NEW, USNP_REASON_RENAME_NEW | USNP_REASON_CLOSE, USNP_REASON_RENAME_OLD, USNP_REASON_CLOSE };
            r.reason = why[rnd(9)];
            put_rec(&r);
            w8((uint8_t)usn_index_apply(&ix, &r));
            w8(ix.needs_reenum); w8(fs_needs_compact(&ix.fs));
            ix.needs_reenum = false;
        }
        w32(ix.fs.count); w32(ix.fs.live);
        for (uint32_t i = 0; i < ix.fs.count; i++) {
            w32(ix.fs.recs[i].parent); w16(ix.fs.recs[i].flags); wstr(fs_name(&ix.fs, i), ix.fs.recs[i].name_len);
        }
        w32(nfrn + 5);
        for (uint32_t i = 0; i < nfrn + 5; i++) w32(usn_index_find(&ix, i));
        usn_index_free(&ix);
    }
}

int wmain(int argc, wchar_t **argv)
{
    if (argc != 2 || (f = _wfopen(argv[1], L"wb")) == NULL) return 2;
    gen_parse();
    gen_index();
    return fclose(f) ? 2 : 0;
}
