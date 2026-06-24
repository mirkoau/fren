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
    /* prime is the OPAQUE surface (shown only when Soft forces Glass opaque).
     * It must NOT be pure black — that rendered as a dead slab. Translucent
     * Glass appearance is unaffected: its blur clears to a hardcoded black. */
    ASSERT(g->prime          != RGB(0,0,0),       "glass prime not pure black");
    ASSERT(g->prime          == RGB(26,28,33),    "glass prime");
    ASSERT(g->opaque         == false,            "glass translucent");

    const ShapeTheme *d = theme_shape(SHAPE_THEME_DEFAULT);
    ASSERT(d->selection_radius == 10.0f, "default selection_radius");
    ASSERT(d->pill_radius      == 4.0f,  "default pill_radius");
    /* Default rounds via DWM (no region) on every color, so Charcoal/Cream get
     * the same antialiased ~8px as Glass. window_radius documents that 8px. */
    ASSERT(d->use_region       == false, "default does not use region");
    ASSERT(d->window_radius    == 8,     "default window_radius");
    ASSERT(d->force_opaque     == false, "default does not force opaque");

    const ShapeTheme *soft = theme_shape(SHAPE_THEME_SOFT);
    ASSERT(soft->use_region   == true, "soft uses region");
    ASSERT(soft->force_opaque == true, "soft forces opaque");

    /* Cream and Charcoal render opaque; Glass keeps its acrylic. */
    ASSERT(theme_color(COLOR_THEME_CREAM)->opaque    == true,  "cream opaque");
    ASSERT(theme_color(COLOR_THEME_CHARCOAL)->opaque == true,  "charcoal opaque");
    ASSERT(theme_color(COLOR_THEME_GLASS)->opaque    == false, "glass translucent");
    return fails;
}

int test_theme_run(void)
{
    int fails = 0;
    printf("[theme]\n");
    fails += test_color_lookup();
    fails += test_shape_lookup();
    fails += test_glass_parity();
    printf("[theme] %d failures\n\n", fails);
    return fails;
}
