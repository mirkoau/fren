#include "extract.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "markup.h"
#include "ooxml.h"

#define MAX_ITEMS 5000

typedef struct { char id[128]; char part[256]; } Item;

static void percent_decode(char *s)
{
    char *o = s;
    for (; *s; s++) {
        unsigned v;
        if (*s == '%' && s[1] && s[2] && sscanf_s(s + 1, "%2x", &v) == 1 && v) { *o++ = (char)v; s += 2; }
        else if (*s == '#') break;
        else *o++ = *s;
    }
    *o = '\0';
}

/* Any text part listed in encryption.xml means DRM; fonts are often listed without it. */
static bool has_drm(ZipReader *z)
{
    size_t len = 0;
    char *xml = zip_read_entry(z, "META-INF/encryption.xml", &len);
    if (!xml) return false;
    bool drm = false;
    Markup m;
    markup_init(&m, xml, len, false);
    for (MarkupEvent e; !drm && (e = markup_next(&m)) != MK_END; ) {
        char uri[256];
        if (e != MK_OPEN || !markup_is(&m, "CipherReference") || !markup_attr(&m, "URI", uri, sizeof uri)) continue;
        const char *dot = strrchr(uri, '.');
        drm = dot && (!_stricmp(dot, ".xhtml") || !_stricmp(dot, ".html") || !_stricmp(dot, ".htm") ||
                      !_stricmp(dot, ".xml"));
    }
    free(xml);
    return drm;
}

static bool package_path(ZipReader *z, char *out, int cap)
{
    size_t len = 0;
    char *xml = zip_read_entry(z, "META-INF/container.xml", &len);
    if (!xml) return false;
    bool ok = false;
    Markup m;
    markup_init(&m, xml, len, false);
    for (MarkupEvent e; !ok && (e = markup_next(&m)) != MK_END; )
        ok = e == MK_OPEN && markup_is(&m, "rootfile") && markup_attr(&m, "full-path", out, cap);
    free(xml);
    return ok;
}

/* The chapter from <body> on: titles in <head> repeat on every chapter. */
static void chapter(const char *html, size_t len, DocText *out)
{
    size_t from = 0;
    for (size_t i = 0; i + 5 < len; i++)
        if (html[i] == '<' && !_strnicmp(html + i, "<body", 5)) { from = i; break; }
    html_to_text(html + from, len - from, out);
}

ExtractStatus extract_epub(struct ZipReader *z, DocText *out)
{
    char opf[256];
    size_t len = 0;
    if (!package_path(z, opf, sizeof opf)) return EX_FAILED;
    if (has_drm(z)) return EX_PROTECTED;
    char *xml = zip_read_entry(z, opf, &len);
    Item *items = (Item *)malloc(MAX_ITEMS * sizeof(Item));
    if (!xml || !items) { free(xml); free(items); return EX_FAILED; }

    int n = 0;
    Markup m;
    markup_init(&m, xml, len, false);
    for (MarkupEvent e; (e = markup_next(&m)) != MK_END && !out->truncated && !out->oom; ) {
        char v[256];
        if (e != MK_OPEN) continue;
        if (markup_is(&m, "item") && n < MAX_ITEMS) {
            if (!markup_attr(&m, "id", items[n].id, sizeof items[n].id) || !markup_attr(&m, "href", v, sizeof v)) continue;
            percent_decode(v);
            if (zip_resolve(opf, v, items[n].part, sizeof items[n].part)) n++;
        } else if (markup_is(&m, "itemref") && markup_attr(&m, "idref", v, sizeof v)) {
            int i = 0;
            while (i < n && strcmp(items[i].id, v)) i++;
            size_t clen = 0;
            char *html = i < n ? zip_read_entry(z, items[i].part, &clen) : NULL;
            if (!html) continue;
            size_t ulen = 0;
            char *u = text_to_utf8((const uint8_t *)html, clen, &ulen);
            free(html);
            if (!u) continue;
            doc_text_mark(out, MARK_CHAPTER, 0);
            chapter(u, ulen, out);
            free(u);
        }
    }
    free(items);
    free(xml);
    return EX_OK;
}
