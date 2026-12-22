#include "fuzz.h"
#include <windows.h>
#include "extract.h"
#include "markup.h"

static void check_doc(const DocText *t)
{
    CHECK(t->len <= DOC_TEXT_MAX && t->mark_count <= DOC_MARKS_MAX);
    for (size_t i = 0; i < t->len; i++) {
        unsigned char c = (unsigned char)t->text[i];
        CHECK(c >= 0x20 || c == '\n' || c == '\t');
    }
    for (int i = 0; i < t->mark_count; i++)
        CHECK(t->marks[i].off <= t->len && (i == 0 || t->marks[i].off >= t->marks[i - 1].off));
}

/* Input: a selector byte, then the document. */
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size < 1) return 0;
    uint8_t sel = *data++;
    size--;
    uint8_t *exact = (uint8_t *)malloc(size ? size : 1);   /* exact, so ASan sees any overrun */
    CHECK(exact != NULL);
    memcpy(exact, data, size);

    static const DocFormat F[] = { DOC_TEXT, DOC_HTML, DOC_DELIMITED, DOC_CODE };
    DocText t = {0};
    ExtractStatus st = extract_document(F[sel & 3], exact, size, &t);
    check_doc(&t);
    if (st == EX_OK) CHECK(t.len > 0);
    doc_text_free(&t);

    Markup m;
    size_t events = 0;
    markup_init(&m, (const char *)exact, size, (sel & 4) != 0);
    for (MarkupEvent e; (e = markup_next(&m)) != MK_END; ) {
        CHECK(++events <= size);
        if (e == MK_OPEN) {
            char v[8];
            if (markup_attr(&m, "a", v, sizeof v)) CHECK(memchr(v, 0, sizeof v) != NULL);
        }
        if (e == MK_TEXT) markup_append_text(&m, &t);
    }
    check_doc(&t);
    doc_text_free(&t);
    free(exact);
    return 0;
}
