#include "svc_proto.h"
#include <string.h>

typedef struct W { uint8_t *p; size_t cap, len; bool ok; } W;
typedef struct R { const uint8_t *p; size_t len, off; bool ok; } R;

static void w_init(W *w, void *buf, size_t cap, uint16_t type)
{
    w->p = (uint8_t *)buf; w->cap = buf ? cap : 0; w->len = 0; w->ok = (buf != NULL);
    uint8_t *q;
    if (w->cap < SVC_HEADER_SIZE) { w->ok = false; return; }
    q = w->p;
    uint32_t m = SVC_MAGIC; uint16_t v = SVC_VERSION;
    memcpy(q, &m, 4); memcpy(q + 4, &v, 2); memcpy(q + 6, &type, 2);
    w->len = SVC_HEADER_SIZE;
}
static void w_put(W *w, const void *d, size_t n)
{
    if (!w->ok || w->len + n > w->cap) { w->ok = false; return; }
    memcpy(w->p + w->len, d, n);
    w->len += n;
}
static void w16(W *w, uint16_t v) { w_put(w, &v, 2); }
static void w32(W *w, uint32_t v) { w_put(w, &v, 4); }
static size_t w_done(const W *w) { return w->ok ? w->len : 0; }

static void r_init(R *r, const void *buf, size_t len)
{
    r->p = (const uint8_t *)buf; r->len = len; r->off = SVC_HEADER_SIZE; r->ok = (buf != NULL);
}
static size_t r_rem(const R *r) { return r->len - r->off; }
static uint16_t r16(R *r)
{
    uint16_t v = 0;
    if (!r->ok || r_rem(r) < 2) { r->ok = false; return 0; }
    memcpy(&v, r->p + r->off, 2); r->off += 2; return v;
}
static uint32_t r32(R *r)
{
    uint32_t v = 0;
    if (!r->ok || r_rem(r) < 4) { r->ok = false; return 0; }
    memcpy(&v, r->p + r->off, 4); r->off += 4; return v;
}
/* Copies n wchars (no NUL allowed inside) into dst and NUL-terminates. */
static bool r_wstr(R *r, wchar_t *dst, uint32_t n)
{
    if (!r->ok || (size_t)n > r_rem(r) / 2) { r->ok = false; return false; }
    for (uint32_t i = 0; i < n; i++) {
        uint16_t c;
        memcpy(&c, r->p + r->off + (size_t)i * 2, 2);
        if (c == 0) { r->ok = false; return false; }
        dst[i] = (wchar_t)c;
    }
    dst[n] = L'\0';
    r->off += (size_t)n * 2;
    return true;
}
static bool r_end(const R *r) { return r->ok && r->off == r->len; }

bool svc_pipe_name(const wchar_t *sid, wchar_t *out, size_t cap)
{
    if (!sid || !out || cap == 0) return false;
    size_t n = wcsnlen(sid, SVC_SID_MAX);
    if (n < 3 || n >= SVC_SID_MAX || sid[0] != L'S' || sid[1] != L'-') return false;
    for (size_t i = 2; i < n; i++)
        if (!((sid[i] >= L'0' && sid[i] <= L'9') || sid[i] == L'-')) return false;
    size_t pl = wcslen(SVC_PIPE_PREFIX);
    if (pl + n + 1 > cap) return false;
    wcscpy(out, SVC_PIPE_PREFIX);
    wcscpy(out + pl, sid);
    return true;
}

int svc_msg_type(const void *buf, size_t len)
{
    if (!buf || len < SVC_HEADER_SIZE) return -1;
    uint32_t m; uint16_t v, t;
    memcpy(&m, buf, 4); memcpy(&v, (const uint8_t *)buf + 4, 2); memcpy(&t, (const uint8_t *)buf + 6, 2);
    if (m != SVC_MAGIC || v != SVC_VERSION) return -1;
    return t;
}

static bool header_is(const void *buf, size_t len, int type)
{
    return svc_msg_type(buf, len) == type;
}

static bool valid_letter(wchar_t c) { return c >= L'A' && c <= L'Z'; }

size_t svc_encode_query(uint32_t gen, uint32_t max, const wchar_t *text, void *buf, size_t cap)
{
    if (!text || max < 1 || max > SVC_MAX_ROWS) return 0;
    size_t n = wcslen(text);
    if (n == 0 || n > SVC_MAX_QUERY) return 0;
    W w; w_init(&w, buf, cap, SVC_REQ_QUERY);
    w32(&w, gen); w32(&w, max); w32(&w, (uint32_t)n);
    for (size_t i = 0; i < n; i++) w16(&w, (uint16_t)text[i]);
    return w_done(&w);
}

bool svc_decode_query(const void *buf, size_t len, SvcQuery *out)
{
    if (!out || !header_is(buf, len, SVC_REQ_QUERY)) return false;
    R r; r_init(&r, buf, len);
    uint32_t gen = r32(&r), max = r32(&r), qlen = r32(&r);
    if (!r.ok || max < 1 || max > SVC_MAX_ROWS || qlen == 0 || qlen > SVC_MAX_QUERY) return false;
    if (r_rem(&r) != (size_t)qlen * 2) return false;   /* exact length, no trailing bytes */
    if (!r_wstr(&r, out->text, qlen) || !r_end(&r)) return false;
    out->gen = gen;
    out->max = max;
    return true;
}

size_t svc_encode_results(uint32_t gen, const SvcRow *rows, int n, void *buf, size_t cap)
{
    if (n < 0 || n > SVC_MAX_ROWS || (n > 0 && !rows)) return 0;
    W w; w_init(&w, buf, cap, SVC_RESP_RESULTS);
    w32(&w, gen); w32(&w, (uint32_t)n);
    for (int i = 0; i < n; i++) {
        size_t pl = wcsnlen(rows[i].path, SVC_PATH_MAX);
        if (pl == 0 || pl >= SVC_PATH_MAX) return 0;
        w16(&w, rows[i].flags); w16(&w, (uint16_t)pl);
        for (size_t k = 0; k < pl; k++) w16(&w, (uint16_t)rows[i].path[k]);
    }
    return w_done(&w);
}

int svc_decode_results(const void *buf, size_t len, uint32_t *gen, SvcRow *rows, int max)
{
    if (!gen || (max > 0 && !rows) || !header_is(buf, len, SVC_RESP_RESULTS)) return -1;
    R r; r_init(&r, buf, len);
    uint32_t g = r32(&r), count = r32(&r);
    if (!r.ok || count > SVC_MAX_ROWS || (int64_t)count > max) return -1;
    for (uint32_t i = 0; i < count; i++) {
        uint16_t flags = r16(&r), pl = r16(&r);
        if (!r.ok || pl == 0 || pl >= SVC_PATH_MAX) return -1;
        if (!r_wstr(&r, rows[i].path, pl)) return -1;
        rows[i].flags = flags;
    }
    if (!r_end(&r)) return -1;
    *gen = g;
    return (int)count;
}

size_t svc_encode_status_req(void *buf, size_t cap)
{
    W w; w_init(&w, buf, cap, SVC_REQ_STATUS);
    return w_done(&w);
}

bool svc_decode_status_req(const void *buf, size_t len)
{
    return header_is(buf, len, SVC_REQ_STATUS) && len == SVC_HEADER_SIZE;
}

size_t svc_encode_status(const SvcVolume *v, int n, void *buf, size_t cap)
{
    if (n < 0 || n > SVC_MAX_VOLUMES || (n > 0 && !v)) return 0;
    W w; w_init(&w, buf, cap, SVC_RESP_STATUS);
    w32(&w, (uint32_t)n);
    for (int i = 0; i < n; i++) {
        if (!valid_letter(v[i].letter) || v[i].state > SVC_VOL_ERROR) return 0;
        w16(&w, (uint16_t)v[i].letter); w16(&w, v[i].state); w32(&w, 0);
        w32(&w, (uint32_t)(v[i].files & 0xFFFFFFFFu)); w32(&w, (uint32_t)(v[i].files >> 32));
    }
    return w_done(&w);
}

int svc_decode_status(const void *buf, size_t len, SvcVolume *out, int max)
{
    if ((max > 0 && !out) || !header_is(buf, len, SVC_RESP_STATUS)) return -1;
    R r; r_init(&r, buf, len);
    uint32_t count = r32(&r);
    if (!r.ok || count > SVC_MAX_VOLUMES || (int64_t)count > max) return -1;
    if (r_rem(&r) != (size_t)count * 16) return -1;
    for (uint32_t i = 0; i < count; i++) {
        uint16_t letter = r16(&r), state = r16(&r);
        uint32_t zero = r32(&r), lo = r32(&r), hi = r32(&r);
        if (!r.ok || !valid_letter((wchar_t)letter) || state > SVC_VOL_ERROR || zero != 0) return -1;
        out[i].letter = (wchar_t)letter;
        out[i].state = state;
        out[i].files = ((uint64_t)hi << 32) | lo;
    }
    return r_end(&r) ? (int)count : -1;
}

size_t svc_encode_create_req(wchar_t letter, void *buf, size_t cap)
{
    if (!valid_letter(letter)) return 0;
    W w; w_init(&w, buf, cap, SVC_REQ_CREATE_JOURNAL);
    w16(&w, (uint16_t)letter); w16(&w, 0); w32(&w, SVC_CREATE_CONFIRM);
    return w_done(&w);
}

bool svc_decode_create_req(const void *buf, size_t len, wchar_t *letter)
{
    if (!letter || !header_is(buf, len, SVC_REQ_CREATE_JOURNAL)) return false;
    R r; r_init(&r, buf, len);
    uint16_t l = r16(&r), zero = r16(&r);
    uint32_t confirm = r32(&r);
    if (!r_end(&r) || zero != 0 || confirm != SVC_CREATE_CONFIRM || !valid_letter((wchar_t)l)) return false;
    *letter = (wchar_t)l;
    return true;
}

size_t svc_encode_create_resp(wchar_t letter, uint32_t code, void *buf, size_t cap)
{
    W w; w_init(&w, buf, cap, SVC_RESP_CREATE);
    w16(&w, (uint16_t)letter); w16(&w, 0); w32(&w, code);
    return w_done(&w);
}

bool svc_decode_create_resp(const void *buf, size_t len, wchar_t *letter, uint32_t *code)
{
    if (!letter || !code || !header_is(buf, len, SVC_RESP_CREATE)) return false;
    R r; r_init(&r, buf, len);
    uint16_t l = r16(&r), zero = r16(&r);
    uint32_t c = r32(&r);
    if (!r_end(&r) || zero != 0) return false;
    *letter = (wchar_t)l;
    *code = c;
    return true;
}

size_t svc_encode_error(uint32_t code, void *buf, size_t cap)
{
    W w; w_init(&w, buf, cap, SVC_RESP_ERROR);
    w32(&w, code);
    return w_done(&w);
}

bool svc_decode_error(const void *buf, size_t len, uint32_t *code)
{
    if (!code || !header_is(buf, len, SVC_RESP_ERROR)) return false;
    R r; r_init(&r, buf, len);
    uint32_t c = r32(&r);
    if (!r_end(&r)) return false;
    *code = c;
    return true;
}
