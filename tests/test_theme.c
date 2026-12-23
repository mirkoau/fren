#include <math.h>
#include <stdio.h>
#include <string.h>
#include "theme.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { printf("  FAIL: %s (line %d)\n", msg, __LINE__); fails++; } \
} while(0)

static int test_color_lookup(void)
{
    int fails = 0;
    printf("  test_color_lookup...\n");
    for (int i = 0; i < COLOR_THEME_COUNT; i++) {
        const ColorTheme *t = theme_color((ColorThemeId)i);
        ASSERT(t != NULL, "theme_color non-NULL");
        /* sentinel: every palette must populate query + tint; 0 = forgotten palette */
        ASSERT(t->query != 0, "color theme query populated");
        ASSERT(t->acrylic_tint != 0, "color theme acrylic_tint populated");
        ASSERT(t->chip_bg != 0,        "chip_bg populated");
        ASSERT(t->chip_bg_hot != 0,    "chip_bg_hot populated");
        ASSERT(t->chip_border != 0,    "chip_border populated");
        ASSERT(t->chip_name != 0,      "chip_name populated");
        ASSERT(t->chip_name_hot != 0,  "chip_name_hot populated");
        ASSERT(t->chip_key_border != 0,"chip_key_border populated");
        ASSERT(t->chip_key_text != 0,  "chip_key_text populated");
        ASSERT(theme_color_label((ColorThemeId)i) != NULL, "color label non-NULL");
        const char *key = theme_color_key((ColorThemeId)i);
        ASSERT(key != NULL, "color key non-NULL");
        ASSERT(theme_color_from_key(key) == (ColorThemeId)i, "color key round-trips");
    }
    ASSERT(theme_color_from_key("garbage") == COLOR_THEME_GLASS, "unknown color key -> Glass");
    return fails;
}

static int test_shape_lookup(void)
{
    int fails = 0;
    printf("  test_shape_lookup...\n");
    for (int i = 0; i < SHAPE_THEME_COUNT; i++) {
        const ShapeTheme *t = theme_shape((ShapeThemeId)i);
        ASSERT(t != NULL, "theme_shape non-NULL");
        /* sentinel: dwm_pref is never 0 (DWMWCP_DEFAULT) for a real shape */
        ASSERT(t->dwm_pref != 0, "shape theme dwm_pref populated");
        ASSERT(theme_shape_label((ShapeThemeId)i) != NULL, "shape label non-NULL");
        const char *key = theme_shape_key((ShapeThemeId)i);
        ASSERT(key != NULL, "shape key non-NULL");
        ASSERT(theme_shape_from_key(key) == (ShapeThemeId)i, "shape key round-trips");
    }
    ASSERT(theme_shape_from_key("garbage") == SHAPE_THEME_DEFAULT, "unknown shape key -> Default");
    return fails;
}

static int test_glass_parity(void)
{
    int fails = 0;
    printf("  test_glass_parity...\n");
    /* Glass must equal the constants window.c shipped before theming. */
    const ColorTheme *g = theme_color(COLOR_THEME_GLASS);
    ASSERT(g->acrylic_tint   == 0x33000000,       "glass tint");
    ASSERT(g->placeholder    == RGB(120,120,120), "glass placeholder");
    ASSERT(g->query          == RGB(220,220,220), "glass query");
    ASSERT(g->cursor         == RGB(255,255,255), "glass cursor");
    ASSERT(g->separator      == RGB(55,55,55),    "glass separator");
    ASSERT(g->selection_fill == 0x4DFFFFFF,       "glass selection_fill");
    ASSERT(g->prime          == RGB(0,0,0),       "glass prime");
    ASSERT(g->opaque         == false,            "glass translucent");

    const ShapeTheme *d = theme_shape(SHAPE_THEME_DEFAULT);
    ASSERT(d->selection_radius == 10.0f, "default selection_radius");
    ASSERT(d->pill_radius      == 4.0f,  "default pill_radius");
    /* Default rounds via DWM (ROUND ~8px) on every color, so Charcoal/Cream get
     * the same antialiased corners as Glass. */
    ASSERT(d->dwm_pref         == THEME_DWMWCP_ROUND, "default rounds via DWM");

    const ShapeTheme *sharp = theme_shape(SHAPE_THEME_SHARP);
    ASSERT(sharp->dwm_pref      == THEME_DWMWCP_DONOTROUND, "sharp is square");
    ASSERT(sharp->selection_radius == 0.0f, "sharp selection_radius");

    /* Cream and Charcoal render opaque; Glass keeps its acrylic. */
    ASSERT(theme_color(COLOR_THEME_CREAM)->opaque    == true,  "cream opaque");
    ASSERT(theme_color(COLOR_THEME_CHARCOAL)->opaque == true,  "charcoal opaque");
    ASSERT(theme_color(COLOR_THEME_GLASS)->opaque    == false, "glass translucent");
    return fails;
}

static double lum(COLORREF c)
{
    double v[3] = { GetRValue(c) / 255.0, GetGValue(c) / 255.0, GetBValue(c) / 255.0 };
    for (int i = 0; i < 3; i++) v[i] = v[i] <= 0.03928 ? v[i] / 12.92 : pow((v[i] + 0.055) / 1.055, 2.4);
    return 0.2126 * v[0] + 0.7152 * v[1] + 0.0722 * v[2];
}

static double contrast(COLORREF a, COLORREF b)
{
    double x = lum(a), y = lum(b);
    return x > y ? (x + 0.05) / (y + 0.05) : (y + 0.05) / (x + 0.05);
}

static int test_document_colors(void)
{
    int fails = 0;
    printf("  test_document_colors...\n");
    for (int i = 0; i < COLOR_THEME_COUNT; i++) {
        const ColorTheme *t = theme_color((ColorThemeId)i);
        const DWORD all[] = { t->folder_active, t->counter_active, t->counter, t->file_name, t->section_label,
            t->section_action, t->selection_fill_file, t->scroll_thumb, t->weak_active, t->match_text, t->tag_text, t->doc_glyph, t->status_text, t->match_fill,
            t->tag_bg, t->pv_heading, t->pv_body, t->pv_muted, t->pv_line_no, t->pv_grid,
            t->pv_gutter, t->pv_dim, t->pv_chip, t->pv_wash };
        for (int k = 0; k < (int)ARRAYSIZE(all); k++) ASSERT(all[k] != 0, "every document color is set");
        for (int k = 0; k < 7; k++) ASSERT(t->code[k] != 0, "every code color is set");
        COLORREF fill = RGB(t->match_fill >> 16 & 0xFF, t->match_fill >> 8 & 0xFF, t->match_fill & 0xFF);
        ASSERT(contrast(t->match_text, fill) >= 4.5, "the current match is readable");
        if (!t->opaque) continue;
        const COLORREF text[] = { t->file_name, t->counter, t->section_label, t->section_action, t->pv_body };
        for (int k = 0; k < 5; k++) ASSERT(contrast(text[k], t->prime) >= 3.0, "document text is readable");
        for (int k = 0; k < 7; k++) ASSERT(contrast(t->code[k], t->prime) >= 3.0, "code is readable");
    }
    for (int i = 0; i < PAPER_COUNT; i++) {
        const PaperTheme *p = theme_paper((PaperId)i);
        ASSERT(contrast(p->text, p->bg) >= 4.5 && contrast(p->heading, p->bg) >= 4.5 &&
               contrast(p->weak, p->bg) >= 4.5, "paper is readable");
    }
    return fails;
}

int test_theme_run(void)
{
    int fails = 0;
    printf("[theme]\n");
    fails += test_color_lookup();
    fails += test_shape_lookup();
    fails += test_glass_parity();
    fails += test_document_colors();
    printf("[theme] %d failures\n\n", fails);
    return fails;
}
