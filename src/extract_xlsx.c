#include "extract.h"
#include <stdlib.h>
#include <string.h>
#include "markup.h"
#include "ooxml.h"

#define MAX_COLS 256

/* Shared strings, decoded into one buffer; off[i]..off[i+1] is string i. */
typedef struct { DocText text; uint32_t *off; int count, cap; } SharedStrings;

static bool push_offset(SharedStrings *s)
{
    if (s->count == s->cap) {
        int cap = s->cap ? s->cap * 2 : 1024;
        uint32_t *p = (uint32_t *)realloc(s->off, (size_t)cap * sizeof(uint32_t));
        if (!p) return false;
        s->off = p;
        s->cap = cap;
    }
    s->off[s->count++] = (uint32_t)s->text.len;
    return true;
}

/* Tracks <t> inside <si> or <is>, leaving out phonetic hints (<rPh>). */
typedef struct { bool in_t, phonetic; } RichText;

static bool rich_text(RichText *r, const Markup *m, MarkupEvent e)
{
    if (e == MK_TEXT) return r->in_t && !r->phonetic;
    if (markup_is(m, "t")) r->in_t = e == MK_OPEN && !m->self_close;
    else if (markup_is(m, "rPh")) r->phonetic = e == MK_OPEN && !m->self_close;
    return false;
}

static void load_shared(ZipReader *z, SharedStrings *s)
{
    size_t len = 0;
    char *xml = zip_read_entry(z, "xl/sharedStrings.xml", &len);
    if (!xml) return;
    Markup m;
    RichText r = {0};
    bool ok = push_offset(s);
    markup_init(&m, xml, len, false);
    for (MarkupEvent e; ok && (e = markup_next(&m)) != MK_END; ) {
        if (rich_text(&r, &m, e)) markup_append_text(&m, &s->text);
        else if (e != MK_TEXT && markup_is(&m, "si") && (e == MK_CLOSE || m.self_close)) ok = push_offset(s);
    }
    free(xml);
}

/* Line breaks and tabs inside a cell would split it. */
static void append_cell(DocText *out, const char *s, size_t n)
{
    size_t from = out->len;
    doc_text_append(out, s, n);
    for (size_t i = from; i < out->len; i++)
        if (out->text[i] == '\n' || out->text[i] == '\t') out->text[i] = ' ';
}

/* 0-based column of "BC12"; -1 if there is none. */
static int column_of(const char *ref)
{
    int c = 0, i = 0;
    for (; ref[i] >= 'A' && ref[i] <= 'Z' && i < 4; i++) c = c * 26 + (ref[i] - 'A' + 1);
    return i ? c - 1 : -1;
}

static void sheet(const char *xml, size_t len, const SharedStrings *ss, DocText *out)
{
    enum { NUMBER, SHARED, INLINE, BOOLEAN } type = NUMBER;
    Markup m;
    RichText r = {0};
    DocText cell = {0};
    char v[32];
    int row = 0, last_row = 0;      /* last_row = last one written */
    int col = 0, tabs = 0;          /* this cell's column; tabs written in this row */
    bool in_v = false, row_open = false;
    markup_init(&m, xml, len, false);

    for (MarkupEvent e; (e = markup_next(&m)) != MK_END && !out->truncated && !out->oom && !cell.oom; ) {
        if (e == MK_TEXT) {
            if (in_v || rich_text(&r, &m, e)) markup_append_text(&m, &cell);
            continue;
        }
        rich_text(&r, &m, e);
        bool start = e == MK_OPEN, end = e == MK_CLOSE || m.self_close;
        if (markup_is(&m, "row")) {
            if (start) {
                row = markup_attr(&m, "r", v, sizeof v) ? atoi(v) : row + 1;
                col = -1;
                tabs = 0;
            }
            if (end && row_open) {
                doc_text_append(out, "\n", 1);
                last_row = row;
                row_open = false;
            }
        } else if (markup_is(&m, "v")) {
            in_v = start && !m.self_close;
        } else if (markup_is(&m, "c")) {
            if (start) {
                int c = markup_attr(&m, "r", v, sizeof v) ? column_of(v) : -1;
                col = c >= 0 ? c : col + 1;
                type = !markup_attr(&m, "t", v, sizeof v) ? NUMBER
                     : !strcmp(v, "s") ? SHARED : !strcmp(v, "b") ? BOOLEAN : INLINE;
                cell.len = 0;
                cell.truncated = false;
            }
            if (!end || cell.len == 0 || col < tabs || col >= MAX_COLS) continue;
            const char *s = cell.text;
            size_t n = cell.len;
            if (type == SHARED) {
                char num[12];
                if (n >= sizeof num) continue;
                memcpy(num, s, n);
                num[n] = '\0';
                int i = atoi(num);
                if (i < 0 || i >= ss->count - 1) continue;
                s = ss->text.text + ss->off[i];
                n = ss->off[i + 1] - ss->off[i];
                if (n == 0) continue;
            } else if (type == BOOLEAN) {
                bool yes = s[0] == '1';
                s = yes ? "TRUE" : "FALSE";
                n = yes ? 4 : 5;
            }
            if (!row_open) {
                if (row != last_row + 1) doc_text_mark(out, MARK_ROW, (uint32_t)row);
                row_open = true;
            }
            for (; tabs < col; tabs++) doc_text_append(out, "\t", 1);
            append_cell(out, s, n);
        }
    }
    if (row_open) doc_text_append(out, "\n", 1);
    doc_text_free(&cell);
}

ExtractStatus extract_xlsx(struct ZipReader *z, DocText *out)
{
    size_t len = 0;
    char *book = zip_read_entry(z, "xl/workbook.xml", &len);
    if (!book) return EX_FAILED;
    OoxmlRels rels;
    SharedStrings ss = {0};
    ooxml_rels_load(z, "xl/workbook.xml", &rels);
    load_shared(z, &ss);

    Markup m;
    uint32_t n = 0;
    markup_init(&m, book, len, false);
    for (MarkupEvent e; (e = markup_next(&m)) != MK_END && !out->truncated && !out->oom; ) {
        char id[64];
        if (e != MK_OPEN || !markup_is(&m, "sheet") || !markup_attr(&m, "id", id, sizeof id)) continue;
        const char *part = ooxml_rel_by_id(&rels, id);
        size_t slen = 0;
        char *xml = part ? zip_read_entry(z, part, &slen) : NULL;
        doc_text_mark(out, MARK_SHEET, n++);
        if (xml) sheet(xml, slen, &ss, out);
        free(xml);
    }
    ooxml_rels_free(&rels);
    doc_text_free(&ss.text);
    free(ss.off);
    free(book);
    return EX_OK;
}
