#include "extract.h"
#include <stdlib.h>
#include <string.h>
#include "markup.h"
#include "zip_read.h"

/* Heading styles by id. Ids are localized ("Nadpis1"), their names aren't ("heading 1"). */
#define MAX_STYLES 64
typedef struct { char id[64]; int level; } HeadingStyle;
typedef struct { HeadingStyle s[MAX_STYLES]; int count; } HeadingStyles;

static int level_from_name(const char *name)
{
    if (!_stricmp(name, "title")) return 1;
    if (!_strnicmp(name, "heading ", 8) && name[8] >= '1' && name[8] <= '6' && !name[9]) return name[8] - '0';
    return 0;
}

static void load_styles(ZipReader *z, HeadingStyles *out)
{
    size_t len = 0;
    char *xml = zip_read_entry(z, "word/styles.xml", &len);
    if (!xml) return;
    Markup m;
    char id[64] = "", v[64];
    markup_init(&m, xml, len, false);
    for (MarkupEvent e; (e = markup_next(&m)) != MK_END && out->count < MAX_STYLES; ) {
        if (e != MK_OPEN) continue;
        if (markup_is(&m, "style")) {
            if (!markup_attr(&m, "styleId", id, sizeof id)) id[0] = '\0';
        } else if (id[0] && markup_is(&m, "name") && markup_attr(&m, "val", v, sizeof v)) {
            int level = level_from_name(v);
            if (level) {
                strcpy(out->s[out->count].id, id);
                out->s[out->count++].level = level;
            }
        }
    }
    free(xml);
}

static int style_level(const HeadingStyles *st, const char *id)
{
    for (int i = 0; i < st->count; i++) if (!strcmp(st->s[i].id, id)) return st->s[i].level;
    if (!_stricmp(id, "Title")) return 1;
    if (!_strnicmp(id, "Heading", 7) && id[7] >= '1' && id[7] <= '6' && !id[8]) return id[7] - '0';
    return 0;
}

static void word_part(const char *xml, size_t len, const HeadingStyles *st, DocText *out)
{
    Markup m;
    int  deleted = 0, cells = 0, table = 0;
    int  level = 0;
    bool bullet = false, in_text = false;
    bool open = false;       /* this paragraph has text */
    bool in_cell = false, cell_text = false;
    markup_init(&m, xml, len, false);

    for (MarkupEvent e; (e = markup_next(&m)) != MK_END && !out->truncated && !out->oom; ) {
        if (e == MK_TEXT) {
            if (!in_text || deleted || m.text_len == 0) continue;
            if (!open) {
                if (in_cell) { if (cell_text) doc_text_append(out, " ", 1); }
                else if (level) doc_text_mark(out, MARK_HEADING, (uint32_t)level);
                else if (bullet) doc_text_mark(out, MARK_BULLET, 0);
            }
            open = true;
            if (in_cell) cell_text = true;
            markup_append_text(&m, out);
            continue;
        }
        bool start = e == MK_OPEN, end = e == MK_CLOSE || m.self_close;
        if (markup_is(&m, "t")) {
            in_text = start && !m.self_close;
        } else if (markup_is(&m, "p")) {
            if (start) { level = 0; bullet = false; }
            if (end) {
                if (open && !in_cell) doc_text_append(out, "\n", 1);
                open = false;
            }
        } else if (markup_is(&m, "del") || markup_is(&m, "moveFrom")) {
            if (start && !m.self_close) deleted++;
            else if (!start && deleted) deleted--;
        } else if (start && markup_is(&m, "pStyle")) {
            char id[64];
            if (markup_attr(&m, "val", id, sizeof id)) level = style_level(st, id);
        } else if (start && markup_is(&m, "numPr")) {
            bullet = true;
        } else if (start && !deleted && markup_is(&m, "tab") && open) {
            doc_text_append(out, in_cell ? " " : "\t", 1);
        } else if (start && !deleted && open && (markup_is(&m, "br") || markup_is(&m, "cr"))) {
            doc_text_append(out, in_cell ? " " : "\n", 1);
        } else if (markup_is(&m, "tbl")) {
            table += start ? 1 : -1;
        } else if (markup_is(&m, "tr") && table == 1) {   /* nested tables join their outer cell */
            if (start) cells = 0;
            else if (cells) doc_text_append(out, "\n", 1);
        } else if (markup_is(&m, "tc") && table == 1) {
            in_cell = start;
            cell_text = false;
            if (start && cells++) doc_text_append(out, "\t", 1);
        }
    }
    if (open || in_cell) doc_text_append(out, "\n", 1);
}

ExtractStatus extract_docx(struct ZipReader *z, DocText *out)
{
    size_t len = 0;
    char *xml = zip_read_entry(z, "word/document.xml", &len);
    if (!xml) return EX_FAILED;
    HeadingStyles *st = (HeadingStyles *)calloc(1, sizeof(*st));
    if (!st) { free(xml); return EX_FAILED; }
    load_styles(z, st);
    word_part(xml, len, st, out);
    free(xml);

    static const char *const PARTS[] = { "word/header", "word/footer", "word/footnotes", "word/endnotes", "word/comments" };
    for (int k = 0; k < 5; k++) {
        size_t plen = strlen(PARTS[k]);
        for (int i = 0; i < zip_count(z); i++) {
            char name[64];
            const char *n = zip_name(z, i);
            if (strncmp(n, PARTS[k], plen) || strlen(n) >= sizeof name) continue;
            strcpy(name, n);
            const char *rest = name + plen;   /* "", or the number in "header1" */
            rest += strspn(rest, "0123456789");
            if (strcmp(rest, ".xml") || !(xml = zip_read_entry(z, name, &len))) continue;
            word_part(xml, len, st, out);
            free(xml);
        }
    }
    free(st);
    return EX_OK;
}
