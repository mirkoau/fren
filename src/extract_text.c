#include "extract.h"
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "markup.h"

#define BINARY_PROBE 8192

static char *wide_to_utf8(const wchar_t *w, int n, size_t *out_len)
{
    int need = n ? WideCharToMultiByte(CP_UTF8, 0, w, n, NULL, 0, NULL, NULL) : 0;
    char *u = (char *)malloc((size_t)need + 1);
    if (u && need) WideCharToMultiByte(CP_UTF8, 0, w, n, u, need, NULL, NULL);
    if (u) u[need] = '\0';
    *out_len = (size_t)need;
    return u;
}

char *text_to_utf8(const uint8_t *data, size_t len, size_t *out_len)
{
    bool le = len >= 2 && data[0] == 0xFF && data[1] == 0xFE;
    bool be = len >= 2 && data[0] == 0xFE && data[1] == 0xFF;
    if (le || be) {
        size_t n = (len - 2) / 2;
        wchar_t *w = (wchar_t *)malloc((n + 1) * sizeof(wchar_t));
        if (!w) return NULL;
        for (size_t i = 0; i < n; i++) {
            const uint8_t *p = data + 2 + i * 2;
            w[i] = (wchar_t)(le ? p[0] | p[1] << 8 : p[0] << 8 | p[1]);
        }
        char *u = wide_to_utf8(w, (int)n, out_len);
        free(w);
        return u;
    }
    if (memchr(data, 0, len < BINARY_PROBE ? len : BINARY_PROBE)) return NULL;
    if (len >= 3 && !memcmp(data, "\xEF\xBB\xBF", 3)) { data += 3; len -= 3; }

    if (len == 0 || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)data, (int)len, NULL, 0)) {
        char *u = (char *)malloc(len + 1);
        if (!u) return NULL;
        memcpy(u, data, len);
        u[len] = '\0';
        *out_len = len;
        return u;
    }
    int n = MultiByteToWideChar(CP_ACP, 0, (const char *)data, (int)len, NULL, 0);
    wchar_t *w = n > 0 ? (wchar_t *)malloc((size_t)n * sizeof(wchar_t)) : NULL;
    if (!w) return NULL;
    MultiByteToWideChar(CP_ACP, 0, (const char *)data, (int)len, w, n);
    char *u = wide_to_utf8(w, n, out_len);
    free(w);
    return u;
}

/* CR LF and lone CR -> LF, in place. */
static size_t normalize_lines(char *s, size_t n)
{
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] != '\r') { s[o++] = s[i]; continue; }
        s[o++] = '\n';
        if (i + 1 < n && s[i + 1] == '\n') i++;
    }
    return o;
}

/* The separator that is most frequent on the first line; ties prefer tab, then ';'. */
static char sniff_delimiter(const char *s, size_t n)
{
    static const char D[] = { '\t', ';', ',' };
    size_t count[3] = {0};
    bool quoted = false;
    for (size_t i = 0; i < n && (quoted || s[i] != '\n'); i++) {
        if (s[i] == '"') quoted = !quoted;
        for (int d = 0; d < 3; d++) count[d] += !quoted && s[i] == D[d];
    }
    int best = 0;
    for (int d = 1; d < 3; d++) if (count[d] > count[best]) best = d;
    return count[best] ? D[best] : ',';
}

/* Rewrites delimited text as tab-separated cells, one record per line, in place (the
 * output is never longer). */
static size_t delimited_to_tabs(char *s, size_t n)
{
    char delim = sniff_delimiter(s, n);
    size_t o = 0;
    bool quoted = false, cell_start = true;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (quoted) {
            if (c == '"' && i + 1 < n && s[i + 1] == '"') { s[o++] = '"'; i++; }
            else if (c == '"') quoted = false;
            else s[o++] = c == '\n' || c == '\t' ? ' ' : c;
        } else if (c == '"' && cell_start) {
            quoted = true;
            cell_start = false;
        } else {
            cell_start = c == delim || c == '\n';
            s[o++] = c == delim ? '\t' : c;
        }
    }
    return o;
}

ExtractStatus extract_plain(DocFormat f, const uint8_t *data, size_t len, DocText *out)
{
    size_t n = 0;
    char *u = text_to_utf8(data, len, &n);
    if (!u) return EX_FAILED;
    n = normalize_lines(u, n);
    if (f == DOC_DELIMITED) n = delimited_to_tabs(u, n);
    doc_text_append(out, u, n);
    free(u);
    return EX_OK;
}

/* ---- HTML ---------------------------------------------------------------- */

typedef struct {
    DocText *out;
    bool space;       /* a collapsed space is due before the next word */
    bool line_start;
} HtmlOut;

static void html_break(HtmlOut *h)
{
    if (!h->line_start) doc_text_append(h->out, "\n", 1);
    h->line_start = true;
    h->space = false;
}

static void html_words(HtmlOut *h, const char *s, size_t n)
{
    for (size_t i = 0; i < n; ) {
        size_t j = i;
        while (j < n && (unsigned char)s[j] > ' ') j++;
        if (j > i) {
            if (h->space && !h->line_start) doc_text_append(h->out, " ", 1);
            doc_text_append(h->out, s + i, j - i);
            h->space = h->line_start = false;
        }
        if (j < n) h->space = true;
        while (j < n && (unsigned char)s[j] <= ' ') j++;
        i = j;
    }
}

static bool any_of(const Markup *m, const char *const *names, int n)
{
    for (int i = 0; i < n; i++) if (markup_is(m, names[i])) return true;
    return false;
}

void html_to_text(const char *html, size_t len, DocText *out)
{
    static const char *const BLOCKS[] = {
        "p", "div", "br", "hr", "li", "ul", "ol", "dl", "dt", "dd", "tr", "table", "title", "section",
        "article", "header", "footer", "nav", "aside", "main", "blockquote", "pre", "figure",
        "figcaption", "h1", "h2", "h3", "h4", "h5", "h6", "form", "option", "body", "head", "caption",
    };
    HtmlOut h = { out, false, out->len == 0 || out->text[out->len - 1] == '\n' };
    Markup m;
    markup_init(&m, html, len, true);
    int cells = 0;
    for (MarkupEvent e; (e = markup_next(&m)) != MK_END && !out->truncated && !out->oom; ) {
        if (e == MK_TEXT) {
            char *buf = (char *)malloc(m.text_len + 1);
            if (!buf) { out->oom = true; return; }
            html_words(&h, buf, markup_decode(m.text, m.text_len, buf));
            free(buf);
        } else if (markup_is(&m, "td") || markup_is(&m, "th")) {
            if (e == MK_OPEN && cells++) {
                doc_text_append(out, "\t", 1);
                h.space = false;
                h.line_start = false;
            }
        } else if (any_of(&m, BLOCKS, ARRAYSIZE(BLOCKS))) {
            html_break(&h);
            cells = 0;
            if (e != MK_OPEN) continue;
            const char *n = m.name;
            if (m.name_len == 2 && (n[0] == 'h' || n[0] == 'H') && n[1] >= '1' && n[1] <= '6')
                doc_text_mark(out, MARK_HEADING, (uint32_t)(n[1] - '0'));
            else if (markup_is(&m, "li"))
                doc_text_mark(out, MARK_BULLET, 0);
        }
    }
    html_break(&h);
}

ExtractStatus extract_html(const uint8_t *data, size_t len, DocText *out)
{
    size_t n = 0;
    char *u = text_to_utf8(data, len, &n);
    if (!u) return EX_FAILED;
    html_to_text(u, n, out);
    free(u);
    return EX_OK;
}
