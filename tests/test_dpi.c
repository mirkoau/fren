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
    CHECK(layout_status_height(96) == 110 && layout_status_height(144) == 165);
    RECT hd = { 0, 0, 1920, 1080 }, left = { -2560, 0, 0, 1440 }, work = { 0, 0, 1920, 1032 };
    CHECK(layout_lift_y(243, 465, &work) == 243);
    CHECK(layout_lift_y(600, 465, &work) == 1032 - 465);
    CHECK(layout_lift_y(243, 2000, &work) == 0);

    POINT p = layout_launcher_pos(&hd, 96);
    CHECK(p.x == 660 && p.y == 243);
    p = layout_launcher_pos(&hd, 120);
    CHECK(p.x == 585 && p.y == 243);
    p = layout_launcher_pos(&left, 144);
    CHECK(p.x == -1730 && p.y == 324);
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
