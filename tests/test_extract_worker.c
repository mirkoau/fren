#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "extract_client.h"
#include "extract_proto.h"
#include "extract_worker.h"
#include "fixtures/docs.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { printf("  FAIL: %s (line %d)\n", msg, __LINE__); fails++; } \
} while(0)

static HANDLE temp_file(const void *data, size_t n)
{
    wchar_t p[MAX_PATH];
    if (!GetTempPathW(MAX_PATH - 20, p)) return INVALID_HANDLE_VALUE;
    wcscat_s(p, MAX_PATH, L"\\worker_input");
    HANDLE h = CreateFileW(p, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS,
                           FILE_FLAG_DELETE_ON_CLOSE, NULL);
    DWORD w;
    if (h != INVALID_HANDLE_VALUE) WriteFile(h, data, (DWORD)n, &w, NULL);
    return h;
}

static ExtractStatus run(ExtractClient *c, int f, const void *data, size_t n, DWORD timeout, HANDLE cancel, DocText *t)
{
    HANDLE h = temp_file(data, n);
    if (h == INVALID_HANDLE_VALUE) { printf("    cannot create the input: %lu\n", GetLastError()); return EX_NOT_RUN; }
    ExtractStatus st = extract_client_run(c, (DocFormat)f, h, n, timeout, cancel, t);
    CloseHandle(h);
    return st;
}

static bool same_as_direct(ExtractClient *c, DocFormat f, const void *data, size_t n)
{
    DocText a = {0}, b = {0};
    ExtractStatus sa = extract_document(f, (const uint8_t *)data, n, &a);
    ExtractStatus sb = run(c, f, data, n, 20000, NULL, &b);
    bool ok = sa == sb;
    if (ok && (sa == EX_OK || sa == EX_TRUNCATED))
        ok = a.len == b.len && !memcmp(a.text, b.text, a.len) && a.mark_count == b.mark_count &&
             (!a.mark_count || !memcmp(a.marks, b.marks, (size_t)a.mark_count * sizeof(DocMark)));
    if (!ok) printf("    direct %d (%d bytes), worker %d (%d bytes)\n", sa, (int)a.len, sb, (int)b.len);
    doc_text_free(&a);
    doc_text_free(&b);
    return ok;
}

static bool text_works(ExtractClient *c) { return same_as_direct(c, DOC_TEXT, "still fine", 10); }

static bool has(const DocText *t, const char *w)
{
    size_t n = strlen(w);
    for (size_t i = 0; i + n <= t->len; i++) if (!memcmp(t->text + i, w, n)) return true;
    printf("    missing \"%s\"\n", w);
    return false;
}

static int test_formats(ExtractClient *c)
{
    int fails = 0;
    printf("  test_formats...\n");
    ASSERT(same_as_direct(c, DOC_WORD, FX_DOCX, sizeof FX_DOCX), "Word");
    ASSERT(same_as_direct(c, DOC_EXCEL, FX_XLSX, sizeof FX_XLSX), "Excel");
    ASSERT(same_as_direct(c, DOC_PPT, FX_PPTX, sizeof FX_PPTX), "PowerPoint");
    ASSERT(same_as_direct(c, DOC_EPUB, FX_EPUB, sizeof FX_EPUB), "EPUB");
    ASSERT(same_as_direct(c, DOC_EPUB, FX_EPUB_DRM, sizeof FX_EPUB_DRM), "protected");
    ASSERT(same_as_direct(c, DOC_WORD, FX_ZIP_PLAIN, sizeof FX_ZIP_PLAIN), "failed");
    ASSERT(same_as_direct(c, DOC_HTML, "<h1>a</h1><li>b", 15), "HTML");
    ASSERT(same_as_direct(c, DOC_TEXT, "", 0), "empty");

    size_t n = 5u << 20;
    char *big = (char *)malloc(n);
    if (!big) return fails + 1;
    for (size_t i = 0; i < n; i++) big[i] = i % 80 == 79 ? '\n' : (char)('a' + i % 26);
    ASSERT(same_as_direct(c, DOC_TEXT, big, n), "4 MB of text");
    free(big);
    return fails;
}

static int test_pdf(ExtractClient *c)
{
    int fails = 0;
    printf("  test_pdf...\n");
    if (!extract_pdf_available()) { printf("  FAIL: this Windows has no PDF filter\n"); return 1; }
    DocText t = {0};
    ASSERT(run(c, DOC_PDF, FX_PDF, sizeof FX_PDF, 20000, NULL, &t) == EX_OK, "two pages");
    ASSERT(has(&t, "First page alpha") && has(&t, "line bravo") && has(&t, "Second page invoice 2024"), "words");
    ASSERT(t.mark_count == 2 && t.marks[0].kind == MARK_PAGE && t.marks[0].off == 0 && t.marks[1].kind == MARK_PAGE &&
           t.marks[1].value == 2 && !memcmp(t.text + t.marks[1].off, "Second", 6), "a mark for each page");
    doc_text_free(&t);

    ASSERT(run(c, DOC_PDF, FX_PDF_COLUMNS, sizeof FX_PDF_COLUMNS, 20000, NULL, &t) == EX_OK, "two columns");
    for (int i = 0; i < 20; i++) {
        char w[16];
        sprintf_s(w, sizeof w, "left%02d", i);
        ASSERT(has(&t, w), "left column");
        sprintf_s(w, sizeof w, "right%02d", i);
        ASSERT(has(&t, w), "right column");
    }
    doc_text_free(&t);

    ASSERT(run(c, DOC_PDF, FX_PDF_ACCENTS, sizeof FX_PDF_ACCENTS, 20000, NULL, &t) == EX_OK &&
           has(&t, "Caf\xC3\xA9") && has(&t, "na\xC3\xAFve") && has(&t, "\xC5\xBElut\xC3\xBD") &&
           has(&t, "r\xC3\xA9sum\xC3\xA9"), "accents");
    doc_text_free(&t);
    ASSERT(run(c, DOC_PDF, FX_PDF_EMPTY, sizeof FX_PDF_EMPTY, 20000, NULL, &t) == EX_EMPTY, "no text");
    doc_text_free(&t);
    ASSERT(run(c, DOC_PDF, FX_PDF_LOCKED, sizeof FX_PDF_LOCKED, 20000, NULL, &t) == EX_PROTECTED, "password");
    doc_text_free(&t);
    ASSERT(run(c, DOC_PDF, "%PDF-1.4 nonsense", 17, 20000, NULL, &t) == EX_FAILED, "damaged");
    doc_text_free(&t);
    return fails;
}

static int test_isolation(ExtractClient *c)
{
    int fails = 0;
    printf("  test_isolation...\n");
    wchar_t dir[MAX_PATH], path[MAX_PATH];
    char u[MAX_PATH * 3];
    GetTempPathW(MAX_PATH - 20, dir);
    swprintf(path, MAX_PATH, L"%s\\from_worker", dir);
    WideCharToMultiByte(CP_UTF8, 0, path, -1, u, sizeof u, NULL, NULL);
    DocText t = {0};
    ASSERT(run(c, DOC_TEST_LIMITS, u, strlen(u), 20000, NULL, &t) == EX_OK, "reports");
    ASSERT(has(&t, "integrity 1000"), "low integrity");
    ASSERT(has(&t, "create denied") && GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES, "can't create files");
    ASSERT(has(&t, "input denied"), "can't write to its input");
    ASSERT(has(&t, "spawn denied"), "can't start programs");
    doc_text_free(&t);
    return fails;
}

static int test_misbehaviour(void)
{
    int fails = 0;
    printf("  test_misbehaviour...\n");
    ExtractClient *c = extract_client_create();
    ASSERT(c != NULL, "create");
    if (!c) return fails;
    DocText t = {0};
    ASSERT(run(c, DOC_TEST_CRASH, "x", 1, 20000, NULL, &t) == EX_FAILED && t.len == 0, "crash");
    ASSERT(text_works(c), "the next file works");
    ULONGLONG t0 = GetTickCount64();
    ASSERT(run(c, DOC_TEST_HANG, "x", 1, 500, NULL, &t) == EX_TIMEOUT && GetTickCount64() - t0 < 5000, "hang");
    ASSERT(text_works(c), "the next file works");
    ASSERT(run(c, DOC_TEST_ALLOC, "x", 1, 20000, NULL, &t) == EX_FAILED, "too much memory");
    ASSERT(text_works(c), "the next file works");

    HANDLE cancel = CreateEventW(NULL, TRUE, TRUE, NULL);
    t0 = GetTickCount64();
    ASSERT(run(c, DOC_TEST_HANG, "x", 1, 20000, cancel, &t) == EX_NOT_RUN && GetTickCount64() - t0 < 5000, "cancel");
    CloseHandle(cancel);
    ASSERT(extract_client_run(c, DOC_TEXT, NULL, EP_MAX_FILE + 1ull, 1000, NULL, &t) == EX_FAILED, "too large");
    ASSERT(text_works(c), "the next file works");

    for (int i = 0; i < 2; i++) run(c, DOC_TEST_CRASH, "x", 1, 20000, NULL, &t);
    ASSERT(text_works(c) && !extract_client_paused(c), "a success clears the count");
    for (int i = 0; i < 3; i++) {
        ASSERT(!extract_client_paused(c), "not yet");
        run(c, DOC_TEST_CRASH, "x", 1, 20000, NULL, &t);
    }
    ASSERT(extract_client_paused(c), "three crashes in a row pause");
    ASSERT(run(c, DOC_TEXT, "x", 1, 20000, NULL, &t) == EX_NOT_RUN, "nothing runs while paused");
    doc_text_free(&t);
    extract_client_destroy(c);
    return fails;
}

static bool reply_ok(uint32_t status, uint32_t len, uint32_t marks)
{
    uint8_t h[EP_REPLY_BYTES];
    EpReply r = { (ExtractStatus)status, len, marks };
    ep_reply_encode(&r, h);
    return ep_reply_decode(h, &r);
}

static bool body_ok(const char *text, size_t n, DocMark *m, int marks)
{
    uint8_t body[256];
    DocText t = {0};
    EpReply r = { EX_OK, (uint32_t)n, (uint32_t)marks };
    memcpy(body, text, n);
    ep_marks_encode(m, marks, body + n);
    bool ok = ep_body_decode(&r, body, ep_body_bytes(&r), &t);
    if (ok) ok = t.len == n && t.mark_count == marks;
    else if (t.len || t.mark_count) { printf("  FAIL: refused body left text behind\n"); ok = true; }
    doc_text_free(&t);
    return ok;
}

static int test_protocol(void)
{
    int fails = 0;
    printf("  test_protocol...\n");
    uint8_t q[EP_REQUEST_BYTES], h[EP_REPLY_BYTES];
    EpRequest r = { DOC_PDF, 123456, 0x1122334455667788ull }, r2;
    ep_request_encode(&r, q);
    ASSERT(ep_request_decode(q, &r2) && r2.format == DOC_PDF && r2.size == 123456 && r2.handle == r.handle, "request");
    q[0] ^= 1;
    ASSERT(!ep_request_decode(q, &r2), "request magic");
    r.size = EP_MAX_FILE + 1ull;
    ep_request_encode(&r, q);
    ASSERT(!ep_request_decode(q, &r2), "request size");

    ASSERT(reply_ok(EX_OK, 5, 1) && reply_ok(EX_TRUNCATED, DOC_TEXT_MAX, DOC_MARKS_MAX) && reply_ok(EX_FAILED, 0, 0), "valid");
    ASSERT(!reply_ok(EX_OK, DOC_TEXT_MAX + 1, 0) && !reply_ok(EX_OK, 5, DOC_MARKS_MAX + 1), "over the caps");
    ASSERT(!reply_ok(EX_OK, 0, 0) && !reply_ok(EX_FAILED, 5, 0) && !reply_ok(EX_EMPTY, 0, 1), "lengths fit the status");
    ASSERT(!reply_ok(EX_TIMEOUT, 0, 0) && !reply_ok(EX_NOT_RUN, 0, 0) && !reply_ok(99, 0, 0), "statuses only fren may set");
    EpReply e = { EX_OK, 5, 0 };
    ep_reply_encode(&e, h);
    h[1] ^= 1;
    ASSERT(!ep_reply_decode(h, &e), "reply magic");

    DocMark m[2] = { { 0, MARK_HEADING, 1 }, { 3, MARK_BULLET, 0 } };
    ASSERT(body_ok("a\xC3\xA9xy", 5, m, 2), "body");
    static const char *const BAD[] = { "\xC3", "\xC3(", "\x80", "\xC0\xAF", "\xE0\x80\xAF", "\xED\xA0\x80",
                                       "\xF4\x90\x80\x80", "\xF0\x9F\x98", "\xFF" };
    for (int i = 0; i < ARRAYSIZE(BAD); i++) ASSERT(!body_ok(BAD[i], strlen(BAD[i]), m, 0), "invalid UTF-8");
    ASSERT(body_ok("\xF0\x9F\x98\x80\xEF\xBF\xBF", 7, m, 0), "valid 4- and 3-byte characters");
    m[1].off = 2;
    ASSERT(!body_ok("a\xC3\xA9xy", 5, m, 2), "a mark inside a character");
    m[1].off = 6;
    ASSERT(!body_ok("a\xC3\xA9xy", 5, m, 2), "a mark after the end");
    m[0].off = 4; m[1].off = 3;
    ASSERT(!body_ok("a\xC3\xA9xy", 5, m, 2), "marks out of order");
    m[0].off = 0; m[0].kind = 0;
    ASSERT(!body_ok("a\xC3\xA9xy", 5, m, 2), "unknown mark");
    DocText t = {0};
    e = (EpReply){ EX_OK, 5, 0 };
    ASSERT(!ep_body_decode(&e, (const uint8_t *)"abcd", 4, &t), "short body");
    ASSERT(ep_body_decode(&e, (const uint8_t *)"a\0b\x1B" "c", 5, &t) && !memcmp(t.text, "a b c", 5), "control characters");
    doc_text_free(&t);
    return fails;
}

int test_extract_worker_run(void)
{
    int fails = 0;
    printf("[extract_worker]\n");
    fails += test_protocol();
    ExtractClient *c = extract_client_create();
    ASSERT(c != NULL, "client");
    if (c) {
        fails += test_formats(c);
        fails += test_pdf(c);
        fails += test_isolation(c);
        extract_client_destroy(c);
        fails += test_misbehaviour();
    }
    printf("[extract_worker] %d failures\n\n", fails);
    return fails;
}
