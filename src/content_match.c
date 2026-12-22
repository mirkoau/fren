#include "content_result.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sqlite3.h"

#define PHRASE_TOKENS_MAX 32
#define BEST_WINDOW 200

/* ---- finding ---------------------------------------------------------------- */

typedef struct { char text[256]; int len; } Token;
typedef struct { Token tok[PHRASE_TOKENS_MAX]; int count; bool prefix; uint32_t state; } Phrase;

typedef struct {
    Phrase  phrases[CONTENT_TERMS_MAX];
    int     count;
    int     starts[PHRASE_TOKENS_MAX];   /* of the latest tokens, by token number */
    int     token;
    ContentMatch *out;
    int     n;
    bool    capped;
} Finder;

static fts5_api *fts5_of(sqlite3 *db)
{
    fts5_api *api = NULL;
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, "SELECT fts5(?1)", -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_pointer(st, 1, (void *)&api, "fts5_api_ptr", NULL);
        sqlite3_step(st);
    }
    sqlite3_finalize(st);
    return api;
}

static int on_query_token(void *ctx, int flags, const char *tok, int n, int start, int end)
{
    Phrase *p = (Phrase *)ctx;
    (void)flags; (void)start; (void)end;
    if (p->count == PHRASE_TOKENS_MAX || n > (int)sizeof p->tok[0].text) return SQLITE_DONE;
    memcpy(p->tok[p->count].text, tok, (size_t)n);
    p->tok[p->count++].len = n;
    return SQLITE_OK;
}

/* Keeps matches ascending and apart; of two that overlap the longer stays. */
static void add_match(Finder *f, int start, int end, int term)
{
    ContentMatch m = { (uint32_t)start, (uint32_t)(end - start), term };
    if (f->n > 0) {
        ContentMatch *last = &f->out[f->n - 1];
        if (m.off < last->off + last->len) {
            bool clear = f->n < 2 || m.off >= f->out[f->n - 2].off + f->out[f->n - 2].len;
            if (m.len > last->len && m.off <= last->off && clear) *last = m;
            return;
        }
    }
    if (f->n == CONTENT_MATCH_MAX) { f->capped = true; return; }
    f->out[f->n++] = m;
}

static int on_text_token(void *ctx, int flags, const char *tok, int n, int start, int end)
{
    Finder *f = (Finder *)ctx;
    (void)flags;
    f->starts[f->token % PHRASE_TOKENS_MAX] = start;
    for (int i = 0; i < f->count; i++) {
        Phrase *p = &f->phrases[i];
        /* Bit k of state: the tokens up to this one match the phrase's first k+1. */
        uint32_t state = p->state << 1 | 1, now = 0;
        for (int k = 0; k < p->count; k++) {
            const Token *t = &p->tok[k];
            bool prefix = p->prefix && k == p->count - 1;
            if ((state >> k & 1) && (prefix ? n >= t->len : n == t->len) && !memcmp(tok, t->text, (size_t)t->len))
                now |= 1u << k;
        }
        p->state = now;
        if (p->count && (now >> (p->count - 1) & 1))
            add_match(f, f->starts[(f->token - p->count + 1) % PHRASE_TOKENS_MAX], end, i);
    }
    f->token++;
    return f->capped ? SQLITE_DONE : SQLITE_OK;
}

int content_find_matches(sqlite3 *db, const ContentQuery *q, const char *text, size_t len, ContentMatch *out, bool *capped)
{
    static const char *ARGS[] = { "remove_diacritics", "2" };   /* as in the fts table */
    void *user = NULL;
    fts5_tokenizer tk;
    Fts5Tokenizer *inst = NULL;
    Finder *f = NULL;
    int n = -1;
    *capped = false;
    fts5_api *api = fts5_of(db);
    if (!api || api->xFindTokenizer(api, "unicode61", &user, &tk) != SQLITE_OK ||
        tk.xCreate(user, ARGS, 2, &inst) != SQLITE_OK) return -1;
    f = (Finder *)calloc(1, sizeof(*f));
    if (!f) goto done;
    f->out = out;
    f->count = q->count;
    for (int i = 0; i < q->count; i++) {
        f->phrases[i].prefix = q->terms[i].prefix;
        tk.xTokenize(inst, &f->phrases[i], FTS5_TOKENIZE_QUERY, q->terms[i].text, (int)strlen(q->terms[i].text), on_query_token);
    }
    int rc = len ? tk.xTokenize(inst, f, FTS5_TOKENIZE_DOCUMENT, text, (int)len, on_text_token) : SQLITE_OK;
    if (rc == SQLITE_OK || rc == SQLITE_DONE) n = f->n;
    *capped = f->capped;
done:
    free(f);
    tk.xDelete(inst);
    return n;
}

int content_best_match(const ContentMatch *m, int n)
{
    int best = 0, best_terms = 0;
    for (int i = 0; i < n; i++) {
        uint32_t seen = 0;
        int terms = 0;
        for (int k = i; k < n && m[k].off - m[i].off <= BEST_WINDOW; k++) {
            terms += !(seen >> m[k].term & 1);
            seen |= 1u << m[k].term;
        }
        if (terms > best_terms) { best = i; best_terms = terms; }
    }
    return best;
}

/* ---- results ---------------------------------------------------------------- */

void content_doc_free(ContentDoc *d)
{
    doc_text_free(&d->doc);
    free(d->matches);
    d->matches = NULL;
    d->match_count = 0;
}

void content_result_free(ContentResultSet *s)
{
    if (!s) return;
    for (int i = 0; i < s->count; i++) content_doc_free(&s->docs[i]);
    free(s);
}

int content_browse(int current, int count, int steps)
{
    return count > 0 ? ((current + steps) % count + count) % count : 0;
}

void content_counter_text(const ContentRow *r, wchar_t *out, size_t cch)
{
    if (r->match_count == 1) swprintf_s(out, cch, L"1 match");
    else swprintf_s(out, cch, L"%d / %d%ls", r->match + 1, r->match_count, r->match_capped ? L"+" : L"");
}

void content_number_text(int n, wchar_t out[16])
{
    wchar_t d[16];
    int len = swprintf_s(d, 16, L"%d", n), o = 0;
    for (int i = 0; i < len; i++) {
        if (i && (len - i) % 3 == 0) out[o++] = L',';
        out[o++] = d[i];
    }
    out[o] = L'\0';
}

void content_progress_text(int done, int total, wchar_t *out, size_t cch)
{
    wchar_t a[16], b[16];
    content_number_text(done, a);
    content_number_text(total, b);
    if (total > 0) swprintf_s(out, cch, L"\x00B7 indexing %ls of %ls", a, b);
    else wcscpy_s(out, cch, L"\x00B7 looking for documents");
}

void content_stats_text(int indexed, int skipped, int64_t bytes, wchar_t *out, size_t cch)
{
    wchar_t a[16], b[16], c[16], skip[40] = L"", size[32] = L"under 1 MB";
    content_number_text(indexed, a);
    content_number_text(skipped, b);
    content_number_text((int)(bytes >> 20), c);
    if (skipped > 0) swprintf_s(skip, 40, L"%ls skipped, ", b);
    if (bytes >> 20) swprintf_s(size, 32, L"%ls MB", c);
    swprintf_s(out, cch, L"%ls file%ls indexed, %lsindex %ls", a, indexed == 1 ? L"" : L"s", skip, size);
}

/* ---- snippets ---------------------------------------------------------------- */

/* The character at p; *n is its length. The text is valid UTF-8. */
static uint32_t char_at(const char *p, const char *end, int *n)
{
    const unsigned char *s = (const unsigned char *)p;
    *n = s[0] < 0x80 ? 1 : s[0] < 0xE0 ? 2 : s[0] < 0xF0 ? 3 : 4;
    if (*n == 1 || end - p < *n) { *n = 1; return s[0]; }
    uint32_t c = s[0] & (0xFFu >> (*n + 1));
    for (int i = 1; i < *n; i++) c = c << 6 | (s[i] & 0x3F);
    return c;
}

static bool is_space(uint32_t c) { return c == ' ' || c == '\n' || c == '\t' || c == 0xA0 || c == 0x2028 || c == 0x2029; }
static bool is_combining(uint32_t c) { return (c >= 0x300 && c < 0x370) || c == 0x200D || (c >= 0xFE00 && c < 0xFE10); }

/* Where the snippet starts: up to `chars` UTF-16 units before `at`, then forward to a word. */
static const char *snippet_start(const char *text, const char *at, const char *end, int chars)
{
    const char *p = at;
    bool space = false;
    int n;
    while (p > text) {
        const char *q = p - 1;
        while (q > text && ((unsigned char)*q & 0xC0) == 0x80) q--;
        bool sp = is_space(char_at(q, end, &n));
        int cost = sp && space ? 0 : n == 4 ? 2 : 1;   /* a run of spaces shows as one */
        if (cost > chars) break;
        chars -= cost;
        space = sp;
        p = q;
    }
    if (p == text || is_space(char_at(p, end, &n))) return p;
    const char *before = p - 1;
    while (before > text && ((unsigned char)*before & 0xC0) == 0x80) before--;
    if (is_space(char_at(before, end, &n))) return p;
    for (const char *q = p; q < at; q += n) if (is_space(char_at(q, end, &n))) return q;
    while (p < at && is_combining(char_at(p, end, &n))) p += n;
    return p;
}

static const char *snippet_end(const char *at, const char *end, int chars)
{
    const char *p = at, *word = NULL;
    bool space = false;
    int n;
    while (p < end) {
        bool sp = is_space(char_at(p, end, &n));
        if (sp && !space) word = p;
        int cost = sp && space ? 0 : n == 4 ? 2 : 1;
        if (cost > chars) break;
        chars -= cost;
        space = sp;
        p += n;
    }
    if (p == end) return p;
    if (is_space(char_at(p, end, &n)) || !word) {
        while (p < end && is_combining(char_at(p, end, &n))) p += n;
        return p;
    }
    return word;
}

static bool only_space(const char *p, const char *end)
{
    int n;
    for (; p < end; p += n) if (!is_space(char_at(p, end, &n))) return false;
    return true;
}

void content_row_build(const ContentDoc *d, int before, int after, ContentRow *out)
{
    enum { CAP = ARRAYSIZE(out->preview), HL_CAP = ARRAYSIZE(out->hl) };
    memset(out, 0, sizeof(*out));
    wcscpy_s(out->path, MAX_PATH, d->path);
    wcscpy_s(out->name, ARRAYSIZE(out->name), d->name);
    out->match = d->current;
    out->match_count = d->match_count;
    out->match_capped = d->capped;
    if (d->current < 0 || d->current >= d->match_count) return;

    const char *text = d->doc.text, *end = text + d->doc.len;
    const ContentMatch *cur = &d->matches[d->current];
    const char *from = snippet_start(text, text + cur->off, end, before);
    const char *to = snippet_end(text + cur->off + cur->len, end, after);

    int k = d->current, n = 0, start = -1;
    while (k > 0 && text + d->matches[k - 1].off >= from) k--;
    if (d->current - k >= HL_CAP) k = d->current - HL_CAP + 1;

    bool space = false;
    if (from > text && !only_space(text, from)) out->preview[n++] = 0x2026;
    int first = n, size;
    for (const char *p = from; p < to && n < CAP - 4; p += size) {
        uint32_t c = char_at(p, end, &size);
        if (is_space(c)) { space = n > first; }
        else {
            if (space) { out->preview[n++] = L' '; space = false; }
            if (start < 0 && k < d->match_count && p >= text + d->matches[k].off) start = n;
            if (c >= 0x10000) {
                out->preview[n++] = (wchar_t)(0xD7C0 + (c >> 10));
                out->preview[n++] = (wchar_t)(0xDC00 | (c & 0x3FF));
            } else {
                out->preview[n++] = (wchar_t)c;
            }
        }
        if (start >= 0 && (p + size >= text + d->matches[k].off + d->matches[k].len || p + size >= to || n >= CAP - 4)) {
            if (out->hl_count < HL_CAP) {
                out->hl[out->hl_count].start = start;
                out->hl[out->hl_count].len = n - start;
                out->hl[out->hl_count++].current = k == d->current;
            }
            start = -1;
            k++;
        }
    }
    if (to < end && !only_space(to, end)) out->preview[n++] = 0x2026;
}
