#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "extract.h"
#include "ooxml.h"
#include "fixtures/docs.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { printf("  FAIL: %s (line %d)\n", msg, __LINE__); fails++; } \
} while(0)
#define EXTRACT(f, fx) extract_document(f, fx, sizeof fx, &t)

static bool text_is(const DocText *t, const char *want)
{
    bool ok = t->len == strlen(want) && !memcmp(t->text ? t->text : "", want, t->len);
    if (!ok) printf("    got (%d): \"%.*s\"\n", (int)t->len, (int)t->len, t->text ? t->text : "");
    return ok;
}

/* A mark of this kind and value on the line that starts with `line`. */
static bool marked(const DocText *t, DocMarkKind kind, uint32_t value, const char *line)
{
    for (int i = 0; i < t->mark_count; i++) {
        const DocMark *m = &t->marks[i];
        if (m->kind == (uint32_t)kind && m->value == value && t->len - m->off >= strlen(line) &&
            !memcmp(t->text + m->off, line, strlen(line))) return true;
    }
    return false;
}

static int count_marks(const DocText *t, DocMarkKind kind)
{
    int n = 0;
    for (int i = 0; i < t->mark_count; i++) n += t->marks[i].kind == (uint32_t)kind;
    return n;
}

static const char DOCX_TEXT[] =
    "Report\nSupplier payments\nFinal amount & more\nDetails\nfirst item\na\tb\nc\ncell1\tcell2\n"
    "Headertext\nFootertext\nFootnotetext\nEndnotetext\nCommenttext\n";

static int test_word(void)
{
    int fails = 0;
    printf("  test_word...\n");
    DocText t = {0};
    ASSERT(EXTRACT(DOC_WORD, FX_DOCX) == EX_OK && text_is(&t, DOCX_TEXT), "text in order, no deleted text");
    ASSERT(marked(&t, MARK_HEADING, 1, "Report\n"), "Title style");
    ASSERT(marked(&t, MARK_HEADING, 1, "Supplier payments\n"), "a localized heading style, by its name");
    ASSERT(marked(&t, MARK_BULLET, 0, "first item\n"), "list item");
    ASSERT(marked(&t, MARK_HEADING, 3, "Details\n"), "a built-in heading style, by its id");
    ASSERT(t.mark_count == 4, "nothing else is marked");
    doc_text_free(&t);
    ASSERT(EXTRACT(DOC_WORD, FX_DOCX_STORED) == EX_OK && text_is(&t, DOCX_TEXT), "stored entries");
    doc_text_free(&t);
    ASSERT(EXTRACT(DOC_WORD, FX_ZIP_PLAIN) == EX_FAILED, "a ZIP that isn't a Word file");
    doc_text_free(&t);

    static const uint8_t OLE[16] = { 0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1 };
    ASSERT(EXTRACT(DOC_WORD, OLE) == EX_PROTECTED && EXTRACT(DOC_EXCEL, OLE) == EX_PROTECTED, "encrypted Office file");
    ASSERT(extract_document(DOC_WORD, FX_DOCX, sizeof FX_DOCX / 2, &t) == EX_FAILED, "cut in half");
    doc_text_free(&t);
    ASSERT(extract_document(DOC_WORD, (const uint8_t *)"", 0, &t) == EX_FAILED, "empty file");
    doc_text_free(&t);
    return fails;
}

/* Overwrites the uncompressed size of an entry in the central directory. */
static void lie_about_size(uint8_t *zip, size_t len, const char *name, uint32_t size)
{
    for (size_t i = 0; i + 46 + strlen(name) <= len; i++)
        if (!memcmp(zip + i, "PK\x01\x02", 4) && !memcmp(zip + i + 46, name, strlen(name)))
            memcpy(zip + i + 24, &size, 4);
}

static int test_zip_limits(void)
{
    int fails = 0;
    printf("  test_zip_limits...\n");
    size_t n = 0;
    ZipReader *z = zip_open(FX_DOCX, sizeof FX_DOCX);
    ASSERT(z && zip_count(z) == 8 && !strcmp(zip_name(z, 2), "word/document.xml"), "lists entries");
    char *s = z ? zip_read_entry(z, "WORD/Document.xml", &n) : NULL;
    ASSERT(s && n > 100 && s[n] == '\0' && !zip_over_budget(z), "reads, whatever the case");
    free(s);
    ASSERT(z && !zip_read_entry(z, "word/none.xml", &n) && !zip_over_budget(z), "absent");
    zip_close(z);

    DocText t = {0};
    zip_test_set_limits(200, 0);
    ASSERT(EXTRACT(DOC_WORD, FX_DOCX) == EX_FAILED, "the document part is over the entry limit");
    doc_text_free(&t);
    zip_test_set_limits(0, 2100);
    ExtractStatus st = EXTRACT(DOC_WORD, FX_DOCX);
    ASSERT(st == EX_TRUNCATED && t.len > 0 && t.len < sizeof DOCX_TEXT - 1, "the total limit keeps what fits");
    doc_text_free(&t);
    zip_test_set_limits(0, 0);

    uint8_t *lie = (uint8_t *)malloc(sizeof FX_DOCX);
    if (!lie) return fails + 1;
    memcpy(lie, FX_DOCX, sizeof FX_DOCX);
    lie_about_size(lie, sizeof FX_DOCX, "word/document.xml", 10);
    ASSERT(extract_document(DOC_WORD, lie, sizeof FX_DOCX, &t) == EX_FAILED, "more data than claimed is refused");
    doc_text_free(&t);
    free(lie);

    char out[32];
    ASSERT(zip_resolve("ppt/slides/s.xml", "../notes/n.xml", out, 32) && !strcmp(out, "ppt/notes/n.xml"), "..");
    ASSERT(zip_resolve("a/b.xml", "/xl/c.xml", out, 32) && !strcmp(out, "xl/c.xml"), "absolute");
    ASSERT(zip_resolve("b.xml", "./c.xml", out, 32) && !strcmp(out, "c.xml"), ".");
    ASSERT(!zip_resolve("a/b.xml", "../../c.xml", out, 32), "can't leave the root");
    ASSERT(!zip_resolve("a/b.xml", "0123456789012345678901234567890", out, 32), "too long");
    return fails;
}

static int test_excel(void)
{
    int fails = 0;
    printf("  test_excel...\n");
    DocText t = {0};
    ASSERT(EXTRACT(DOC_EXCEL, FX_XLSX) == EX_OK &&
           text_is(&t, "Invoice\t\tContoso\n1240.5\tPaid\n\tTRUE\n8\nsecond\n"), "cells in workbook order");
    ASSERT(marked(&t, MARK_SHEET, 0, "Invoice") && marked(&t, MARK_SHEET, 1, "second"), "sheets");
    ASSERT(count_marks(&t, MARK_ROW) == 1 && marked(&t, MARK_ROW, 115, "\tTRUE"), "only jumps in row numbers");
    doc_text_free(&t);
    return fails;
}

static int test_powerpoint(void)
{
    int fails = 0;
    printf("  test_powerpoint...\n");
    DocText t = {0};
    ASSERT(EXTRACT(DOC_PPT, FX_PPTX) == EX_OK &&
           text_is(&t, "Billing changes\nOne invoice\nNet 14\nSpeak slowly\nLast\n"), "presentation order, then notes");
    ASSERT(marked(&t, MARK_SLIDE, 1, "Billing") && marked(&t, MARK_SLIDE, 2, "Last"), "slides");
    ASSERT(marked(&t, MARK_HEADING, 1, "Billing") && marked(&t, MARK_HEADING, 1, "Last"), "titles");
    ASSERT(marked(&t, MARK_BULLET, 0, "One") && marked(&t, MARK_BULLET, 0, "Net"), "body text");
    ASSERT(marked(&t, MARK_NOTES, 0, "Speak") && count_marks(&t, MARK_NOTES) == 1, "notes");
    doc_text_free(&t);
    return fails;
}

static int test_epub(void)
{
    int fails = 0;
    printf("  test_epub...\n");
    DocText t = {0};
    ASSERT(EXTRACT(DOC_EPUB, FX_EPUB) == EX_OK && text_is(&t, "Preface\nThe Ledger\nMarta\n"),
           "spine order; no head; nothing outside the root");
    ASSERT(marked(&t, MARK_CHAPTER, 0, "Preface") && marked(&t, MARK_CHAPTER, 0, "The Ledger") &&
           count_marks(&t, MARK_CHAPTER) == 2, "chapters");
    ASSERT(marked(&t, MARK_HEADING, 1, "The Ledger"), "heading");
    doc_text_free(&t);
    ASSERT(EXTRACT(DOC_EPUB, FX_EPUB_DRM) == EX_PROTECTED, "encrypted chapter");
    doc_text_free(&t);
    ASSERT(EXTRACT(DOC_EPUB, FX_EPUB_FONT) == EX_OK, "an encrypted font is harmless");
    doc_text_free(&t);
    ASSERT(EXTRACT(DOC_EPUB, FX_ZIP_PLAIN) == EX_FAILED, "not an EPUB");
    doc_text_free(&t);
    return fails;
}

int test_extract_office_run(void)
{
    int fails = 0;
    printf("[extract_office]\n");
    fails += test_word();
    fails += test_zip_limits();
    fails += test_excel();
    fails += test_powerpoint();
    fails += test_epub();
    printf("[extract_office] %d failures\n\n", fails);
    return fails;
}
