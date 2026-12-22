#include "fuzz.h"
#include "extract.h"
#include "zip_read.h"
#include "miniz.h"

static void check_doc(const DocText *t)
{
    CHECK(t->len <= DOC_TEXT_MAX && t->mark_count <= DOC_MARKS_MAX);
    for (int i = 0; i < t->mark_count; i++)
        CHECK(t->marks[i].off <= t->len && (i == 0 || t->marks[i].off >= t->marks[i - 1].off));
}

static void extract(DocFormat f, const uint8_t *data, size_t n)
{
    DocText t = {0};
    ExtractStatus st = extract_document(f, data, n, &t);
    CHECK(st <= EX_FAILED);
    if (st == EX_OK) CHECK(t.len > 0);
    check_doc(&t);
    doc_text_free(&t);
}

/* Input: a selector byte, then either a raw ZIP (bit 7), or the parts of a document
 * separated by 0xFF, which are packed into a valid ZIP so mutations reach the parsers. */
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static const DocFormat F[] = { DOC_WORD, DOC_EXCEL, DOC_PPT, DOC_EPUB };
    static const char *const PARTS[4][6] = {
        { "word/document.xml", "word/styles.xml", "word/footnotes.xml", "word/header1.xml", "word/comments.xml", "x" },
        { "xl/workbook.xml", "xl/_rels/workbook.xml.rels", "xl/sharedStrings.xml", "xl/worksheets/sheet1.xml",
          "xl/worksheets/sheet2.xml", "x" },
        { "ppt/presentation.xml", "ppt/_rels/presentation.xml.rels", "ppt/slides/slide1.xml",
          "ppt/slides/_rels/slide1.xml.rels", "ppt/notesSlides/notesSlide1.xml", "x" },
        { "META-INF/container.xml", "c.opf", "a.xhtml", "b.xhtml", "META-INF/encryption.xml", "x" },
    };
    if (size < 1) return 0;
    int f = data[0] & 3;
    if (data[0] & 0x80) {
        uint8_t *exact = (uint8_t *)malloc(size);
        CHECK(exact != NULL);
        memcpy(exact, data + 1, size - 1);
        extract(F[f], exact, size - 1);
        free(exact);
        return 0;
    }
    mz_zip_archive z;
    memset(&z, 0, sizeof z);
    CHECK(mz_zip_writer_init_heap(&z, 0, size + 2048));
    const uint8_t *p = data + 1, *end = data + size;
    for (int i = 0; i < 6 && p < end; i++) {
        const uint8_t *q = (const uint8_t *)memchr(p, 0xFF, (size_t)(end - p));
        if (!q) q = end;
        CHECK(mz_zip_writer_add_mem(&z, PARTS[f][i], p, (size_t)(q - p), MZ_NO_COMPRESSION));
        p = q < end ? q + 1 : end;
    }
    void *zip = NULL;
    size_t n = 0;
    CHECK(mz_zip_writer_finalize_heap_archive(&z, &zip, &n));
    mz_zip_writer_end(&z);
    extract(F[f], (const uint8_t *)zip, n);
    mz_free(zip);
    return 0;
}
