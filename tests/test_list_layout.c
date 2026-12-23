#include <stdio.h>
#include <wchar.h>
#include "list_layout.h"

static int failures;
#define CHECK(c) do { if (!(c)) { printf("  FAIL %s:%d %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)
#define NO_LIMIT (1 << 20)

/* The heights and positions of the frames in fren.fig. */
static void test_design(void)
{
    ListLayout l;
    const SectionBox *a = &l.box[SECTION_APPS], *f = &l.box[SECTION_FILES];
    list_layout(0, 0, SECTION_NONE, NO_LIMIT, 96, &l);
    CHECK(l.height == 70);
    list_layout(3, 0, SECTION_NONE, NO_LIMIT, 96, &l);           /* 02 */
    CHECK(l.height == 274 && a->body_y == 76 && a->body_h == 186 && l.head[SECTION_APPS] == HEAD_NONE);
    list_layout(0, 5, SECTION_NONE, NO_LIMIT, 96, &l);           /* 03 */
    CHECK(l.height == 333 && f->head_y == 71 && f->body_y == 105 && l.head[SECTION_FILES] == HEAD_PLAIN);
    list_layout(1, 3, SECTION_NONE, NO_LIMIT, 96, &l);           /* 04 */
    CHECK(l.height == 341 && f->body_y == 201 && l.head[SECTION_APPS] == HEAD_PLAIN && l.head[SECTION_FILES] == HEAD_PLAIN);
    list_layout(8, 9, SECTION_NONE, NO_LIMIT, 96, &l);           /* 07 */
    CHECK(l.height == 465 && a->body_y == 105 && f->head_y == 291 && f->body_y == 325);
    CHECK(l.head[SECTION_APPS] == HEAD_MORE && l.head[SECTION_FILES] == HEAD_MORE && l.scrolls == SECTION_NONE);
    list_layout(8, 9, SECTION_FILES, NO_LIMIT, 96, &l);          /* 08 */
    CHECK(l.height == 465 && l.head[SECTION_APPS] == HEAD_CLOSED && a->body_h == 0 && f->head_y == 105 && f->body_y == 139);
    CHECK(f->body_h == 318 && l.scrolls == SECTION_FILES && l.scroll_max == 9 * 44 - 318);
    list_layout(8, 9, SECTION_APPS, NO_LIMIT, 96, &l);           /* 08b */
    CHECK(l.height == 465 && a->body_h == 318 && f->head_y == 423 && l.head[SECTION_FILES] == HEAD_CLOSED);
    CHECK(list_max_height(96) == 465);
}

static void test_limits(void)
{
    static const int dpis[] = { 96, 120, 144, 168, 192, 240, 288 };
    ListLayout l;
    list_layout(20, 0, SECTION_NONE, NO_LIMIT, 96, &l);
    CHECK(l.height == 76 + 318 + 12 && l.scrolls == SECTION_APPS && l.scroll_max == 20 * 62 - 318);
    list_layout(8, 3, SECTION_FILES, NO_LIMIT, 96, &l);
    CHECK(l.open == SECTION_NONE);                               /* nothing more to show */
    list_layout(8, 0, SECTION_APPS, NO_LIMIT, 96, &l);
    CHECK(l.open == SECTION_NONE);
    for (int d = 0; d < 7; d++) {
        int dpi = dpis[d], most = list_max_height(dpi);
        for (int apps = 0; apps < 12; apps++)
            for (int files = 0; files < 12; files++)
                for (int open = SECTION_NONE; open < SECTION_COUNT; open++) {
                    list_layout(apps, files, (ListSection)open, most, dpi, &l);
                    CHECK(l.height <= most);
                    list_layout(apps, files, (ListSection)open, dpi_px(300, dpi), dpi, &l);   /* a very low screen */
                    CHECK(l.height <= dpi_px(300, dpi));
                    for (int i = 0; i < apps + files; i++) {
                        if (!list_reachable(&l, i)) continue;
                        SectionBox box[2] = { l.box[0], l.box[1] };
                        if (l.scrolls != SECTION_NONE) box[l.scrolls].scroll = (float)list_scroll_to(&l, 0, i, dpi);
                        int top = list_row_top(&l, box, i, dpi), h = list_row_h(list_section(&l, i), dpi);
                        CHECK(list_row_at(&l, box, top, dpi) == i && list_row_at(&l, box, top + h - 1, dpi) == i);
                    }
                }
    }
}

static void test_moving(void)
{
    ListLayout l;
    list_layout(8, 9, SECTION_NONE, NO_LIMIT, 96, &l);
    CHECK(list_step(&l, 2, 1) == 8 && list_step(&l, 8, -1) == 2);     /* over the header */
    CHECK(list_step(&l, 10, 1) == 0 && list_step(&l, 0, -1) == 10);   /* wraps */
    CHECK(!list_reachable(&l, 3) && list_nearest(&l, 5) == 2 && list_nearest(&l, 16) == 10 && list_nearest(&l, 9) == 9);
    CHECK(list_head_at(&l, l.box, 71, 96) == SECTION_APPS && list_head_at(&l, l.box, 324, 96) == SECTION_FILES);
    CHECK(list_head_at(&l, l.box, 200, 96) == SECTION_NONE && list_row_at(&l, l.box, 300, 96) == -1);

    list_layout(8, 9, SECTION_FILES, NO_LIMIT, 96, &l);
    CHECK(list_step(&l, 16, 1) == 8 && list_step(&l, 8, -1) == 16 && list_nearest(&l, 1) == 8);
    CHECK(list_scroll_to(&l, 0, 14, 96) == 0 && list_scroll_to(&l, 0, 15, 96) == 8 * 44 - 318);
    CHECK(list_scroll_to(&l, 78, 8, 96) == 0 && list_scroll_to(&l, 999, 16, 96) == 78);
    list_layout(1, 2, SECTION_NONE, NO_LIMIT, 96, &l);
    CHECK(list_scroll_to(&l, 50, 2, 96) == 0 && list_head_at(&l, l.box, 80, 96) == SECTION_NONE);
    list_layout(0, 0, SECTION_NONE, NO_LIMIT, 96, &l);
    CHECK(list_nearest(&l, 3) == 0 && !list_reachable(&l, 0) && list_row_at(&l, l.box, 90, 96) == -1);
}

static bool located(const wchar_t *path, const wchar_t *want)
{
    wchar_t out[64];
    list_location(path, L"C:\\Users\\Sam", out, 64);
    if (!wcscmp(out, want)) return true;
    printf("    got %ls\n", out);
    return false;
}

static void test_location(void)
{
    CHECK(located(L"C:\\Users\\Sam\\Documents\\Finance\\a.docx", L"Documents\\Finance"));
    CHECK(located(L"c:\\users\\sam\\Downloads\\a.pdf", L"Downloads"));
    CHECK(located(L"C:\\Users\\Sam\\repos\\ledger\\src\\a.py", L"ledger\\src"));
    CHECK(located(L"C:\\Users\\Sam\\a.txt", L"Users\\Sam"));
    CHECK(located(L"C:\\Windows\\Fonts\\a.ttf", L"Windows\\Fonts"));
    CHECK(located(L"C:\\Users\\Samuel\\x\\a.txt", L"Samuel\\x"));
    CHECK(located(L"D:\\a.txt", L"D:\\"));
    CHECK(located(L"D:\\Work\\a.txt", L"D:\\Work"));
    CHECK(located(L"D:\\Work\\2026\\Q1\\a.txt", L"2026\\Q1"));
    CHECK(located(L"nothing", L""));
    wchar_t tiny[6];
    list_location(L"D:\\Work\\a.txt", NULL, tiny, 6);
    CHECK(!wcscmp(tiny, L"D:\\Wo"));
}

int test_list_layout_run(void)
{
    failures = 0;
    test_design();
    test_limits();
    test_moving();
    test_location();
    printf("[list_layout] %d failures\n", failures);
    return failures;
}
