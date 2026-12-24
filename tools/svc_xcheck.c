/* Cross-checks the Rust service crate (svc/) against fren's C code. Test-only; never shipped.
 *
 *   svc_xcheck gen <dir>        writes fold.bin, search.bin and frames.bin: golden vectors
 *                               produced by fold.c, file_store.c, file_search.c, svc_proto.c
 *   svc_xcheck alnum            writes the CRT's iswalnum() for all of UTF-16 to stdout (8 KiB)
 *   svc_xcheck verify <file>    decodes frames encoded by the Rust crate with svc_proto.c
 *   svc_xcheck client <pipe> query <text> <max> <gen> | status | create <letter>
 *                               one request over a (test) pipe, opened the way svc_client.c does
 *
 * After a deliberate change to search or protocol code: svc_xcheck gen svc/tests/golden,
 * then cargo test shows whether the Rust port still agrees. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wctype.h>
#include <io.h>
#include <fcntl.h>
#include "fold.h"
#include "file_store.h"
#include "file_search.h"
#include "svc_proto.h"

static uint32_t g_rng = 0x9E3779B9u;
static uint32_t rnd(uint32_t n)
{
    g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5;
    return g_rng % n;
}

static void w8(FILE *f, uint8_t v) { fwrite(&v, 1, 1, f); }
static void w16(FILE *f, uint16_t v) { fwrite(&v, 2, 1, f); }
static void w32(FILE *f, uint32_t v) { fwrite(&v, 4, 1, f); }
static void wstr(FILE *f, const wchar_t *s, int n) { w16(f, (uint16_t)n); fwrite(s, 2, (size_t)n, f); }

static FILE *open_out(const wchar_t *dir, const wchar_t *name)
{
    wchar_t p[MAX_PATH];
    _snwprintf(p, MAX_PATH - 1, L"%s\\%s", dir, name);
    p[MAX_PATH - 1] = 0;
    FILE *f = _wfopen(p, L"wb");
    if (!f) { fwprintf(stderr, L"cannot write %s\n", p); exit(2); }
    return f;
}

/* ---- fold ------------------------------------------------------------------ */

static void gen_fold(const wchar_t *dir)
{
    FILE *f = open_out(dir, L"fold.bin");
    uint32_t n = 0;
    for (uint32_t c = 0; c < 0x10000; c++) n += fold_char((wchar_t)c) != c;
    w32(f, n);   /* every code unit that isn't listed folds to itself */
    for (uint32_t c = 0; c < 0x10000; c++)
        if (fold_char((wchar_t)c) != c) { w16(f, (uint16_t)c); w16(f, (uint16_t)fold_char((wchar_t)c)); }
    for (uint32_t c = 0; c < 256; c++) w8(f, iswalnum((wint_t)c) != 0);
    fclose(f);
}

/* ---- search ---------------------------------------------------------------- */

static const wchar_t *WORDS[] = {
    L"report", L"Report", L"REPORT", L"final", L"notes", L"Budget", L"2024", L"v2", L"setup", L"readme",
    L"Caf\x00e9", L"CAFE", L"na\x00efve", L"\x00c6on", L"stra\x00df" L"e", L"\x00d8re", L"\x00ff\x00dd", L"\x0130stanbul",
    L"\x0416\x0443\x043a", L"\x0436\x0423\x041a", L"\x03a3\x03af\x03c3\x03c5\x03c6\x03bf\x03c2", L"\x65e5\x672c\x8a9e", L"\xff21\xff42\xff23",
    L"\xd83d\xde00", L"\x0100\x0101\x0141\x0142", L"a", L"ab", L"aab", L"aaab", L"x", L"node", L"index", L"main", L"lib"
};
static const wchar_t *SEPS[] = { L"", L" ", L"_", L"-", L".", L"(", L"\x2013", L"\x2019", L"\x00b7", L"\x00b2", L"\x00aa",
                                 L"\x2116", L"\x3000", L"\x00d7", L"\x00a0", L"\x00b5", L"\x0660", L"\x0301" };
static const wchar_t *EXTS[] = { L"", L".txt", L".TXT", L".docx", L".tar.gz", L".js", L".", L".\x00e9xt" };
#define PICK(a) ((a)[rnd(sizeof(a) / sizeof((a)[0]))])

static int make_name(wchar_t *out)
{
    out[0] = 0;
    if (rnd(12) == 0) wcscat(out, L".");
    int parts = 1 + (int)rnd(4);
    for (int i = 0; i < parts; i++) {
        if (i) wcscat(out, PICK(SEPS));
        wcscat(out, PICK(WORDS));
    }
    wcscat(out, PICK(EXTS));
    return (int)wcslen(out);
}

static void flip_case(wchar_t *s)
{
    for (; *s; s++) if (rnd(3) == 0) *s = (wchar_t)(rnd(2) ? towupper(*s) : towlower(*s));
}

/* Most queries come from a real record so they hit; the rest are mutated or malformed. */
static void make_query(const FileStore *fs, wchar_t *q)
{
    q[0] = 0;
    int terms = 1 + (int)(rnd(3) == 0 ? rnd(4) : 0);
    if (rnd(40) == 0) terms = 10;                 /* more than MAX_TERMS */
    uint32_t rec = rnd(fs->count);
    if (rnd(10) == 0) wcscat(q, rnd(2) ? L"  " : L"\t ");
    for (int t = 0; t < terms && wcslen(q) < 180; t++) {
        wchar_t w[300];
        if (t) wcscat(q, rnd(6) ? L" " : L" \t ");
        if (rnd(3) == 0) rec = rnd(fs->count);
        uint32_t kind = rnd(10);
        if (kind < 2 && fs_full_path(fs, rec, w, 300) > 0) {
            int len = (int)wcslen(w), a = (int)rnd((uint32_t)len), b = a + 1 + (int)rnd((uint32_t)(len - a));
            if (rnd(2)) b = len;
            w[b] = 0;
            memmove(w, w + a, (size_t)(b - a + 1) * sizeof(wchar_t));
            if (b - a > 60) w[60] = 0;
            if (rnd(2)) for (wchar_t *p = w; *p; p++) if (*p == L'\\') *p = L'/';
        } else {
            wchar_t nm[300];
            int len = fs_name(fs, rec, nm, 300), a = rnd(2) ? 0 : (int)rnd((uint32_t)len);
            int n = 1 + (int)rnd((uint32_t)(len - a));
            memcpy(w, nm + a, (size_t)n * sizeof(wchar_t));
            w[n] = 0;
            if (kind == 9 && n > 2) {             /* typo: swap or drop */
                int i = (int)rnd((uint32_t)(n - 1));
                if (rnd(2)) { wchar_t c = w[i]; w[i] = w[i + 1]; w[i + 1] = c; }
                else memmove(w + i, w + i + 1, (size_t)(n - i) * sizeof(wchar_t));
            }
        }
        flip_case(w);
        wcscat(q, w);
    }
    if (rnd(12) == 0) wcscat(q, L"   ");
    if (rnd(60) == 0) wcscpy(q, rnd(2) ? L"\\" : L" r ");
    if (rnd(60) == 0) wcscpy(q, L"\\\\");
}

static uint32_t hits_hash(const FileHit *h, int n)
{
    uint32_t x = 2166136261u;
    for (int i = 0; i < n; i++) {
        x = (x ^ h[i].rec) * 16777619u;
        x = (x ^ (uint32_t)h[i].score) * 16777619u;
    }
    return x;
}

static void gen_search(const wchar_t *dir)
{
    FILE *f = open_out(dir, L"search.bin");
    static const uint32_t sizes[] = { 900, 1500, 40, 1200 };
    const int nq = 300;
    w32(f, 4);
    for (int s = 0; s < 4; s++) {
        FileStore fs;
        fs_init(&fs);
        const wchar_t *root = s == 1 ? L"D:\\data" : L"C:\\";
        fs_add(&fs, FS_NONE, root, (int)wcslen(root), FILE_REC_DIR);
        uint32_t dirs[4000], nd = 1;
        dirs[0] = 0;
        if (s < 2) {   /* system folders: demoted under C:\, not under a chosen root */
            dirs[nd++] = fs_add(&fs, 0, L"Windows", 7, FILE_REC_DIR);
            dirs[nd++] = fs_add(&fs, 0, L"ProgramData", 11, FILE_REC_DIR);
            dirs[nd++] = fs_add(&fs, 1, L"Windows", 7, FILE_REC_DIR);
        }
        while (fs.count < sizes[s]) {
            wchar_t nm[300];
            int len = make_name(nm);
            if (s == 3) { wcscpy(nm, rnd(2) ? L"report.txt" : L"Report"); len = (int)wcslen(nm); }   /* nothing but ties */
            uint16_t fl = 0;
            if (rnd(5) == 0) fl |= FILE_REC_DIR;
            if (rnd(10) == 0) fl |= FILE_REC_HIDDEN;
            if (rnd(15) == 0) fl |= FILE_REC_SYSTEM;
            /* s == 2 is one long chain, for the depth cap */
            uint32_t parent = s == 2 ? dirs[nd - 1] : dirs[rnd(nd)];
            uint32_t id = fs_add(&fs, parent, nm, len, (uint16_t)(s == 2 ? fl | FILE_REC_DIR : fl));
            if (fs_flags(&fs, id) & FILE_REC_DIR) dirs[nd++] = id;
        }
        for (uint32_t i = 1; i < fs.count; i++) if (rnd(25) == 0) fs_mark_deleted(&fs, i);

        w32(f, fs.count);
        for (uint32_t i = 0; i < fs.count; i++) {
            wchar_t nm[300];
            int len = fs_name(&fs, i, nm, 300);
            w32(f, fs_rec(&fs, i)->parent);
            w16(f, fs_flags(&fs, i));
            wstr(f, nm, len);
        }
        w32(f, (uint32_t)nq);
        for (int i = 0; i < nq; i++) {
            wchar_t q[1024];
            FileHit h[FILE_SEARCH_MAX_K];
            if (s == 3 && i < 4) wcscpy(q, i == 0 ? L"report" : i == 1 ? L"REPORT.TXT" : i == 2 ? L"rep txt" : L"port");
            else make_query(&fs, q);
            q[SVC_MAX_QUERY] = 0;
            int n = file_search_run(&fs, q, h, FILE_SEARCH_MAX_K, NULL);
            wstr(f, q, (int)wcslen(q));
            w32(f, (uint32_t)n);
            w32(f, hits_hash(h, n));
            for (int k = 0; k < n && k < 8; k++) { w32(f, h[k].rec); w32(f, (uint32_t)h[k].score); }
        }
        fs_free(&fs);
    }
    fclose(f);
}

/* ---- protocol frames --------------------------------------------------------- */

/* Bit i set = decoder i accepts the frame. */
static uint32_t verdict(const uint8_t *b, size_t n)
{
    static SvcRow rows[SVC_MAX_ROWS];
    SvcQuery q; SvcVolume v[SVC_MAX_VOLUMES]; uint32_t g, c; wchar_t l;
    uint32_t m = 0;
    if (svc_decode_query(b, n, &q)) m |= 1;
    if (svc_decode_status_req(b, n)) m |= 2;
    if (svc_decode_create_req(b, n, &l)) m |= 4;
    if (svc_decode_results(b, n, &g, rows, SVC_MAX_ROWS) >= 0) m |= 8;
    if (svc_decode_status(b, n, v, SVC_MAX_VOLUMES) >= 0) m |= 16;
    if (svc_decode_create_resp(b, n, &l, &c)) m |= 32;
    if (svc_decode_error(b, n, &c)) m |= 64;
    return m;
}

static size_t make_frame(uint8_t *b, size_t cap)
{
    SvcRow rows[4]; SvcVolume v[5]; wchar_t s[300];
    int k;
    uint32_t kind = rnd(7), x = rnd(0xFFFFFFFFu), letter = L'A' + rnd(26);   /* drawn in a fixed order */
    switch (kind) {
    case 0:
        make_name(s);
        return svc_encode_query(x, 1 + rnd(SVC_MAX_ROWS), s, b, cap);
    case 1: return svc_encode_status_req(b, cap);
    case 2: return svc_encode_create_req((wchar_t)letter, b, cap);
    case 3:
        k = (int)rnd(5);
        for (int i = 0; i < k; i++) { make_name(rows[i].path); rows[i].flags = (uint16_t)rnd(16); }
        return svc_encode_results(x, rows, k, b, cap);
    case 4:
        k = (int)rnd(6);
        for (int i = 0; i < k; i++) {
            v[i].letter = (wchar_t)(L'A' + rnd(26));
            v[i].state = (uint16_t)rnd(4);
            v[i].files = (uint64_t)rnd(9) << 32;
            v[i].files |= rnd(0xFFFFFFFFu);
        }
        return svc_encode_status(v, k, b, cap);
    case 5: return svc_encode_create_resp((wchar_t)letter, rnd(5), b, cap);
    default: return svc_encode_error(rnd(4), b, cap);
    }
}

static void gen_frames(const wchar_t *dir)
{
    FILE *f = open_out(dir, L"frames.bin");
    static uint8_t b[SVC_MAX_MSG + 64];
    const uint32_t count = 3000;
    w32(f, count);
    for (uint32_t i = 0; i < count; i++) {
        size_t n = make_frame(b, sizeof(b));
        if (i % 3) {   /* two thirds are damaged */
            int hits = 1 + (int)rnd(2);
            for (int k = 0; k < hits; k++) {
                static const uint8_t edge[] = { 0, 1, 2, 0x7F, 0x80, 0xFF, 51, 26 };
                switch (rnd(5)) {
                case 0: { uint32_t at = rnd((uint32_t)n); b[at] ^= (uint8_t)(1u << rnd(8)); } break;
                case 1: { uint32_t at = rnd((uint32_t)n); b[at] = PICK(edge); } break;
                case 2: n = n > 1 ? 1 + rnd((uint32_t)n - 1) : n; break;
                case 3: { size_t x = 1 + rnd(4); memset(b + n, (int)rnd(256), x); n += x; } break;
                default: b[6] = (uint8_t)(1 + rnd(3)); b[7] = (uint8_t)rnd(2); break;   /* another frame type */
                }
            }
        }
        w32(f, (uint32_t)n);
        fwrite(b, 1, n, f);
        w8(f, (uint8_t)verdict(b, n));
    }
    fclose(f);
}

/* Records: u8 kind | u32 a | u32 c | expected rows/volumes | u32 len | frame. Every frame was
 * built by the Rust encoders from those fields and must decode to them here, and the C
 * encoder must produce the same bytes. */
static int verify_frames(const wchar_t *path)
{
    FILE *f = _wfopen(path, L"rb");
    if (!f) return 2;
    static uint8_t b[SVC_MAX_MSG + 64], again[SVC_MAX_MSG + 64];
    static SvcRow want[SVC_MAX_ROWS], got[SVC_MAX_ROWS];
    int bad = 0, total = 0, kind;
#define RD(p, n) do { if (fread((p), 1, (n), f) != (size_t)(n)) { fprintf(stderr, "short file\n"); fclose(f); return 2; } } while (0)
    while ((kind = fgetc(f)) != EOF) {
        uint32_t a = 0, c = 0, n = 0;
        SvcVolume vw[SVC_MAX_VOLUMES], vg[SVC_MAX_VOLUMES];
        bool ok = false;
        size_t m = 0;
        RD(&a, 4); RD(&c, 4);
        if (kind == 3) {                    /* results: a = gen, c = rows */
            if (c > SVC_MAX_ROWS) { fclose(f); return 2; }
            for (uint32_t i = 0; i < c; i++) {
                uint16_t pl;
                RD(&want[i].flags, 2); RD(&pl, 2);
                if (pl >= SVC_PATH_MAX) { fclose(f); return 2; }
                RD(want[i].path, pl * 2);
                want[i].path[pl] = 0;
            }
        } else if (kind == 4) {             /* status: c = volumes */
            if (c > SVC_MAX_VOLUMES) { fclose(f); return 2; }
            for (uint32_t i = 0; i < c; i++) { RD(&vw[i].letter, 2); RD(&vw[i].state, 2); RD(&vw[i].files, 8); }
        }
        RD(&n, 4);
        if (n > sizeof(b)) { fclose(f); return 2; }
        RD(b, n);
        if (kind == 3) {
            uint32_t g = 0;
            ok = svc_decode_results(b, n, &g, got, SVC_MAX_ROWS) == (int)c && g == a;
            for (uint32_t i = 0; ok && i < c; i++) ok = wcscmp(want[i].path, got[i].path) == 0 && want[i].flags == got[i].flags;
            m = svc_encode_results(a, want, (int)c, again, sizeof(again));
        } else if (kind == 4) {
            ok = svc_decode_status(b, n, vg, SVC_MAX_VOLUMES) == (int)c;
            for (uint32_t i = 0; ok && i < c; i++)
                ok = vw[i].letter == vg[i].letter && vw[i].state == vg[i].state && vw[i].files == vg[i].files;
            m = svc_encode_status(vw, (int)c, again, sizeof(again));
        } else if (kind == 5) {             /* create response: a = letter, c = code */
            wchar_t l; uint32_t code;
            ok = svc_decode_create_resp(b, n, &l, &code) && l == (wchar_t)a && code == c;
            m = svc_encode_create_resp((wchar_t)a, c, again, sizeof(again));
        } else if (kind == 6) {             /* error: a = code */
            uint32_t code;
            ok = svc_decode_error(b, n, &code) && code == a;
            m = svc_encode_error(a, again, sizeof(again));
        }
        ok = ok && m == n && memcmp(b, again, n) == 0;
        total++;
        if (!ok) { fprintf(stderr, "frame %d (kind %d) disagrees\n", total, kind); bad++; }
    }
    fclose(f);
    printf("%d frames, %d bad\n", total, bad);
    return bad || total == 0 ? 1 : 0;
}

/* ---- pipe client --------------------------------------------------------------- */

static int client(int argc, wchar_t **argv)
{
    static uint8_t req[SVC_REQ_MAX_MSG], resp[SVC_MAX_MSG];
    static SvcRow rows[SVC_MAX_ROWS];
    size_t n = 0;
    if (argc >= 7 && wcscmp(argv[3], L"query") == 0)
        n = svc_encode_query((uint32_t)_wtoi(argv[6]), (uint32_t)_wtoi(argv[5]), argv[4], req, sizeof(req));
    else if (argc >= 4 && wcscmp(argv[3], L"status") == 0) n = svc_encode_status_req(req, sizeof(req));
    else if (argc >= 5 && wcscmp(argv[3], L"create") == 0) n = svc_encode_create_req(argv[4][0], req, sizeof(req));
    if (!n) return 2;

    /* The exact access mask, flags and read mode of svc_client.c's connect_pipe(). */
    HANDLE h = CreateFileW(argv[2], FILE_READ_DATA | FILE_WRITE_DATA | FILE_WRITE_ATTRIBUTES, 0, NULL, OPEN_EXISTING,
                           FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IMPERSONATION, NULL);
    if (h == INVALID_HANDLE_VALUE) { fprintf(stderr, "open: %lu\n", GetLastError()); return 3; }
    DWORD mode = PIPE_READMODE_MESSAGE, io = 0;
    if (!SetNamedPipeHandleState(h, &mode, NULL, NULL)) return 3;
    OVERLAPPED ov = { .hEvent = CreateEventW(NULL, TRUE, FALSE, NULL) };
    if (!WriteFile(h, req, (DWORD)n, NULL, &ov) && GetLastError() != ERROR_IO_PENDING) return 3;
    if (!GetOverlappedResult(h, &ov, &io, TRUE) || io != n) return 3;
    ResetEvent(ov.hEvent);
    if (!ReadFile(h, resp, sizeof(resp), NULL, &ov) && GetLastError() != ERROR_IO_PENDING) return 3;
    if (!GetOverlappedResult(h, &ov, &io, TRUE)) return 3;
    CloseHandle(h);

    uint32_t gen, code; wchar_t l; SvcVolume v[SVC_MAX_VOLUMES];
    int c;
    _setmode(_fileno(stdout), _O_U8TEXT);
    if ((c = svc_decode_results(resp, io, &gen, rows, SVC_MAX_ROWS)) >= 0) {
        wprintf(L"results %u %d\n", gen, c);
        for (int i = 0; i < c; i++) wprintf(L"%u %s\n", rows[i].flags, rows[i].path);
    } else if ((c = svc_decode_status(resp, io, v, SVC_MAX_VOLUMES)) >= 0) {
        wprintf(L"status %d\n", c);
        for (int i = 0; i < c; i++) wprintf(L"%c %u %llu\n", v[i].letter, v[i].state, v[i].files);
    } else if (svc_decode_create_resp(resp, io, &l, &code)) wprintf(L"create %c %u\n", l, code);
    else if (svc_decode_error(resp, io, &code)) wprintf(L"error %u\n", code);
    else return 4;
    return 0;
}

int wmain(int argc, wchar_t **argv)
{
    if (argc == 3 && wcscmp(argv[1], L"gen") == 0) {
        gen_fold(argv[2]);
        gen_search(argv[2]);
        gen_frames(argv[2]);
        return 0;
    }
    if (argc == 2 && wcscmp(argv[1], L"alnum") == 0) {
        static uint8_t bits[8192];
        for (uint32_t c = 0; c < 0x10000; c++) if (iswalnum((wint_t)c)) bits[c >> 3] |= (uint8_t)(1u << (c & 7));
        _setmode(_fileno(stdout), _O_BINARY);
        return fwrite(bits, 1, sizeof(bits), stdout) == sizeof(bits) ? 0 : 2;
    }
    if (argc == 3 && wcscmp(argv[1], L"verify") == 0) return verify_frames(argv[2]);
    if (argc >= 4 && wcscmp(argv[1], L"client") == 0) return client(argc, argv);
    fprintf(stderr, "usage: svc_xcheck gen <dir> | alnum | verify <file> | client <pipe> ...\n");
    return 2;
}
