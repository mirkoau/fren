#include "extract.h"
#include <stdlib.h>
#include <string.h>
#include "markup.h"
#include "ooxml.h"

/* One slide or notes page: a line per paragraph, without slide numbers, dates and footers. */
static void slide_text(const char *xml, size_t len, bool notes, DocText *out)
{
    enum { OTHER, TITLE, BODY, SKIP } kind = OTHER;
    Markup m;
    bool in_t = false, open = false;
    markup_init(&m, xml, len, false);
    for (MarkupEvent e; (e = markup_next(&m)) != MK_END && !out->truncated && !out->oom; ) {
        if (e == MK_TEXT) {
            if (!in_t || kind == SKIP || m.text_len == 0) continue;
            if (!open && !notes && kind == TITLE) doc_text_mark(out, MARK_HEADING, 1);
            if (!open && !notes && kind == BODY) doc_text_mark(out, MARK_BULLET, 0);
            open = true;
            markup_append_text(&m, out);
            continue;
        }
        bool start = e == MK_OPEN, end = e == MK_CLOSE || m.self_close;
        if (markup_is(&m, "sp")) {
            kind = OTHER;
        } else if (start && markup_is(&m, "ph")) {
            char t[16];
            if (!markup_attr(&m, "type", t, sizeof t)) kind = BODY;   /* the default content placeholder */
            else if (!strcmp(t, "title") || !strcmp(t, "ctrTitle")) kind = TITLE;
            else if (!strcmp(t, "body") || !strcmp(t, "obj")) kind = BODY;
            else if (!strcmp(t, "sldNum") || !strcmp(t, "dt") || !strcmp(t, "ftr") || !strcmp(t, "hdr")) kind = SKIP;
        } else if (markup_is(&m, "t")) {
            in_t = start && !m.self_close;
        } else if (open && start && markup_is(&m, "br")) {
            doc_text_append(out, " ", 1);
        } else if (open && end && markup_is(&m, "p")) {
            doc_text_append(out, "\n", 1);
            open = false;
        } else if (open && start && markup_is(&m, "tc")) {
            doc_text_append(out, "\t", 1);
        }
    }
    if (open) doc_text_append(out, "\n", 1);
}

ExtractStatus extract_pptx(struct ZipReader *z, DocText *out)
{
    size_t len = 0;
    char *pres = zip_read_entry(z, "ppt/presentation.xml", &len);
    if (!pres) return EX_FAILED;
    OoxmlRels rels;
    ooxml_rels_load(z, "ppt/presentation.xml", &rels);

    Markup m;
    uint32_t n = 0;
    markup_init(&m, pres, len, false);
    for (MarkupEvent e; (e = markup_next(&m)) != MK_END && !out->truncated && !out->oom; ) {
        if (e != MK_OPEN || !markup_is(&m, "sldId")) continue;
        /* Two attributes are called "id" but for their prefix; only r:id is a relationship. */
        char id[64];
        const char *part = NULL;
        Markup a = m;
        while (!part && a.attrs_len > 0) {
            if (!markup_attr(&a, "id", id, sizeof id)) break;
            part = ooxml_rel_by_id(&rels, id);
            const char *next = (const char *)memchr(a.attrs + 1, ' ', (size_t)a.attrs_len - 1);
            a.attrs_len = next ? (int)(a.attrs + a.attrs_len - next) : 0;
            a.attrs = next;
        }
        size_t slen = 0;
        char *xml = part ? zip_read_entry(z, part, &slen) : NULL;
        n++;
        if (!xml) continue;
        doc_text_mark(out, MARK_SLIDE, n);
        slide_text(xml, slen, false, out);
        free(xml);

        OoxmlRels own;
        ooxml_rels_load(z, part, &own);
        const char *notes = ooxml_rel_by_type(&own, "notesSlide");
        xml = notes ? zip_read_entry(z, notes, &slen) : NULL;
        if (xml) {
            doc_text_mark(out, MARK_NOTES, 0);
            slide_text(xml, slen, true, out);
        }
        free(xml);
        ooxml_rels_free(&own);
    }
    ooxml_rels_free(&rels);
    free(pres);
    return EX_OK;
}
