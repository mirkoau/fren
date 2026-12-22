#include <stdio.h>
#include <string.h>
#include "doc_glyphs.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { printf("  FAIL: %s (line %d)\n", msg, __LINE__); fails++; } \
} while(0)

/* Only what gfx_path reads: M and L with 2 numbers, C with 6, Z. */
static int well_formed(const char *p)
{
    int n, used = 0;
    if (*p != 'M') return 0;
    while (*p) {
        int want = *p == 'M' || *p == 'L' ? 2 : *p == 'C' ? 6 : *p == 'Z' ? 0 : -1;
        if (want < 0) return 0;
        for (p++; want > 0; want--) {
            float v;
            if (sscanf(p, "%f%n", &v, &n) != 1 || v < -1 || v > 21) return 0;
            p += n;
        }
        while (*p == ' ') p++;
        used++;
    }
    return used > 1;
}

int test_doc_glyphs_run(void)
{
    int fails = 0;
    printf("[doc_glyphs]\n");
    for (int f = DOC_TEXT; f < DOC_FORMAT_COUNT; f++)
        ASSERT(well_formed(doc_glyph((DocFormat)f, L"C:\\a.b")), "a glyph for every format");
    ASSERT(well_formed(DOC_GLYPH_TAG), "the tag's glyph");
    const char *txt = doc_glyph(DOC_TEXT, L"C:\\a.txt");
    ASSERT(txt != doc_glyph(DOC_TEXT, L"C:\\a.LOG") && txt == doc_glyph(DOC_TEXT, L"C:\\x.log\\readme"), "logs have their own");
    ASSERT(doc_glyph(DOC_EXCEL, L"a.xlsx") == doc_glyph(DOC_DELIMITED, L"a.csv"), "tables look alike");
    printf("[doc_glyphs] %d failures\n\n", fails);
    return fails;
}
