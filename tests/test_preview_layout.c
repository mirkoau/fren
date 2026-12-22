#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "preview_layout.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { printf("  FAIL: %s (line %d)\n", msg, __LINE__); fails++; } \
} while(0)

#ifdef __SANITIZE_ADDRESS__
#define LIMIT_MS 25   /* checked builds are several times slower */
#else
#define LIMIT_MS 5
#endif
#define W 300.0f
#define H 380.0f

static PvLayout g_l;
static ContentDoc g_d;

static float measure(void *ctx, PvFont font, const wchar_t *text, int len)
{
    (void)ctx; (void)text;
    return (float)len * (font == PF_H1 ? 11.0f : 6.0f);
}

/* `current` picks which "match" is the current one. */
static void doc_begin(const wchar_t *path)
{
    content_doc_free(&g_d);
    memset(&g_d, 0, sizeof(g_d));
    wcscpy_s(g_d.path, MAX_PATH, path);
    g_d.format = doc_format_for_path(path);
}
static void add(const char *s) { doc_text_append(&g_d.doc, s, strlen(s)); }

static bool layout(int current)
{
    int n = 0;
    free(g_d.matches);
    g_d.matches = (ContentMatch *)calloc(CONTENT_MATCH_MAX, sizeof(ContentMatch));
    for (size_t i = 0; i + 5 <= g_d.doc.len && n < CONTENT_MATCH_MAX; i++)
        if (!memcmp(g_d.doc.text + i, "match", 5)) g_d.matches[n++] = (ContentMatch){ (uint32_t)i, 5, 0 };
    g_d.match_count = n;
    g_d.current = current;
    pv_layout(&g_d, W, H, measure, NULL, &g_l);
    return n > current;
}

static const PvOp *find(const wchar_t *text, int from)
{
    int n = (int)wcslen(text);
    for (int i = from; i < g_l.count; i++)
        if (g_l.ops[i].kind == PV_TEXT_RUN && g_l.ops[i].text_len == n && !wcsncmp(g_l.text + g_l.ops[i].text_off, text, (size_t)n))
            return &g_l.ops[i];
    return NULL;
}
/* The run that contains the text. */
static const PvOp *has(const wchar_t *text)
{
    int n = (int)wcslen(text);
    for (int i = 0; i < g_l.count; i++)
        for (int k = 0; g_l.ops[i].kind == PV_TEXT_RUN && k + n <= g_l.ops[i].text_len; k++)
            if (!wcsncmp(g_l.text + g_l.ops[i].text_off + k, text, (size_t)n)) return &g_l.ops[i];
    return NULL;
}
static int strong(void)
{
    int n = 0;
    for (int i = 0; i < g_l.count; i++) n += g_l.ops[i].kind == PV_ROUND && g_l.ops[i].color == PC_MATCH_FILL;
    return n;
}
static int rects(int color)
{
    int n = 0;
    for (int i = 0; i < g_l.count; i++) n += g_l.ops[i].kind != PV_TEXT_RUN && g_l.ops[i].color == color;
    return n;
}

/* True for every layout: centred, one strong highlight, inside the viewport, whole characters. */
static bool sane(float line)
{
    const PvOp *m = NULL;
    for (int i = 0; i < g_l.count; i++) {
        const PvOp *o = &g_l.ops[i];
        if (o->y > H || o->y + o->h < 0) { printf("    op %d outside: y %.1f h %.1f\n", i, o->y, o->h); return false; }
        if (o->kind != PV_TEXT_RUN) continue;
        if (o->color == PC_MATCH_TEXT) m = o;
        if (o->text_len <= 0 || o->text_off + o->text_len > g_l.text_len || o->x + o->w > W + 0.5f || o->x < 0) {
            printf("    op %d \"%.*ls\" x %.1f w %.1f\n", i, o->text_len, g_l.text + o->text_off, o->x, o->w);
            return false;
        }
        const wchar_t *t = g_l.text + o->text_off;
        if (IS_LOW_SURROGATE(t[0]) || IS_HIGH_SURROGATE(t[o->text_len - 1])) { printf("    split pair\n"); return false; }
    }
    if (!m || strong() != 1) { printf("    match %d strong %d ops %d\n", m != NULL, strong(), g_l.count); return false; }
    if (fabsf(m->y + m->h / 2 - H / 2) > line) { printf("    centre %.1f\n", m->y + m->h / 2); return false; }
    return m->text_len == 5;
}

static void filler(int lines, const char *line)
{
    for (int i = 0; i < lines; i++) add(line);
}

static int test_kinds(void)
{
    int fails = 0;
    printf("  test_kinds...\n");
    ASSERT(pv_kind(DOC_EXCEL) == PV_SHEET && pv_kind(DOC_DELIMITED) == PV_SHEET && pv_kind(DOC_PPT) == PV_SLIDE &&
           pv_kind(DOC_CODE) == PV_CODE && pv_kind(DOC_TEXT) == PV_TEXT && pv_kind(DOC_MARKDOWN) == PV_TEXT &&
           pv_kind(DOC_HTML) == PV_TEXT && pv_kind(DOC_EPUB) == PV_BOOK && pv_kind(DOC_WORD) == PV_WORD &&
           pv_kind(DOC_PDF) == PV_PDF, "kinds");
    static const wchar_t *paths[] = { L"a.xlsx", L"a.csv", L"a.pptx", L"a.c", L"a.txt", L"a.md", L"a.epub", L"a.docx", L"a.pdf" };
    for (int i = 0; i < 9; i++) {
        for (int where = 0; where < 3; where++) {
            doc_begin(paths[i]);
            if (where) filler(where == 1 ? 3 : 3000, "some words of a line that wraps around at least once in the preview\n");
            add("here is a match among \xF0\x9F\x9A\x80\xF0\x9F\x9A\x80 and a second match in the line\n");
            if (where < 2) filler(100, "and more text\n");
            if (!layout(0) || !sane(24.0f)) { printf("  FAIL: %ls, case %d (line %d)\n", paths[i], where, __LINE__); fails++; }
        }
        doc_begin(paths[i]);
        add("match");
        ASSERT(layout(0) && sane(24.0f), "a document of one word");
        /* Emoji and words of every length at every wrap position. */
        for (int k = 0; k < 24; k++) {
            doc_begin(paths[i]);
            for (int n = 0; n < k; n++) add("x");
            for (int n = 0; n < 60; n++) add("\xF0\x9F\x9A\x80");
            add(" match");
            if (!layout(0) || !sane(24.0f)) { printf("  FAIL: %ls, emoji after %d (line %d)\n", paths[i], k, __LINE__); fails++; break; }
        }
    }
    doc_begin(L"a.txt");
    add("nothing");
    g_d.match_count = 0;
    pv_layout(&g_d, W, H, measure, NULL, &g_l);
    ASSERT(g_l.count == 0, "nothing without a match");
    return fails;
}

static int test_text(void)
{
    int fails = 0;
    printf("  test_text...\n");
    doc_begin(L"a.md");
    add("# Tax notes\n\n## What to keep\n- Receipts\n* every match from until the end of the line that is longer than it is wide\n\nin the folder `Finance/match` a week");
    ASSERT(layout(0) && sane(20), "markdown");
    const PvOp *h1 = find(L"Tax notes", 0), *h2 = find(L"What to keep", 0), *b = find(L"\x2022", 0), *first = has(L"Receipts");
    ASSERT(h1 && h1->font == PF_H1 && h1->color == PC_HEADING && h2 && h2->font == PF_H2, "headings without their marks");
    ASSERT(b && first && b->x < first->x && b->y == first->y, "bullets");
    const PvOp *wrapped = has(L"wide");
    ASSERT(wrapped && wrapped->x == first->x && !has(L"*") && !has(L"`"), "a hanging indent");
    const PvOp *code = find(L"Finance/", 0), *weak = find(L"match", (int)(code - g_l.ops));
    ASSERT(code && code->font == PF_INLINE_CODE && weak && weak->font == PF_INLINE_CODE && weak->color == PC_WEAK &&
           rects(PC_CHIP) == 1, "inline code");
    ASSERT(weak && weak[1].kind == PV_UNDERLINE && weak[1].x == weak->x && weak[1].w == weak->w, "other matches are underlined");
    doc_begin(L"a.txt");
    add("# not a heading\n- not a list `match`\n");
    ASSERT(layout(0) && has(L"# not a heading") && has(L"- not a list `"), "plain text stays as it is");
    doc_begin(L"a.html");
    doc_text_mark(&g_d.doc, MARK_HEADING, 1);
    add("Title\n");
    doc_text_mark(&g_d.doc, MARK_BULLET, 0);
    add("item match\n");
    ASSERT(layout(0) && find(L"Title", 0) && find(L"Title", 0)->font == PF_H1 && find(L"\x2022", 0), "HTML by its marks");
    return fails;
}

static int test_sheet(void)
{
    int fails = 0;
    printf("  test_sheet...\n");
    doc_begin(L"a.xlsx");
    doc_text_mark(&g_d.doc, MARK_SHEET, 0);
    add("one\ttwo\t3\n");
    doc_text_mark(&g_d.doc, MARK_ROW, 115);
    add("Invoice match\tContoso\t1 240,00\nmore\n");
    doc_text_mark(&g_d.doc, MARK_SHEET, 1);
    add("second\n");
    ASSERT(layout(0) && sane(24), "sheet");
    const PvOp *n = find(L"115", 0), *next = find(L"116", 0), *num = find(L"1 240,00", 0), *name = find(L"Contoso", 0);
    ASSERT(n && next && next->y == n->y + 24 && find(L"1", 0), "row numbers from the marks");
    const PvOp *second = has(L"second"), *one = find(L"1", (int)(next - g_l.ops));
    ASSERT(second && one && one->y == second->y, "and from 1 in each sheet");
    ASSERT(n && n->color == PC_MATCH_FILL && next && next->color == PC_MUTED && rects(PC_WASH) == 1, "the current row");
    ASSERT(num && fabsf(num->x + num->w - 294) < 6 && name && name->x == 30 + 104 + 6, "numbers to the right, text to the left");
    int outlines = 0;
    for (int i = 0; i < g_l.count; i++) if (g_l.ops[i].kind == PV_OUTLINE) { outlines++; ASSERT(g_l.ops[i].x == 30 && g_l.ops[i].w == 104, "the matched cell"); }
    ASSERT(outlines == 1, "is outlined");

    doc_begin(L"a.csv");
    add("a\tb\tc\td\te\n1\t2\t3\t4\tthis cell is much longer than its column is wide match\tnext\n");
    ASSERT(layout(0) && sane(24) && has(L"next") && !find(L"3", 0) && find(L"e", 0), "starts at a far column, at the match");
    ASSERT(find(L"2", 0), "a CSV's lines are its rows");
    return fails;
}

static int test_code(void)
{
    int fails = 0;
    char s[512];
    printf("  test_code...\n");
    doc_begin(L"a.c");
    for (int i = 1; i < 1300; i++) { sprintf_s(s, sizeof s, "int v%d;\n", i); add(s); }
    add("\treturn match;\n");
    filler(40, "x\n");
    ASSERT(layout(0) && sane(17), "code");
    const PvOp *n = find(L"1300", 0), *before = find(L"1299", 0), *v = has(L"v1299"), *ret = find(L"return", 0), *kw = find(L"int", 0);
    ASSERT(n && before && v && before->y == v->y && n->y == before->y + 17 && has(L"1301"), "line numbers");
    ASSERT(ret && v && ret->y == n->y && kw && kw->color == PC_CODE + 1 && ret->x == kw->x + 24, "tint and tabs");
    ASSERT(rects(PC_WASH) == 1 && n->x + n->w < kw->x, "the current line");
    doc_begin(L"a.c");
    add("short\n");
    for (int i = 0; i < 300; i++) add("y");
    add("match tail\nshort\n");
    ASSERT(layout(0) && sane(17) && !has(L"short"), "a match far to the right");
    doc_begin(L"a.c");
    add("/* open\n");
    filler(30, "still\n");
    add("match */ int\n");
    const PvOp *st = layout(0) ? has(L"still") : NULL;
    ASSERT(st && st->color == PC_CODE + 3, "a comment that began above the preview");
    return fails;
}

static int test_pages(void)
{
    int fails = 0;
    printf("  test_pages...\n");
    doc_begin(L"a.pptx");
    doc_text_mark(&g_d.doc, MARK_SLIDE, 1);
    add("First slide\n");
    doc_text_mark(&g_d.doc, MARK_SLIDE, 2);
    doc_text_mark(&g_d.doc, MARK_HEADING, 1);
    add("Billing\n");
    doc_text_mark(&g_d.doc, MARK_BULLET, 0);
    add("One match per project\n");
    doc_text_mark(&g_d.doc, MARK_NOTES, 0);
    add("Speak about the match slowly\n");
    doc_text_mark(&g_d.doc, MARK_SLIDE, 3);
    add("Third\n");
    ASSERT(layout(0) && sane(20), "slide");
    const PvOp *title = find(L"Billing", 0), *notes = has(L"Speak about"), *label = find(L"SPEAKER NOTES", 0);
    ASSERT(title && title->font == PF_SLIDE_TITLE && title->color == PC_PAPER_HEADING && !has(L"First"), "starts at its slide");
    ASSERT(notes && label && notes->color == PC_BODY && label->y > title->y && notes->y > label->y, "followed by its notes");
    ASSERT(g_l.count && rects(PC_PAPER) >= 1, "on a card");
    for (int i = 0; i < g_l.count; i++) if (g_l.ops[i].color == PC_PAPER) { ASSERT(g_l.ops[i].w == 272 && g_l.ops[i].h >= 153 && g_l.ops[i].y + g_l.ops[i].h < label->y, "of its size"); break; }
    ASSERT(layout(1) && sane(20) && find(L"match", 0), "a match in the notes");

    doc_begin(L"a.pdf");
    doc_text_mark(&g_d.doc, MARK_PAGE, 1);
    add("the end of a page in writing\n");
    doc_text_mark(&g_d.doc, MARK_PAGE, 2);
    add("the tenant shall pay each match within 14 days\n");
    ASSERT(layout(0) && sane(15), "PDF");
    const PvOp *c[2] = { 0 };
    int n = 0;
    for (int i = 0; i < g_l.count; i++) if (g_l.ops[i].color == PC_PAPER && n < 2) c[n++] = &g_l.ops[i];
    ASSERT(n == 2 && c[0]->x == 24 && c[0]->w == 252 && fabsf(c[1]->y - (c[0]->y + c[0]->h) - 8) < 0.1f, "two pages with a gap");

    doc_begin(L"a.epub");
    doc_text_mark(&g_d.doc, MARK_CHAPTER, 0);
    doc_text_mark(&g_d.doc, MARK_HEADING, 1);
    add("The Ledger\n");
    add("Inside was a match that is long enough to need more than a single line of the page\nShe read it.\n");
    ASSERT(layout(0) && sane(21), "book");
    title = find(L"The Ledger", 0);
    const PvOp *p1 = has(L"Inside"), *p2 = has(L"She read"), *rest = has(L"page");
    ASSERT(title && title->font == PF_CHAPTER && fabsf(title->x + title->w / 2 - 150) < 1 && rects(PC_PAPER_RULE) == 1, "a centred chapter title");
    ASSERT(p1 && p2 && rest && p1->x == p2->x && p1->x > rest->x, "first lines are indented");

    doc_begin(L"a.docx");
    doc_text_mark(&g_d.doc, MARK_HEADING, 2);
    add("Payments\n");
    add("First match.\nSecond.\n");
    ASSERT(layout(0) && sane(19), "Word");
    title = find(L"Payments", 0);
    p1 = has(L"First"); p2 = has(L"Second");
    ASSERT(title && title->font == PF_WORD_H && p1 && p2 && p2->y == p1->y + 19 + 14, "paragraph gaps");
    ASSERT(g_l.count && g_l.ops[0].color == PC_PAPER && g_l.ops[0].w == W && g_l.ops[0].h == H && g_l.ops[0].y == 0, "the page fills the overlay");
    return fails;
}

static int test_large(void)
{
    int fails = 0;
    LARGE_INTEGER f, a, b;
    printf("  test_large...\n");
    QueryPerformanceFrequency(&f);
    static const wchar_t *paths[] = { L"a.txt", L"a.c", L"a.csv", L"a.pdf", L"a.docx", L"a.pptx" };
    char *big = (char *)malloc(DOC_TEXT_MAX);
    if (!big) return 1;
    for (int spaces = 0; spaces < 2; spaces++) {
        memset(big, 'z', DOC_TEXT_MAX);
        for (int i = 5; spaces && i < (int)DOC_TEXT_MAX; i += 6) big[i] = ' ';
        memcpy(big + 3000000, " match ", 7);
        for (int i = 0; i < 6; i++) {
            doc_begin(paths[i]);
            doc_text_append(&g_d.doc, big, DOC_TEXT_MAX);
            if (!layout(0) || !sane(24)) { printf("  FAIL: %ls as one line (line %d)\n", paths[i], __LINE__); fails++; }
            double best = 1e9;
            for (int k = 0; k < 5; k++) {
                QueryPerformanceCounter(&a);
                pv_layout(&g_d, W, H, measure, NULL, &g_l);
                QueryPerformanceCounter(&b);
                double ms = (double)(b.QuadPart - a.QuadPart) * 1000 / (double)f.QuadPart;
                if (ms < best) best = ms;
            }
            if (best > LIMIT_MS) { printf("  FAIL: %ls took %.1f ms (line %d)\n", paths[i], best, __LINE__); fails++; }
        }
    }
    free(big);
    return fails;
}

int test_preview_layout_run(void)
{
    int fails = 0;
    printf("[preview_layout]\n");
    fails += test_kinds();
    fails += test_text();
    fails += test_sheet();
    fails += test_code();
    fails += test_pages();
    fails += test_large();
    content_doc_free(&g_d);
    printf("[preview_layout] %d failures\n\n", fails);
    return fails;
}
