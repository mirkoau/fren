#include "markup.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
static bool space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

void markup_init(Markup *m, const char *data, size_t len, bool html)
{
    memset(m, 0, sizeof(*m));
    m->p = data;
    m->end = data + len;
    m->html = html;
}

/* First occurrence of `pat` at or after p, or NULL. */
static const char *find(const char *p, const char *end, const char *pat, size_t n)
{
    while ((size_t)(end - p) >= n) {
        const char *q = (const char *)memchr(p, pat[0], (size_t)(end - p) - n + 1);
        if (!q) return NULL;
        if (!memcmp(q, pat, n)) return q;
        p = q + 1;
    }
    return NULL;
}

static bool starts(const Markup *m, const char *s, size_t n)
{
    return (size_t)(m->end - m->p) >= n && !memcmp(m->p, s, n);
}

/* Skips past `pat`, or to the end of the input. */
static void skip_past(Markup *m, const char *pat, size_t n)
{
    const char *q = find(m->p, m->end, pat, n);
    m->p = q ? q + n : m->end;
}

static void skip_doctype(Markup *m)
{
    int depth = 0;
    char quote = 0;
    for (; m->p < m->end; m->p++) {
        char c = *m->p;
        if (quote) { if (c == quote) quote = 0; }
        else if (c == '"' || c == '\'') quote = c;
        else if (c == '[') depth++;
        else if (c == ']') depth--;
        else if (c == '>' && depth <= 0) { m->p++; return; }
    }
}

static bool name_eq(const Markup *m, const char *name, int len, const char *want)
{
    for (int i = 0; i < len; i++) {
        char c = m->html ? lower(name[i]) : name[i];
        if (!want[i] || c != want[i]) return false;
    }
    return want[len] == '\0';
}

/* Drops a namespace prefix. */
static void local(const char **name, int *len)
{
    for (int i = 0; i < *len; i++)
        if ((*name)[i] == ':') { *name += i + 1; *len -= i + 1; return; }
}

bool markup_is(const Markup *m, const char *local_name)
{
    const char *n = m->name;
    int len = m->name_len;
    if (!n) return false;
    local(&n, &len);
    return name_eq(m, n, len, local_name);
}

/* At "<name": parses the tag. False when it never ends. */
static bool parse_tag(Markup *m)
{
    const char *p = m->p;
    m->name = p;
    while (p < m->end && !space(*p) && *p != '>' && *p != '/') p++;
    m->name_len = (int)(p - m->name);
    m->attrs = p;
    char quote = 0;
    for (; p < m->end; p++) {
        if (quote) { if (*p == quote) quote = 0; }
        else if ((*p == '"' || *p == '\'') && p > m->attrs && p[-1] == '=') quote = *p;
        else if (*p == '>') break;
    }
    if (p == m->end) { m->p = m->end; return false; }
    m->self_close = p > m->attrs && p[-1] == '/';
    m->attrs_len = (int)(p - m->attrs) - (m->self_close ? 1 : 0);
    m->p = p + 1;
    return true;
}

/* Skips the content of <script> or <style>, stopping at its closing tag. */
static void skip_raw(Markup *m)
{
    for (; m->p < m->end; m->p++) {
        if (*m->p != '<' || m->end - m->p < m->name_len + 2 || m->p[1] != '/') continue;
        int i = 0;
        while (i < m->name_len && lower(m->p[2 + i]) == lower(m->name[i])) i++;
        if (i == m->name_len) return;
    }
}

MarkupEvent markup_next(Markup *m)
{
    while (m->p < m->end) {
        if (*m->p != '<') {
            const char *q = (const char *)memchr(m->p, '<', (size_t)(m->end - m->p));
            m->text = m->p;
            m->p = q ? q : m->end;
            m->text_len = (size_t)(m->p - m->text);
            m->cdata = false;
            return MK_TEXT;
        }
        if (starts(m, "<!--", 4)) { m->p += 4; skip_past(m, "-->", 3); continue; }
        if (starts(m, "<![CDATA[", 9)) {
            m->text = m->p += 9;
            const char *q = find(m->p, m->end, "]]>", 3);
            m->text_len = (size_t)((q ? q : m->end) - m->text);
            m->p = q ? q + 3 : m->end;
            m->cdata = true;
            return MK_TEXT;
        }
        if (starts(m, "<?", 2)) { skip_past(m, m->html ? ">" : "?>", m->html ? 1 : 2); continue; }
        if (starts(m, "<!", 2)) { m->p += 2; skip_doctype(m); continue; }

        bool close = starts(m, "</", 2);
        m->p += close ? 2 : 1;
        if (!parse_tag(m)) break;
        if (m->name_len == 0) continue;
        if (close) return MK_CLOSE;
        if (m->html && (markup_is(m, "script") || markup_is(m, "style"))) skip_raw(m);
        return MK_OPEN;
    }
    return MK_END;
}

bool markup_attr(const Markup *m, const char *local_name, char *out, int cap)
{
    const char *p = m->attrs, *end = m->attrs + m->attrs_len;
    while (p < end) {
        while (p < end && (space(*p) || *p == '/')) p++;
        const char *name = p;
        while (p < end && *p != '=' && !space(*p)) p++;
        int len = (int)(p - name);
        while (p < end && space(*p)) p++;
        if (p == end || *p != '=') { if (p == name) p++; continue; }
        p++;
        while (p < end && space(*p)) p++;
        const char *v = p;
        if (p < end && (*p == '"' || *p == '\'')) {
            char quote = *p;
            v = ++p;
            while (p < end && *p != quote) p++;
        } else {
            while (p < end && !space(*p)) p++;
        }
        size_t vlen = (size_t)(p - v);
        if (p < end) p++;
        local(&name, &len);
        if (!name_eq(m, name, len, local_name)) continue;
        if (vlen >= (size_t)cap) return false;
        out[markup_decode(v, vlen, out)] = '\0';
        return true;
    }
    return false;
}

static const struct { const char *name; uint16_t cp; } ENTITIES[] = {
    { "amp", '&' }, { "lt", '<' }, { "gt", '>' }, { "quot", '"' }, { "apos", '\'' }, { "nbsp", ' ' },
    { "ndash", 0x2013 }, { "mdash", 0x2014 }, { "hellip", 0x2026 }, { "bull", 0x2022 }, { "middot", 0xB7 },
    { "lsquo", 0x2018 }, { "rsquo", 0x2019 }, { "sbquo", 0x201A }, { "ldquo", 0x201C }, { "rdquo", 0x201D },
    { "bdquo", 0x201E }, { "laquo", 0xAB }, { "raquo", 0xBB }, { "copy", 0xA9 }, { "reg", 0xAE },
    { "trade", 0x2122 }, { "deg", 0xB0 }, { "euro", 0x20AC }, { "pound", 0xA3 }, { "yen", 0xA5 },
    { "cent", 0xA2 }, { "sect", 0xA7 }, { "para", 0xB6 }, { "times", 0xD7 }, { "divide", 0xF7 },
    { "plusmn", 0xB1 }, { "frac12", 0xBD }, { "micro", 0xB5 }, { "szlig", 0xDF }, { "iexcl", 0xA1 },
    { "iquest", 0xBF }, { "ensp", ' ' }, { "emsp", ' ' }, { "thinsp", ' ' }, { "shy", 0xAD },
    { "agrave", 0xE0 }, { "aacute", 0xE1 }, { "acirc", 0xE2 }, { "atilde", 0xE3 }, { "auml", 0xE4 },
    { "aring", 0xE5 }, { "aelig", 0xE6 }, { "ccedil", 0xE7 }, { "egrave", 0xE8 }, { "eacute", 0xE9 },
    { "ecirc", 0xEA }, { "euml", 0xEB }, { "igrave", 0xEC }, { "iacute", 0xED }, { "icirc", 0xEE },
    { "iuml", 0xEF }, { "ntilde", 0xF1 }, { "ograve", 0xF2 }, { "oacute", 0xF3 }, { "ocirc", 0xF4 },
    { "otilde", 0xF5 }, { "ouml", 0xF6 }, { "oslash", 0xF8 }, { "ugrave", 0xF9 }, { "uacute", 0xFA },
    { "ucirc", 0xFB }, { "uuml", 0xFC }, { "yacute", 0xFD }, { "yuml", 0xFF }, { "oelig", 0x153 },
    { "scaron", 0x161 }, { "zcaron", 0x17E },
    { "Agrave", 0xC0 }, { "Aacute", 0xC1 }, { "Acirc", 0xC2 }, { "Atilde", 0xC3 }, { "Auml", 0xC4 },
    { "Aring", 0xC5 }, { "AElig", 0xC6 }, { "Ccedil", 0xC7 }, { "Egrave", 0xC8 }, { "Eacute", 0xC9 },
    { "Ecirc", 0xCA }, { "Euml", 0xCB }, { "Iacute", 0xCD }, { "Ntilde", 0xD1 }, { "Oacute", 0xD3 },
    { "Ocirc", 0xD4 }, { "Ouml", 0xD6 }, { "Oslash", 0xD8 }, { "Uacute", 0xDA }, { "Uuml", 0xDC },
    { "Scaron", 0x160 }, { "Zcaron", 0x17D },
};

static size_t put_utf8(uint32_t c, char *o)
{
    if (c == 0 || (c >= 0xD800 && c < 0xE000) || c > 0x10FFFF) c = 0xFFFD;
    if (c < 0x80) { o[0] = (char)c; return 1; }
    if (c < 0x800) { o[0] = (char)(0xC0 | c >> 6); o[1] = (char)(0x80 | (c & 63)); return 2; }
    if (c < 0x10000) {
        o[0] = (char)(0xE0 | c >> 12); o[1] = (char)(0x80 | (c >> 6 & 63)); o[2] = (char)(0x80 | (c & 63));
        return 3;
    }
    o[0] = (char)(0xF0 | c >> 18); o[1] = (char)(0x80 | (c >> 12 & 63));
    o[2] = (char)(0x80 | (c >> 6 & 63)); o[3] = (char)(0x80 | (c & 63));
    return 4;
}

/* `s` is after the '&', `n` up to the ';'. False if it isn't an entity we know. */
static bool entity(const char *s, size_t n, uint32_t *cp)
{
    if (n > 1 && s[0] == '#') {
        bool hex = s[1] == 'x' || s[1] == 'X';
        size_t i = hex ? 2 : 1;
        uint32_t v = 0;
        if (i == n) return false;
        for (; i < n; i++) {
            char c = lower(s[i]);
            int d = c >= '0' && c <= '9' ? c - '0' : hex && c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
            if (d < 0) return false;
            if (v <= 0x10FFFF) v = v * (hex ? 16 : 10) + (uint32_t)d;
        }
        *cp = v;
        return true;
    }
    for (size_t i = 0; i < sizeof ENTITIES / sizeof ENTITIES[0]; i++)
        if (strlen(ENTITIES[i].name) == n && !memcmp(ENTITIES[i].name, s, n)) {
            *cp = ENTITIES[i].cp;
            return true;
        }
    return false;
}

/* The shortest reference to a character is never shorter than its UTF-8 form: "&#1;" can
 * become U+FFFD (3 bytes) and is 4 long. */
size_t markup_decode(const char *s, size_t n, char *out)
{
    size_t o = 0;
    for (size_t i = 0; i < n; ) {
        if (s[i] == '&') {
            size_t j = i + 1, max = n - i > 12 ? i + 12 : n;
            uint32_t cp;
            while (j < max && s[j] != ';') j++;
            if (j < max && entity(s + i + 1, j - i - 1, &cp)) {
                o += put_utf8(cp, out + o);
                i = j + 1;
                continue;
            }
        }
        out[o++] = s[i++];
    }
    return o;
}

bool markup_append_text(const Markup *m, DocText *out)
{
    if (m->cdata || !memchr(m->text, '&', m->text_len))
        return doc_text_append(out, m->text, m->text_len);
    char *buf = (char *)malloc(m->text_len);
    if (!buf) { out->oom = true; return false; }
    bool ok = doc_text_append(out, buf, markup_decode(m->text, m->text_len, buf));
    free(buf);
    return ok;
}
