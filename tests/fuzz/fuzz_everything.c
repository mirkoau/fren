#include "fuzz.h"
#include "everything_ipc.h"
#include "file_store.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static EverythingHit hits[EVERYTHING_MAX_RESULTS];
    memset(hits, 0xCC, sizeof(hits));   /* a missing terminator would be visible */
    int n = everything_parse_list2(data, size, hits, EVERYTHING_MAX_RESULTS);
    CHECK(n >= -1 && n <= EVERYTHING_MAX_RESULTS);
    for (int i = 0; i < n; i++) {
        CHECK(wcsnlen(hits[i].path, MAX_PATH) < MAX_PATH);
        CHECK((hits[i].flags & ~(FILE_REC_DIR | FILE_REC_HIDDEN | FILE_REC_SYSTEM)) == 0);
    }

    /* The request side: the search text must arrive verbatim, or not at all. */
    wchar_t text[64];
    size_t chars = size / sizeof(wchar_t);
    if (chars > 63) chars = 63;
    if (chars) memcpy(text, data, chars * sizeof(wchar_t));
    text[chars] = L'\0';
    unsigned char req[sizeof(EVERYTHING_IPC_QUERY2) + 40 * sizeof(wchar_t)];
    size_t len = wcslen(text);
    size_t r = everything_build_query2(text, 1, 2, 50, 0, req, sizeof(req));
    if (len == 0 || len + 1 > 40) CHECK(r == 0);
    else CHECK(r == sizeof(EVERYTHING_IPC_QUERY2) + (len + 1) * sizeof(wchar_t) &&
               memcmp(req + sizeof(EVERYTHING_IPC_QUERY2), text, (len + 1) * sizeof(wchar_t)) == 0);
    return 0;
}
