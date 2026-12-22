#include "doc_text.h"
#include <stdlib.h>
#include <string.h>

static bool grow(DocText *d, size_t need)
{
    if (need <= d->cap) return true;
    size_t cap = d->cap ? d->cap : 4096;
    while (cap < need) cap *= 2;
    char *p = (char *)realloc(d->text, cap);
    if (!p) { d->oom = true; return false; }
    d->text = p;
    d->cap = cap;
    return true;
}

bool doc_text_append(DocText *d, const char *utf8, size_t n)
{
    if (d->truncated || d->oom) return false;
    bool fits = n <= DOC_TEXT_MAX - d->len;
    if (!fits) {
        n = DOC_TEXT_MAX - d->len;
        while (n > 0 && ((unsigned char)utf8[n] & 0xC0) == 0x80) n--;
    }
    if (n > 0) {
        if (!grow(d, d->len + n)) return false;
        char *out = d->text + d->len;
        for (size_t i = 0; i < n; i++) {
            unsigned char c = (unsigned char)utf8[i];
            out[i] = ((c < 0x20 && c != '\n' && c != '\t') || c == 0x7F) ? ' ' : (char)c;
        }
        d->len += n;
    }
    d->truncated = !fits;
    return fits;
}

bool doc_text_mark(DocText *d, DocMarkKind kind, uint32_t value)
{
    if (d->oom || d->truncated || d->mark_count >= DOC_MARKS_MAX) return false;
    if (d->mark_count == d->mark_cap) {
        int cap = d->mark_cap ? d->mark_cap * 2 : 64;
        DocMark *p = (DocMark *)realloc(d->marks, (size_t)cap * sizeof(DocMark));
        if (!p) { d->oom = true; return false; }
        d->marks = p;
        d->mark_cap = cap;
    }
    d->marks[d->mark_count++] = (DocMark){ (uint32_t)d->len, (uint32_t)kind, value };
    return true;
}

void doc_text_free(DocText *d)
{
    free(d->text);
    free(d->marks);
    memset(d, 0, sizeof(*d));
}
