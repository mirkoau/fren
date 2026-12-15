#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "svc_proto.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { printf("  FAIL: %s (line %d)\n", msg, __LINE__); fails++; } \
} while(0)

static uint8_t g_buf[SVC_MAX_MSG + 64];

static void put32(uint8_t *b, size_t off, uint32_t v) { memcpy(b + off, &v, 4); }
static void put16(uint8_t *b, size_t off, uint16_t v) { memcpy(b + off, &v, 2); }

static int test_query(void)
{
    int fails = 0;
    printf("  test_query...\n");
    SvcQuery q;
    size_t n = svc_encode_query(42, 20, L"report 2024", g_buf, sizeof(g_buf));
    ASSERT(n == SVC_HEADER_SIZE + 12 + 11 * 2, "query frame size");
    ASSERT(svc_msg_type(g_buf, n) == SVC_REQ_QUERY, "type");
    ASSERT(svc_decode_query(g_buf, n, &q), "round trip");
    ASSERT(q.gen == 42 && q.max == 20 && wcscmp(q.text, L"report 2024") == 0, "fields");

    ASSERT(svc_encode_query(1, 0, L"a", g_buf, sizeof(g_buf)) == 0, "max 0 rejected by encoder");
    ASSERT(svc_encode_query(1, SVC_MAX_ROWS + 1, L"a", g_buf, sizeof(g_buf)) == 0, "max too big rejected");
    ASSERT(svc_encode_query(1, 5, L"", g_buf, sizeof(g_buf)) == 0, "empty query rejected");
    ASSERT(svc_encode_query(1, 5, L"abc", g_buf, 12) == 0, "buffer too small");
    wchar_t big[SVC_MAX_QUERY + 2];
    for (int i = 0; i <= SVC_MAX_QUERY; i++) big[i] = L'a';
    big[SVC_MAX_QUERY + 1] = 0;
    ASSERT(svc_encode_query(1, 5, big, g_buf, sizeof(g_buf)) == 0, "257-char query rejected");
    big[SVC_MAX_QUERY] = 0;
    n = svc_encode_query(1, 5, big, g_buf, sizeof(g_buf));
    ASSERT(n == SVC_REQ_MAX_MSG && svc_decode_query(g_buf, n, &q), "256-char query accepted at the cap");

    /* malformed requests the decoder must refuse */
    n = svc_encode_query(7, 5, L"abcd", g_buf, sizeof(g_buf));
    uint8_t good[256];
    memcpy(good, g_buf, n);
    ASSERT(!svc_decode_query(good, n - 1, &q), "truncated by one byte");
    ASSERT(!svc_decode_query(good, n - 2, &q), "truncated by one char");
    ASSERT(!svc_decode_query(good, SVC_HEADER_SIZE + 8, &q), "truncated inside the fixed fields");
    ASSERT(!svc_decode_query(good, 5, &q), "shorter than a header");
    ASSERT(!svc_decode_query(NULL, 0, &q), "null buffer");
    memcpy(g_buf, good, n); g_buf[n] = 0; g_buf[n + 1] = 0;
    ASSERT(!svc_decode_query(g_buf, n + 2, &q), "trailing bytes");

    memcpy(g_buf, good, n); put32(g_buf, 12, 0);
    ASSERT(!svc_decode_query(g_buf, n, &q), "max = 0");
    memcpy(g_buf, good, n); put32(g_buf, 12, 0xFFFFFFFFu);
    ASSERT(!svc_decode_query(g_buf, n, &q), "max huge");
    memcpy(g_buf, good, n); put32(g_buf, 16, 0);
    ASSERT(!svc_decode_query(g_buf, n, &q), "qlen = 0");
    memcpy(g_buf, good, n); put32(g_buf, 16, 5);
    ASSERT(!svc_decode_query(g_buf, n, &q), "qlen larger than the payload");
    memcpy(g_buf, good, n); put32(g_buf, 16, 3);
    ASSERT(!svc_decode_query(g_buf, n, &q), "qlen smaller than the payload");
    memcpy(g_buf, good, n); put32(g_buf, 16, 0xFFFFFFFFu);
    ASSERT(!svc_decode_query(g_buf, n, &q), "qlen overflowing size arithmetic");
    memcpy(g_buf, good, n); put32(g_buf, 16, SVC_MAX_QUERY + 1);
    ASSERT(!svc_decode_query(g_buf, n, &q), "qlen over the cap");
    memcpy(g_buf, good, n); put16(g_buf, 20 + 2, 0);
    ASSERT(!svc_decode_query(g_buf, n, &q), "NUL inside the query");
    memcpy(g_buf, good, n); put32(g_buf, 0, 0xDEADBEEFu);
    ASSERT(!svc_decode_query(g_buf, n, &q), "bad magic");
    memcpy(g_buf, good, n); put16(g_buf, 4, 2);
    ASSERT(!svc_decode_query(g_buf, n, &q), "unknown version");
    memcpy(g_buf, good, n); put16(g_buf, 6, SVC_REQ_STATUS);
    ASSERT(!svc_decode_query(g_buf, n, &q), "wrong type");

    /* a pipe peer can send absolutely anything: random garbage never decodes or crashes */
    srand(12345);
    int accepted = 0;
    for (int i = 0; i < 20000; i++) {
        size_t len = (size_t)(rand() % 120);
        for (size_t k = 0; k < len; k++) g_buf[k] = (uint8_t)rand();
        if (len >= 8 && (i & 1)) { put32(g_buf, 0, SVC_MAGIC); put16(g_buf, 4, SVC_VERSION); put16(g_buf, 6, SVC_REQ_QUERY); }
        accepted += svc_decode_query(g_buf, len, &q);
    }
    ASSERT(accepted == 0, "fuzzed frames decode only when fully valid");
    return fails;
}

static int test_results(void)
{
    int fails = 0;
    printf("  test_results...\n");
    SvcRow rows[3], out[SVC_MAX_ROWS];
    memset(rows, 0, sizeof(rows));
    wcscpy(rows[0].path, L"C:\\Users\\me\\report.docx"); rows[0].flags = 0;
    wcscpy(rows[1].path, L"C:\\Users\\me\\Docs"); rows[1].flags = 1;
    wcscpy(rows[2].path, L"D:\\x"); rows[2].flags = 4;
    uint32_t gen = 0;

    size_t n = svc_encode_results(9, rows, 3, g_buf, sizeof(g_buf));
    ASSERT(n > 0 && svc_msg_type(g_buf, n) == SVC_RESP_RESULTS, "encodes");
    ASSERT(svc_decode_results(g_buf, n, &gen, out, SVC_MAX_ROWS) == 3, "decodes 3 rows");
    ASSERT(gen == 9 && wcscmp(out[1].path, L"C:\\Users\\me\\Docs") == 0 && out[1].flags == 1 && out[2].flags == 4, "fields");

    n = svc_encode_results(5, NULL, 0, g_buf, sizeof(g_buf));
    ASSERT(svc_decode_results(g_buf, n, &gen, out, SVC_MAX_ROWS) == 0 && gen == 5, "empty result set");

    ASSERT(svc_encode_results(1, rows, 3, g_buf, 20) == 0, "buffer too small");
    ASSERT(svc_encode_results(1, rows, SVC_MAX_ROWS + 1, g_buf, sizeof(g_buf)) == 0, "too many rows");
    SvcRow badrow;
    memset(&badrow, 0, sizeof(badrow));
    ASSERT(svc_encode_results(1, &badrow, 1, g_buf, sizeof(g_buf)) == 0, "empty path rejected");
    for (int i = 0; i < SVC_PATH_MAX; i++) badrow.path[i] = L'a';
    ASSERT(svc_encode_results(1, &badrow, 1, g_buf, sizeof(g_buf)) == 0, "unterminated 260-char path rejected");

    /* max-size reply fits the advertised SVC_MAX_MSG */
    static SvcRow fullrows[SVC_MAX_ROWS];
    for (int i = 0; i < SVC_MAX_ROWS; i++) {
        for (int k = 0; k < SVC_PATH_MAX - 1; k++) fullrows[i].path[k] = L'p';
        fullrows[i].path[SVC_PATH_MAX - 1] = 0;
    }
    n = svc_encode_results(1, fullrows, SVC_MAX_ROWS, g_buf, sizeof(g_buf));
    ASSERT(n == SVC_MAX_MSG, "worst-case reply == SVC_MAX_MSG");
    ASSERT(svc_decode_results(g_buf, n, &gen, out, SVC_MAX_ROWS) == SVC_MAX_ROWS, "worst-case round trip");

    n = svc_encode_results(9, rows, 3, g_buf, sizeof(g_buf));
    uint8_t good[2048];
    memcpy(good, g_buf, n);
    ASSERT(svc_decode_results(good, n - 1, &gen, out, SVC_MAX_ROWS) == -1, "truncated by a byte");
    ASSERT(svc_decode_results(good, n - 6, &gen, out, SVC_MAX_ROWS) == -1, "truncated mid-row");
    ASSERT(svc_decode_results(good, 10, &gen, out, SVC_MAX_ROWS) == -1, "truncated header fields");
    ASSERT(svc_decode_results(good, n, &gen, out, 2) == -1, "more rows than the caller can hold");
    memcpy(g_buf, good, n); g_buf[n] = 0;
    ASSERT(svc_decode_results(g_buf, n + 1, &gen, out, SVC_MAX_ROWS) == -1, "trailing byte");
    memcpy(g_buf, good, n); put32(g_buf, 12, 4);
    ASSERT(svc_decode_results(g_buf, n, &gen, out, SVC_MAX_ROWS) == -1, "count larger than the rows present");
    memcpy(g_buf, good, n); put32(g_buf, 12, 2);
    ASSERT(svc_decode_results(g_buf, n, &gen, out, SVC_MAX_ROWS) == -1, "count smaller than the rows present");
    memcpy(g_buf, good, n); put32(g_buf, 12, SVC_MAX_ROWS + 1);
    ASSERT(svc_decode_results(g_buf, n, &gen, out, 100) == -1, "count over the protocol cap");
    memcpy(g_buf, good, n); put32(g_buf, 12, 0xFFFFFFFFu);
    ASSERT(svc_decode_results(g_buf, n, &gen, out, SVC_MAX_ROWS) == -1, "absurd count");
    memcpy(g_buf, good, n); put16(g_buf, 18, 0);
    ASSERT(svc_decode_results(g_buf, n, &gen, out, SVC_MAX_ROWS) == -1, "zero path length");
    memcpy(g_buf, good, n); put16(g_buf, 18, SVC_PATH_MAX);
    ASSERT(svc_decode_results(g_buf, n, &gen, out, SVC_MAX_ROWS) == -1, "path length at the cap");
    memcpy(g_buf, good, n); put16(g_buf, 18, 0xFFFF);
    ASSERT(svc_decode_results(g_buf, n, &gen, out, SVC_MAX_ROWS) == -1, "path length past the buffer");
    memcpy(g_buf, good, n); put16(g_buf, 20, 0);
    ASSERT(svc_decode_results(g_buf, n, &gen, out, SVC_MAX_ROWS) == -1, "NUL inside a path");
    return fails;
}

static int test_status_and_create(void)
{
    int fails = 0;
    printf("  test_status_and_create...\n");
    SvcVolume v[3] = { { L'C', SVC_VOL_READY, 5000000000ULL }, { L'D', SVC_VOL_JOURNAL_ABSENT, 0 },
                       { L'E', SVC_VOL_ENUMERATING, 12 } };
    SvcVolume o[SVC_MAX_VOLUMES];
    size_t n = svc_encode_status_req(g_buf, sizeof(g_buf));
    ASSERT(n == SVC_HEADER_SIZE && svc_decode_status_req(g_buf, n), "status request");
    ASSERT(!svc_decode_status_req(g_buf, n + 1), "status request with a body");

    n = svc_encode_status(v, 3, g_buf, sizeof(g_buf));
    ASSERT(svc_decode_status(g_buf, n, o, SVC_MAX_VOLUMES) == 3, "status round trip");
    ASSERT(o[0].letter == L'C' && o[0].files == 5000000000ULL && o[1].state == SVC_VOL_JOURNAL_ABSENT, "status fields (64-bit count)");
    uint8_t good[256];
    memcpy(good, g_buf, n);
    ASSERT(svc_decode_status(good, n - 4, o, SVC_MAX_VOLUMES) == -1, "truncated status");
    ASSERT(svc_decode_status(good, n, o, 2) == -1, "more volumes than the caller holds");
    memcpy(g_buf, good, n); put32(g_buf, 8, 27);
    ASSERT(svc_decode_status(g_buf, n, o, 64) == -1, "count over the cap");
    memcpy(g_buf, good, n); put16(g_buf, 12, L'1');
    ASSERT(svc_decode_status(g_buf, n, o, SVC_MAX_VOLUMES) == -1, "bad drive letter");
    memcpy(g_buf, good, n); put16(g_buf, 14, 9);
    ASSERT(svc_decode_status(g_buf, n, o, SVC_MAX_VOLUMES) == -1, "unknown state");
    SvcVolume bad = { L'c', SVC_VOL_READY, 0 };
    ASSERT(svc_encode_status(&bad, 1, g_buf, sizeof(g_buf)) == 0, "lowercase letter rejected by the encoder");

    wchar_t letter = 0;
    n = svc_encode_create_req(L'D', g_buf, sizeof(g_buf));
    ASSERT(n == SVC_HEADER_SIZE + 8 && svc_decode_create_req(g_buf, n, &letter) && letter == L'D', "create request");
    ASSERT(svc_encode_create_req(L'1', g_buf, sizeof(g_buf)) == 0, "bad letter");
    memcpy(good, g_buf, svc_encode_create_req(L'D', g_buf, sizeof(g_buf)));
    memcpy(g_buf, good, n); put32(g_buf, 12, 0);
    ASSERT(!svc_decode_create_req(g_buf, n, &letter), "missing confirmation token refused");
    memcpy(g_buf, good, n); put32(g_buf, 12, SVC_CREATE_CONFIRM ^ 1);
    ASSERT(!svc_decode_create_req(g_buf, n, &letter), "wrong confirmation token refused");
    memcpy(g_buf, good, n); put16(g_buf, 10, 1);
    ASSERT(!svc_decode_create_req(g_buf, n, &letter), "reserved bits must be zero");
    memcpy(g_buf, good, n); put16(g_buf, 8, L'd');
    ASSERT(!svc_decode_create_req(g_buf, n, &letter), "lowercase letter refused");
    ASSERT(!svc_decode_create_req(good, n - 1, &letter), "truncated create request");
    memcpy(g_buf, good, n); g_buf[n] = 0;
    ASSERT(!svc_decode_create_req(g_buf, n + 1, &letter), "trailing byte");

    uint32_t code = 99;
    n = svc_encode_create_resp(L'D', SVC_CREATE_NOT_ALLOWED, g_buf, sizeof(g_buf));
    ASSERT(svc_decode_create_resp(g_buf, n, &letter, &code) && letter == L'D' && code == SVC_CREATE_NOT_ALLOWED, "create response");
    ASSERT(!svc_decode_create_resp(g_buf, n - 1, &letter, &code), "truncated create response");

    n = svc_encode_error(SVC_ERR_BAD_REQUEST, g_buf, sizeof(g_buf));
    ASSERT(svc_decode_error(g_buf, n, &code) && code == SVC_ERR_BAD_REQUEST, "error frame");
    ASSERT(!svc_decode_error(g_buf, n + 1, &code) && !svc_decode_error(g_buf, 9, &code), "bad error frames");
    ASSERT(svc_encode_error(1, g_buf, 8) == 0, "error frame buffer too small");
    return fails;
}

static int test_pipe_name(void)
{
    int fails = 0;
    printf("  test_pipe_name...\n");
    wchar_t n[256];
    ASSERT(svc_pipe_name(L"S-1-5-21-1-2-3-1001", n, 256) &&
           wcscmp(n, L"\\\\.\\pipe\\fren-indexer-S-1-5-21-1-2-3-1001") == 0, "name built from the SID");
    ASSERT(!svc_pipe_name(L"", n, 256), "empty");
    ASSERT(!svc_pipe_name(L"S-1-5\\..\\evil", n, 256), "path characters rejected");
    ASSERT(!svc_pipe_name(L"S-1-5-21 x", n, 256), "space rejected");
    ASSERT(!svc_pipe_name(L"X-1-5", n, 256), "must start with S-");
    ASSERT(!svc_pipe_name(L"S-1-5-21-1-2-3-1001", n, 20), "buffer too small");
    wchar_t longsid[200];
    longsid[0] = L'S'; longsid[1] = L'-';
    for (int i = 2; i < 199; i++) longsid[i] = L'1';
    longsid[199] = 0;
    ASSERT(!svc_pipe_name(longsid, n, 256), "over-long SID rejected");
    return fails;
}

int test_svc_proto_run(void)
{
    int fails = 0;
    printf("[svc_proto]\n");
    fails += test_pipe_name();
    fails += test_query();
    fails += test_results();
    fails += test_status_and_create();
    printf("[svc_proto] %d failures\n\n", fails);
    return fails;
}
