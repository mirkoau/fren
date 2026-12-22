#include "extract_proto.h"
#include <string.h>

#define EP_MAGIC_REQUEST 0x31515846u   /* "FXQ1" */
#define EP_MAGIC_REPLY   0x31525846u   /* "FXR1" */

/* Both ends are the same program on the same PC, so plain memcpy layouts will do. */
static void put32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static void put64(uint8_t *p, uint64_t v) { memcpy(p, &v, 8); }
static uint32_t get32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint64_t get64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }

void ep_request_encode(const EpRequest *r, uint8_t out[EP_REQUEST_BYTES])
{
    memset(out, 0, EP_REQUEST_BYTES);
    put32(out, EP_MAGIC_REQUEST);
    put32(out + 4, r->format);
    put64(out + 8, r->size);
    put64(out + 16, r->handle);
}

bool ep_request_decode(const uint8_t in[EP_REQUEST_BYTES], EpRequest *r)
{
    r->format = get32(in + 4);
    r->size = get64(in + 8);
    r->handle = get64(in + 16);
    return get32(in) == EP_MAGIC_REQUEST && r->size <= EP_MAX_FILE;
}

void ep_reply_encode(const EpReply *r, uint8_t out[EP_REPLY_BYTES])
{
    memset(out, 0, EP_REPLY_BYTES);
    put32(out, EP_MAGIC_REPLY);
    put32(out + 4, (uint32_t)r->status);
    put32(out + 8, r->text_len);
    put32(out + 12, r->mark_count);
}

bool ep_reply_decode(const uint8_t in[EP_REPLY_BYTES], EpReply *r)
{
    uint32_t status = get32(in + 4);
    r->text_len = get32(in + 8);
    r->mark_count = get32(in + 12);
    r->status = EX_FAILED;
    if (get32(in) != EP_MAGIC_REPLY || status > EX_FAILED) return false;
    r->status = (ExtractStatus)status;
    if (r->status == EX_OK || r->status == EX_TRUNCATED)
        return r->text_len > 0 && r->text_len <= DOC_TEXT_MAX && r->mark_count <= DOC_MARKS_MAX;
    return r->text_len == 0 && r->mark_count == 0;
}

size_t ep_body_bytes(const EpReply *r)
{
    return r->text_len + (size_t)r->mark_count * EP_MARK_BYTES;
}

void ep_marks_encode(const DocMark *m, int count, uint8_t *out)
{
    for (int i = 0; i < count; i++, out += EP_MARK_BYTES) {
        put32(out, m[i].off);
        put32(out + 4, m[i].kind);
        put32(out + 8, m[i].value);
    }
}

static bool utf8_valid(const uint8_t *s, size_t n)
{
    for (size_t i = 0; i < n; ) {
        uint8_t c = s[i];
        int more = c < 0x80 ? 0 : c >= 0xC2 && c < 0xE0 ? 1 : c >= 0xE0 && c < 0xF0 ? 2 : c >= 0xF0 && c < 0xF5 ? 3 : -1;
        if (more < 0 || n - i <= (size_t)more) return false;
        for (int k = 1; k <= more; k++) if ((s[i + (size_t)k] & 0xC0) != 0x80) return false;
        /* Overlong forms, surrogates and values past U+10FFFF show in the second byte. */
        if ((c == 0xE0 && s[i + 1] < 0xA0) || (c == 0xED && s[i + 1] >= 0xA0) ||
            (c == 0xF0 && s[i + 1] < 0x90) || (c == 0xF4 && s[i + 1] >= 0x90)) return false;
        i += (size_t)more + 1;
    }
    return true;
}

bool ep_body_decode(const EpReply *r, const uint8_t *body, size_t n, DocText *out)
{
    if (n != ep_body_bytes(r) || !utf8_valid(body, r->text_len)) return false;
    const char *text = (const char *)body;
    const uint8_t *m = body + r->text_len;
    uint32_t at = 0;
    for (uint32_t i = 0; i < r->mark_count; i++, m += EP_MARK_BYTES) {
        uint32_t off = get32(m), kind = get32(m + 4);
        if (off < at || off > r->text_len || kind < MARK_HEADING || kind > MARK_BULLET ||
            (off < r->text_len && (body[off] & 0xC0) == 0x80)) goto bad;
        if (!doc_text_append(out, text + at, off - at) || !doc_text_mark(out, (DocMarkKind)kind, get32(m + 8))) goto bad;
        at = off;
    }
    if (!doc_text_append(out, text + at, r->text_len - at)) goto bad;
    out->truncated = r->status == EX_TRUNCATED;
    return true;
bad:
    doc_text_free(out);
    return false;
}
