#include "fuzz.h"
#include "extract_proto.h"

/* Input: a reply as the worker would send it: header, then body. */
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    EpReply r;
    EpRequest q;
    if (size >= EP_REQUEST_BYTES && ep_request_decode(data, &q)) CHECK(q.size <= EP_MAX_FILE);
    if (size < EP_REPLY_BYTES || !ep_reply_decode(data, &r)) return 0;
    CHECK(r.text_len <= DOC_TEXT_MAX && r.mark_count <= DOC_MARKS_MAX);
    size_t n = size - EP_REPLY_BYTES;
    if (n > ep_body_bytes(&r)) n = ep_body_bytes(&r);
    uint8_t *body = (uint8_t *)malloc(n ? n : 1);
    CHECK(body != NULL);
    memcpy(body, data + EP_REPLY_BYTES, n);
    DocText t = {0};
    if (ep_body_decode(&r, body, n, &t)) {
        CHECK(n == ep_body_bytes(&r) && t.len == r.text_len && t.mark_count == (int)r.mark_count);
        for (int i = 0; i < t.mark_count; i++)
            CHECK(t.marks[i].off <= t.len && (i == 0 || t.marks[i].off >= t.marks[i - 1].off));
    } else {
        CHECK(t.len == 0 && t.mark_count == 0);
    }
    doc_text_free(&t);
    free(body);
    return 0;
}
