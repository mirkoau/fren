#include <stdio.h>
#include "dpi.h"
#include "icon_util.h"

static int failures;
#define CHECK(c) do { if (!(c)) { printf("  FAIL %s:%d %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

static void test_scale(void)
{
    for (int v = -50; v < 1000; v++) CHECK(dpi_px(v, 96) == v);
    CHECK(dpi_px(27, 120) == 34);          /* 33.75 */
    CHECK(dpi_px(62, 144) == 93);
    CHECK(dpi_px(1, 144) == 2 && dpi_px(-1, 144) == -2);
    CHECK(dpi_pxf(10.0f, 144) == 15.0f);
    CHECK(dpi_hairline(96) == 1 && dpi_hairline(120) == 1 && dpi_hairline(144) == 1);
    CHECK(dpi_hairline(168) == 2 && dpi_hairline(192) == 2 && dpi_hairline(288) == 3);
    CHECK(dpi_rescale(100, 96, 192) == 200 && dpi_rescale(200, 192, 96) == 100);
}

static void test_launcher(void)
{
    static const int dpis[] = { 96, 120, 144, 168, 192, 240, 288 };
    CHECK(layout_window_height(0, 96) == 70);
    CHECK(layout_window_height(6, 96) == 70 + 9 + 6 * 62 + 9);
    CHECK(layout_row_top(0, 96) == 76);
    CHECK(layout_status_height(96) == 110 && layout_status_height(144) == 165);
    for (int d = 0; d < 7; d++) {
        int dpi = dpis[d], h = dpi_px(RESULT_HEIGHT, dpi);
        CHECK(layout_row_at(layout_row_top(0, dpi) - 1, 6, 6, 0, dpi) == -1);
        CHECK(layout_row_at(layout_row_top(6, dpi), 6, 6, 0, dpi) == -1);
        CHECK(layout_row_top(5, dpi) + h <= layout_window_height(6, dpi));
        for (int i = 0; i < 6; i++) {      /* click bands are exactly the drawn rows */
            CHECK(layout_row_at(layout_row_top(i, dpi), 6, 6, 0, dpi) == i);
            CHECK(layout_row_at(layout_row_top(i, dpi) + h - 1, 6, 6, 0, dpi) == i);
        }
    }
    /* a scrolled list: 4 of 20 rows showing */
    CHECK(layout_row_at(layout_row_top(0, 96), 20, 4, 16 * 62, 96) == 16);
    CHECK(layout_row_at(layout_row_top(4, 96) - 1, 20, 4, 16 * 62, 96) == 19);
    CHECK(layout_row_at(layout_row_top(4, 96), 20, 4, 0, 96) == -1);       /* below the list */
    CHECK(layout_row_at(layout_row_top(0, 96), 20, 4, 31, 96) == 0 && layout_row_at(layout_row_top(0, 96) + 31, 20, 4, 31, 96) == 1);
    CHECK(layout_scroll_to(0, 3, 20, 4) == 0 && layout_scroll_to(0, 4, 20, 4) == 1);
    CHECK(layout_scroll_to(5, 4, 20, 4) == 4 && layout_scroll_to(5, 6, 20, 4) == 5);
    CHECK(layout_scroll_to(0, 19, 20, 4) == 16 && layout_scroll_to(16, 0, 20, 4) == 0);   /* wrapping */
    CHECK(layout_scroll_to(9, 2, 3, 3) == 0 && layout_scroll_to(3, 0, 0, 0) == 0);        /* the list got shorter */
    RECT hd = { 0, 0, 1920, 1080 }, left = { -2560, 0, 0, 1440 };
    /* the row limit and position keep the full dropdown on screen */
    RECT work = { 0, 0, 1920, 1032 };
    CHECK(layout_fit_rows(10, 1032, 96) == 10);
    CHECK(layout_fit_rows(10, layout_window_height(7, 168), 168) == 7);
    CHECK(layout_fit_rows(3, 10, 96) == 1);
    CHECK(layout_lift_y(388, layout_window_height(3, 96), &work) == 388);
    CHECK(layout_lift_y(388, layout_window_height(10, 96), &work) == 1032 - 708);
    CHECK(layout_lift_y(388, 2000, &work) == 0);

    POINT p = layout_launcher_pos(&hd, 96);
    CHECK(p.x == 660 && p.y == 388);
    p = layout_launcher_pos(&hd, 120);
    CHECK(p.x == 585 && p.y == 388);
    p = layout_launcher_pos(&left, 144);
    CHECK(p.x == -1730 && p.y == 518);
}

static void test_overlay(void)
{
    RECT work = { 0, 0, 1920, 1032 }, bar = { 660, 388, 1260, 458 }, r;
    CHECK(layout_overlay_rect(&bar, 398, &work, 96, &r) && r.left == 1270 && r.right == 1570 && r.top == 388 && r.bottom == 786);
    CHECK(layout_overlay_rect(&bar, 150, &work, 96, &r) && r.bottom - r.top == 274);
    RECT low = { 660, 800, 1260, 870 };
    CHECK(layout_overlay_rect(&low, 150, &work, 96, &r) && r.bottom == 1032 && r.top == 1032 - 274);
    RECT right = { 1100, 388, 1700, 458 };
    CHECK(layout_overlay_rect(&right, 398, &work, 96, &r) && r.right == 1090 && r.left == 790);
    RECT narrow = { 0, 0, 1200, 800 }, mid = { 300, 100, 900, 170 };
    CHECK(!layout_overlay_rect(&mid, 398, &narrow, 96, &r));
    RECT flush = { 0, 0, 1210, 800 };
    CHECK(layout_overlay_rect(&mid, 398, &flush, 96, &r) && r.right == 1210);
    CHECK(layout_overlay_rect(&mid, 2000, &flush, 96, &r) && r.top == 0 && r.bottom == 800);
    RECT big = { 0, 0, 2560, 1400 }, bar2 = { 830, 518, 1730, 623 };
    CHECK(layout_overlay_rect(&bar2, 600, &big, 144, &r) && r.left == 1745 && r.right - r.left == 450);
    RECT second = { -1920, 0, 0, 1080 }, bar3 = { -1260, 388, -660, 458 };
    CHECK(layout_overlay_rect(&bar3, 398, &second, 96, &r) && r.left == -650 && r.right == -350);
}

static void test_downscale(void)
{
    DWORD src[16], dst[4];
    for (int i = 0; i < 16; i++) src[i] = 0xFF336699;
    icon_downscale(src, 4, 4, dst, 2, 2);
    for (int i = 0; i < 4; i++) CHECK(dst[i] == 0xFF336699);
    icon_downscale(src, 4, 4, dst, 1, 3);   /* non-integer ratio */
    for (int i = 0; i < 3; i++) CHECK(dst[i] == 0xFF336699);

    /* transparent pixels lower the alpha but don't bleed their color in */
    DWORD half[4] = { 0xFFFFFFFF, 0x00000000, 0xFFFFFFFF, 0x00000000 };
    icon_downscale(half, 2, 2, dst, 1, 1);
    CHECK(dst[0] == 0x80FFFFFF);
    DWORD clear[4] = { 0 };
    icon_downscale(clear, 2, 2, dst, 1, 1);
    CHECK(dst[0] == 0);
}

int test_dpi_run(void)
{
    failures = 0;
    test_scale();
    test_launcher();
    test_overlay();
    test_downscale();
    printf("[dpi] %d failures\n", failures);
    return failures;
}
