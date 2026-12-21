#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "everything_ipc.h"
#include "file_store.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { printf("  FAIL: %s (line %d)\n", msg, __LINE__); fails++; } \
} while(0)

typedef struct Item { DWORD flags; const wchar_t *name; const wchar_t *path; DWORD attrs; } Item;

/* Builds a LIST2 reply exactly as Everything lays it out: list header, item headers,
 * then per-item (name_len, name, path_len, path, attributes) blocks. */
static size_t build_reply(const Item *items, int n, unsigned char *buf, size_t cap)
{
    EVERYTHING_IPC_LIST2 list = { (DWORD)n, (DWORD)n, 0, EVERYTHING_FREN_REQUEST, 1 };
    size_t hdr = sizeof(list) + (size_t)n * sizeof(EVERYTHING_IPC_ITEM2);
    size_t off = hdr;
    if (hdr > cap) return 0;
    memcpy(buf, &list, sizeof(list));
    for (int i = 0; i < n; i++) {
        EVERYTHING_IPC_ITEM2 it = { items[i].flags, (DWORD)off };
        memcpy(buf + sizeof(list) + (size_t)i * sizeof(it), &it, sizeof(it));
        DWORD nl = (DWORD)wcslen(items[i].name), pl = (DWORD)wcslen(items[i].path);
        memcpy(buf + off, &nl, 4); off += 4;
        memcpy(buf + off, items[i].name, (nl + 1) * 2); off += (nl + 1) * 2;
        memcpy(buf + off, &pl, 4); off += 4;
        memcpy(buf + off, items[i].path, (pl + 1) * 2); off += (pl + 1) * 2;
        memcpy(buf + off, &items[i].attrs, 4); off += 4;
    }
    return off;
}

static int test_build_query(void)
{
    int fails = 0;
    printf("  test_build_query...\n");

    unsigned char buf[512];
    size_t n = everything_build_query2(L"report", 0x1234, EVERYTHING_REPLY_ID, 50, 0, buf, sizeof(buf));
    ASSERT(n == sizeof(EVERYTHING_IPC_QUERY2) + 7 * sizeof(wchar_t), "size = header + text + terminator");
    EVERYTHING_IPC_QUERY2 q;
    memcpy(&q, buf, sizeof(q));
    ASSERT(q.reply_hwnd == 0x1234 && q.reply_copydata_message == EVERYTHING_REPLY_ID, "reply routing");
    ASSERT(q.max_results == 50 && q.offset == 0, "paging");
    ASSERT(q.request_flags == (0x1 | 0x2 | 0x100), "name|path|attributes requested");
    ASSERT(q.sort_type == 1, "name ascending");
    _Static_assert(sizeof(EVERYTHING_IPC_QUERY2) == 28, "packed 7 DWORDs");
    ASSERT(wcscmp((const wchar_t *)(buf + sizeof(q)), L"report") == 0, "search text follows the header");

    ASSERT(everything_build_query2(L"", 1, 1, 50, 0, buf, sizeof(buf)) == 0, "empty query rejected");
    ASSERT(everything_build_query2(L"report", 1, 1, 50, 0, buf, 10) == 0, "too small a buffer rejected");
    return fails;
}

static int test_parse_reply(void)
{
    int fails = 0;
    printf("  test_parse_reply...\n");

    Item items[4] = {
        { 0, L"report.txt", L"C:\\docs", 0 },
        { EVERYTHING_IPC_FOLDER, L"src", L"C:\\", FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_HIDDEN },
        { EVERYTHING_IPC_FOLDER | EVERYTHING_IPC_ROOT, L"D:", L"", FILE_ATTRIBUTE_DIRECTORY },
        { 0, L"pagefile.sys", L"C:\\", FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_HIDDEN },
    };
    unsigned char buf[2048];
    size_t size = build_reply(items, 4, buf, sizeof(buf));
    EverythingHit hits[8];

    int n = everything_parse_list2(buf, size, hits, 8);
    ASSERT(n == 4, "four hits");
    ASSERT(n == 4 && wcscmp(hits[0].path, L"C:\\docs\\report.txt") == 0 && hits[0].flags == 0, "path + name joined");
    ASSERT(n == 4 && wcscmp(hits[1].path, L"C:\\src") == 0, "no doubled backslash after a root path");
    ASSERT(n == 4 && (hits[1].flags & FILE_REC_DIR) && (hits[1].flags & FILE_REC_HIDDEN), "folder + hidden flags");
    ASSERT(n == 4 && wcscmp(hits[2].path, L"D:\\") == 0, "drive gets its backslash");
    ASSERT(n == 4 && (hits[3].flags & FILE_REC_SYSTEM) && (hits[3].flags & FILE_REC_HIDDEN), "system flag");

    ASSERT(everything_parse_list2(buf, size, hits, 2) == 2, "max respected");
    return fails;
}

static int test_parse_malformed(void)
{
    int fails = 0;
    printf("  test_parse_malformed...\n");

    Item one[1] = { { 0, L"a.txt", L"C:\\x", 0 } };
    unsigned char buf[512];
    size_t size = build_reply(one, 1, buf, sizeof(buf));
    EverythingHit hits[4];

    ASSERT(everything_parse_list2(buf, size - 1, hits, 4) == -1, "truncated attributes");
    ASSERT(everything_parse_list2(buf, size - 8, hits, 4) == -1, "truncated text");
    ASSERT(everything_parse_list2(buf, 10, hits, 4) == -1, "shorter than the list header");
    ASSERT(everything_parse_list2(NULL, 100, hits, 4) == -1, "null data");

    unsigned char bad[512];
    memcpy(bad, buf, size);
    EVERYTHING_IPC_LIST2 l;
    memcpy(&l, bad, sizeof(l));
    l.request_flags = 0x1;                       /* a layout fren did not ask for */
    memcpy(bad, &l, sizeof(l));
    ASSERT(everything_parse_list2(bad, size, hits, 4) == -1, "unexpected request flags");

    memcpy(bad, buf, size);
    memcpy(&l, bad, sizeof(l));
    l.numitems = 1000;                           /* more items than bytes */
    memcpy(bad, &l, sizeof(l));
    ASSERT(everything_parse_list2(bad, size, hits, 4) == -1, "item count beyond the buffer");

    memcpy(bad, buf, size);
    EVERYTHING_IPC_ITEM2 it = { 0, 0xFFFFFF00u };
    memcpy(bad + sizeof(EVERYTHING_IPC_LIST2), &it, sizeof(it));
    ASSERT(everything_parse_list2(bad, size, hits, 4) == -1, "data_offset past the end");

    memcpy(bad, buf, size);
    DWORD huge = 0x7FFFFFFF;
    memcpy(bad + sizeof(EVERYTHING_IPC_LIST2) + sizeof(EVERYTHING_IPC_ITEM2), &huge, 4);
    ASSERT(everything_parse_list2(bad, size, hits, 4) == -1, "absurd name length");
    return fails;
}

int test_everything_ipc_run(void)
{
    int fails = 0;
    printf("[everything_ipc]\n");
    fails += test_build_query();
    fails += test_parse_reply();
    fails += test_parse_malformed();
    printf("[everything_ipc] %d failures\n\n", fails);
    return fails;
}
