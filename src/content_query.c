#include "content_query.h"
#include <windows.h>
#include <string.h>

bool content_query_prefixed(const wchar_t *query, const wchar_t **rest)
{
    while (iswspace(*query)) query++;
    if (*query != L'?') return false;
    *rest = query + 1;
    return true;
}

/* Letters and digits, which are what the tokenizer indexes. Of the characters outside the
 * basic plane, emoji and symbols (U+1F000 and up) aren't. */
static int count_alnum(const wchar_t *s, int n)
{
    int count = 0;
    for (int i = 0; i < n; i++) {
        if (IS_HIGH_SURROGATE(s[i]) && i + 1 < n) {
            unsigned cp = 0x10000 + ((unsigned)(s[i] - 0xD800) << 10) + (unsigned)(s[i + 1] - 0xDC00);
            count += cp < 0x1F000 || cp >= 0x20000;
            i++;
        } else {
            count += IsCharAlphaNumericW(s[i]) != 0;
        }
    }
    return count;
}

static void add_term(ContentQuery *q, const wchar_t *s, int n, bool prefix)
{
    if (q->count == CONTENT_TERMS_MAX) return;
    ContentTerm *t = &q->terms[q->count];
    int len;
    while ((len = WideCharToMultiByte(CP_UTF8, 0, s, n, t->text, sizeof t->text - 1, NULL, NULL)) == 0) {
        if (n <= 1) return;
        n = n > 255 ? 255 : n - 1;   /* too long: what fits still narrows the search */
        if (IS_HIGH_SURROGATE(s[n - 1])) n--;
        prefix = true;
    }
    t->text[len] = '\0';
    t->prefix = prefix;
    q->count++;
}

static void build_fts(ContentQuery *q)
{
    /* 16 terms of up to 255 bytes, each doubled at worst, fit in fts[]. */
    _Static_assert(sizeof q->fts >= CONTENT_TERMS_MAX * (2 * 255 + 2), "fts[] holds the longest query");
    char *o = q->fts, *end = q->fts + sizeof q->fts - 8;
    for (int i = 0; i < q->count; i++) {
        if (i) { memcpy(o, " AND ", 5); o += 5; }
        *o++ = '"';
        for (const char *p = q->terms[i].text; *p && o < end - 8; p++) {
            if (*p == '"') *o++ = '"';
            *o++ = *p;
        }
        *o++ = '"';
        if (q->terms[i].prefix) *o++ = '*';
    }
    *o = '\0';
}

bool content_query_parse(const wchar_t *p, int min_alnum, ContentQuery *out)
{
    int total = 0;
    memset(out, 0, sizeof(*out));
    for (;;) {
        while (iswspace(*p)) p++;
        if (!*p) break;
        const wchar_t *start = p, *end;
        bool prefix = true;
        if (*p == L'"') {
            end = wcschr(++start, L'"');
            prefix = !end;
            if (!end) end = start + wcslen(start);
            p = *end ? end + 1 : end;
        } else {
            while (*p && !iswspace(*p)) p++;
            end = p;
        }
        int n = (int)(end - start), alnum = count_alnum(start, n);
        if (alnum) add_term(out, start, n, prefix);
        total += alnum;
    }
    build_fts(out);
    return out->count > 0 && total >= min_alnum;
}
