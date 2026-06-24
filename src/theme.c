#include "theme.h"
#include <string.h>

/*
 * One literal per palette, all three together so adding a ColorTheme field
 * visibly leaves a hole in any palette you forget to fill. Glass is the current
 * window.c constants verbatim; Charcoal shares Glass's light-on-dark text and
 * differs only in acrylic_tint; Cream is a light theme (derived values — see
 * the theme design).
 */
static const ColorTheme COLOR_THEMES[COLOR_THEME_COUNT] = {
    [COLOR_THEME_GLASS] = {
        .acrylic_tint   = 0x33000000,
        .placeholder    = RGB(120,120,120),
        .query          = RGB(220,220,220),
        .ghost          = RGB(100,100,100),
        .cursor         = RGB(255,255,255),
        .name_active    = RGB(255,255,255),
        .name_inactive  = RGB(204,204,204),
        .type_label     = RGB(110,110,110),
        .separator      = RGB(55,55,55),
        .pill_text      = RGB(77,77,77),
        .calc_glyph     = RGB(125,165,205),
        /* prime is the OPAQUE solid surface. Translucent Glass never uses it
         * (the blur clears to a hardcoded black, window.c window_bg_color), so
         * this only shows when the Soft shape forces Glass opaque — a deep cool
         * charcoal "dark glass" panel, NOT pure black (which read as a dead
         * slab) and distinct from Charcoal's warm dark. */
        .prime          = RGB(26,28,33),
        .selection_fill = 0x4DFFFFFF,
        .border         = 0x33FFFFFF,
        .pill_border    = 0x4DFFFFFF,
        .opaque         = false,
    },
    [COLOR_THEME_CHARCOAL] = {
        .acrylic_tint   = 0xCC1B1C1D,
        .placeholder    = RGB(120,120,120),
        .query          = RGB(220,220,220),
        .ghost          = RGB(100,100,100),
        .cursor         = RGB(255,255,255),
        .name_active    = RGB(255,255,255),
        .name_inactive  = RGB(204,204,204),
        .type_label     = RGB(110,110,110),
        .separator      = RGB(55,55,55),
        .pill_text      = RGB(77,77,77),
        .calc_glyph     = RGB(125,165,205),
        /* Charcoal renders OPAQUE: prime is the solid window background (the
         * tint's RGB 0x1D1C1B). Acrylic would wash out region rounding and pick
         * up the wallpaper, which looked broken with Soft's 32px corners. */
        .prime          = RGB(29,28,27),
        .selection_fill = 0x4DFFFFFF,
        .border         = 0x33FFFFFF,
        .pill_border    = 0x4DFFFFFF,
        .opaque         = true,
    },
    [COLOR_THEME_CREAM] = {
        .acrylic_tint   = 0xCCE4F6FF,
        .placeholder    = RGB(140,135,125),
        .query          = RGB(30,28,24),
        .ghost          = RGB(150,142,128),
        .cursor         = RGB(0,0,0),
        .name_active    = RGB(20,18,15),
        .name_inactive  = RGB(60,55,48),
        .type_label     = RGB(130,123,110),
        .separator      = RGB(208,198,180),
        .pill_text      = RGB(120,113,100),
        .calc_glyph     = RGB(70,110,150),
        .prime          = RGB(255,246,228),
        .selection_fill = 0x1F000000,
        .border         = 0x26000000,
        .pill_border    = 0x33000000,
        .opaque         = true,
    },
};

static const ShapeTheme SHAPE_THEMES[SHAPE_THEME_COUNT] = {
    [SHAPE_THEME_DEFAULT] = {
        /* DWM rounds every color natively at ~8px (window.c's DWM_ROUND_RADIUS)
         * and the compositor antialiases the corners. No SetWindowRgn: its 1-bit
         * mask would stair-step the opaque themes. Glass always rounded this way;
         * now Charcoal/Cream match it exactly. window_radius is documentary here
         * (effective_corner_radius derives the rendered 8px from DWM). */
        .window_radius = 8, .dwm_pref = THEME_DWMWCP_ROUND, .use_region = false,
        .force_opaque = false,
        .selection_radius = 10.0f, .pill_radius = 4.0f,
    },
    [SHAPE_THEME_SOFT] = {
        /* 32px exceeds DWM's fixed rounding, and SetWindowRgn can't clip the
         * acrylic blur — so Soft forces opaque rendering on every color, where
         * the region clips cleanly to an exact 32px. */
        .window_radius = 32, .dwm_pref = THEME_DWMWCP_DONOTROUND, .use_region = true,
        .force_opaque = true,
        .selection_radius = 31.0f, .pill_radius = 10.0f,
    },
    [SHAPE_THEME_SHARP] = {
        .window_radius = 0, .dwm_pref = THEME_DWMWCP_DONOTROUND, .use_region = false,
        .force_opaque = false,
        .selection_radius = 0.0f, .pill_radius = 0.0f,
    },
};

static const struct { const char *key; const wchar_t *label; }
COLOR_TABLE[COLOR_THEME_COUNT] = {
    [COLOR_THEME_GLASS]    = {"glass",    L"Glass"},
    [COLOR_THEME_CHARCOAL] = {"charcoal", L"Charcoal"},
    [COLOR_THEME_CREAM]    = {"cream",    L"Cream"},
};

static const struct { const char *key; const wchar_t *label; }
SHAPE_TABLE[SHAPE_THEME_COUNT] = {
    [SHAPE_THEME_DEFAULT] = {"default", L"Default"},
    [SHAPE_THEME_SOFT]    = {"soft",    L"Soft"},
    [SHAPE_THEME_SHARP]   = {"sharp",   L"Sharp"},
};

const ColorTheme *theme_color(ColorThemeId id)
{
    if (id < 0 || id >= COLOR_THEME_COUNT) id = COLOR_THEME_GLASS;
    return &COLOR_THEMES[id];
}

const ShapeTheme *theme_shape(ShapeThemeId id)
{
    if (id < 0 || id >= SHAPE_THEME_COUNT) id = SHAPE_THEME_DEFAULT;
    return &SHAPE_THEMES[id];
}

const wchar_t *theme_color_label(ColorThemeId id)
{
    if (id < 0 || id >= COLOR_THEME_COUNT) id = COLOR_THEME_GLASS;
    return COLOR_TABLE[id].label;
}

const wchar_t *theme_shape_label(ShapeThemeId id)
{
    if (id < 0 || id >= SHAPE_THEME_COUNT) id = SHAPE_THEME_DEFAULT;
    return SHAPE_TABLE[id].label;
}

const char *theme_color_key(ColorThemeId id)
{
    if (id < 0 || id >= COLOR_THEME_COUNT) id = COLOR_THEME_GLASS;
    return COLOR_TABLE[id].key;
}

const char *theme_shape_key(ShapeThemeId id)
{
    if (id < 0 || id >= SHAPE_THEME_COUNT) id = SHAPE_THEME_DEFAULT;
    return SHAPE_TABLE[id].key;
}

ColorThemeId theme_color_from_key(const char *key)
{
    for (int i = 0; i < COLOR_THEME_COUNT; i++)
        if (strcmp(key, COLOR_TABLE[i].key) == 0) return (ColorThemeId)i;
    return COLOR_THEME_GLASS;
}

ShapeThemeId theme_shape_from_key(const char *key)
{
    for (int i = 0; i < SHAPE_THEME_COUNT; i++)
        if (strcmp(key, SHAPE_TABLE[i].key) == 0) return (ShapeThemeId)i;
    return SHAPE_THEME_DEFAULT;
}
