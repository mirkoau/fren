/* Every decoder over the same frame: whatever is accepted must re-encode to the
 * identical bytes (the format has one encoding per message). */
#include "fuzz.h"
#include "svc_proto.h"

static uint8_t g_out[SVC_MAX_MSG];

static void same(size_t n, const uint8_t *data, size_t size)
{
    CHECK(n == size && memcmp(g_out, data, size) == 0);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static SvcRow rows[SVC_MAX_ROWS];
    int accepted = 0;

    SvcQuery q;
    if (svc_decode_query(data, size, &q)) {
        accepted++;
        same(svc_encode_query(q.gen, q.max, q.text, g_out, sizeof(g_out)), data, size);
    }

    uint32_t gen;
    int n = svc_decode_results(data, size, &gen, rows, SVC_MAX_ROWS);
    if (n >= 0) {
        accepted++;
        CHECK(n <= SVC_MAX_ROWS);
        same(svc_encode_results(gen, rows, n, g_out, sizeof(g_out)), data, size);
        if (n > 0) CHECK(svc_decode_results(data, size, &gen, rows, n - 1) == -1);
    }

    if (svc_decode_status_req(data, size)) {
        accepted++;
        same(svc_encode_status_req(g_out, sizeof(g_out)), data, size);
    }

    SvcVolume vol[SVC_MAX_VOLUMES];
    n = svc_decode_status(data, size, vol, SVC_MAX_VOLUMES);
    if (n >= 0) {
        accepted++;
        same(svc_encode_status(vol, n, g_out, sizeof(g_out)), data, size);
    }

    wchar_t letter;
    uint32_t code;
    if (svc_decode_create_req(data, size, &letter)) {
        accepted++;
        same(svc_encode_create_req(letter, g_out, sizeof(g_out)), data, size);
    }
    if (svc_decode_create_resp(data, size, &letter, &code)) {
        accepted++;
        same(svc_encode_create_resp(letter, code, g_out, sizeof(g_out)), data, size);
    }
    if (svc_decode_error(data, size, &code)) {
        accepted++;
        same(svc_encode_error(code, g_out, sizeof(g_out)), data, size);
    }
    CHECK(accepted <= 1);   /* one frame is never two kinds of message */
    return 0;
}
