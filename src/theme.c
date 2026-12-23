#include "theme.h"
#include <string.h>

#define HEX(v) RGB((v) >> 16 & 0xFF, (v) >> 8 & 0xFF, (v) & 0xFF)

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
        /* Glass is translucent under every shape, so prime (the opaque surface)
         * is never used for the window background; it only primes the Enter pill,
         * which sits on the dark acrylic — hence black, matching pre-theming. */
        .prime          = RGB(0,0,0),
        .selection_fill = 0x4DFFFFFF,
        .border         = 0x33FFFFFF,
        .pill_border    = 0x4DFFFFFF,
        .chip_bg        = 0x33000000,
        .chip_bg_hot    = 0x5C8E8E8E,
        .chip_border    = 0x33FFFFFF,
        .chip_name      = 0xCCFFFFFF,
        .chip_name_hot  = 0xFFFFFFFF,
        .chip_key_border= 0x4DFFFFFF,
        .chip_key_text  = 0x4DFFFFFF,
        .folder_active  = HEX(0x9A9A9A),
        .counter_active = HEX(0xBDBDBD), .counter = HEX(0x6E6E6E),
        .file_name      = HEX(0xE6E6E6), .section_label = HEX(0x8A8A8A), .section_action = HEX(0xBDBDBD),
        .selection_fill_file = 0x33FFFFFF,
        .weak_active    = HEX(0xF5D58F),
        .match_text     = HEX(0x1A1408), .match_fill = 0xFFF2B84B,
        .tag_text       = HEX(0xA0A0A0), .tag_bg     = 0x14FFFFFF,
        .doc_glyph      = HEX(0xA0A0A0),
        .status_text    = HEX(0x8C8C8C),
        .scroll_thumb   = 0x40FFFFFF,
        .pv_heading     = HEX(0xFFFFFF), .pv_body    = HEX(0xCFCFCF),
        .pv_muted       = HEX(0x8C8C8C), .pv_line_no = HEX(0x5A5A5A),
        .code           = { HEX(0xD4D4D4), HEX(0xC586C0), HEX(0xCE9178), HEX(0x6A9955),
                            HEX(0xB5CEA8), HEX(0xDCDCAA), HEX(0x9CDCFE) },
        .pv_grid        = 0x14FFFFFF, .pv_gutter = 0x0AFFFFFF, .pv_dim = 0x4D000000,
        .pv_chip        = 0x14FFFFFF, .pv_wash   = 0x1FF2B84B,
        .opaque         = false,
    },
    [COLOR_THEME_CHARCOAL] = {
        .acrylic_tint   = 0xCC1B1C1D,
        .placeholder    = RGB(140,140,140),
        .query          = RGB(220,220,220),
        .ghost          = RGB(100,100,100),
        .cursor         = RGB(255,255,255),
        .name_active    = RGB(255,255,255),
        .name_inactive  = RGB(204,204,204),
        .type_label     = RGB(140,140,140),
        .separator      = RGB(55,55,55),
        .pill_text      = RGB(140,140,140),
        .calc_glyph     = RGB(125,165,205),
        /* Charcoal renders OPAQUE: prime is the solid window background (the
         * tint's RGB 0x1D1C1B). It's a flat dark theme — acrylic would pick up
         * the wallpaper instead of staying a uniform charcoal surface. */
        .prime          = RGB(29,28,27),
        .selection_fill = 0x33FFFFFF,
        .border         = 0x33FFFFFF,
        .pill_border    = 0x4DFFFFFF,
        .chip_bg        = 0xCC1D1C1B,
        .chip_bg_hot    = 0xD6524D4A,
        .chip_border    = 0x33FFFFFF,
        .chip_name      = 0xCCFFFFFF,
        .chip_name_hot  = 0xFFFFFFFF,
        .chip_key_border= 0x4DFFFFFF,
        .chip_key_text  = 0x80FFFFFF,
        .folder_active  = HEX(0xBDBDBD),
        .counter_active = HEX(0xDCDCDC), .counter = HEX(0x8C8C8C),
        .file_name      = HEX(0xE6E6E6), .section_label = HEX(0x9A9A9A), .section_action = HEX(0xBDBDBD),
        .selection_fill_file = 0x26FFFFFF,
        .weak_active    = HEX(0xF5D58F),
        .match_text     = HEX(0x1A1408), .match_fill = 0xFFF2B84B,
        .tag_text       = HEX(0xA0A0A0), .tag_bg     = 0x14FFFFFF,
        .doc_glyph      = HEX(0xA0A0A0),
        .status_text    = HEX(0x8C8C8C),
        .scroll_thumb   = 0x40FFFFFF,
        .pv_heading     = HEX(0xFFFFFF), .pv_body    = HEX(0xCFCFCF),
        .pv_muted       = HEX(0x8C8C8C), .pv_line_no = HEX(0x5A5A5A),
        .code           = { HEX(0xD4D4D4), HEX(0xC586C0), HEX(0xCE9178), HEX(0x6A9955),
                            HEX(0xB5CEA8), HEX(0xDCDCAA), HEX(0x9CDCFE) },
        .pv_grid        = 0x14FFFFFF, .pv_gutter = 0x0AFFFFFF, .pv_dim = 0x4D000000,
        .pv_chip        = 0x14FFFFFF, .pv_wash   = 0x1FF2B84B,
        .opaque         = true,
    },
    [COLOR_THEME_CREAM] = {
        .acrylic_tint   = 0xCCE4F6FF,
        .placeholder    = RGB(117,110,97),
        .query          = RGB(30,28,24),
        .ghost          = RGB(150,142,128),
        .cursor         = RGB(0,0,0),
        .name_active    = RGB(20,18,15),
        .name_inactive  = RGB(60,55,48),
        .type_label     = RGB(117,110,97),
        .separator      = RGB(208,198,180),
        .pill_text      = RGB(117,110,97),
        .calc_glyph     = RGB(70,110,150),
        .prime          = RGB(255,246,228),
        .selection_fill = 0x1F000000,
        .border         = 0x26000000,
        .pill_border    = 0x33000000,
        .chip_bg        = 0xCCFFF6E4,
        .chip_bg_hot    = 0xE0B7AFA2,
        .chip_border    = 0x33FFFFFF,
        .chip_name      = 0xCC000000,
        .chip_name_hot  = 0xFF000000,
        .chip_key_border= 0x4D000000,
        .chip_key_text  = 0x99000000,
        .folder_active  = HEX(0x5F594D),
        .counter_active = HEX(0x3C3730), .counter = HEX(0x756E61),
        .file_name      = HEX(0x3C3730), .section_label = HEX(0x756E61), .section_action = HEX(0x4A443A),
        .selection_fill_file = 0x17000000,
        .weak_active    = HEX(0x7A4E00),
        .match_text     = HEX(0x1A1408), .match_fill = 0xFFF2B84B,
        .tag_text       = HEX(0x6B6457), .tag_bg     = 0x14000000,
        .doc_glyph      = HEX(0x827B6E),
        .status_text    = HEX(0x6B6457),
        .scroll_thumb   = 0x4D000000,
        .pv_heading     = HEX(0x14120F), .pv_body    = HEX(0x3C3730),
        .pv_muted       = HEX(0x756E61), .pv_line_no = HEX(0xA39B8A),
        .code           = { HEX(0x2B2B2B), HEX(0xAF00DB), HEX(0xA31515), HEX(0x008000),
                            HEX(0x098658), HEX(0x795E26), HEX(0x001080) },
        .pv_grid        = 0x14000000, .pv_gutter = 0x0A000000, .pv_dim = 0x0A000000,
        .pv_chip        = 0x14000000, .pv_wash   = 0x33F2B84B,
        .opaque         = true,
    },
};

static const PaperTheme PAPER_THEMES[PAPER_COUNT] = {
    /*              bg             text           heading        muted          rule           weak */
    [PAPER_WORD]  = { HEX(0xF4F2ED), HEX(0x2B2B2B), HEX(0x1E3A66), 0,             0,             HEX(0x7A4E00) },
    [PAPER_BOOK]  = { HEX(0xF3EAD7), HEX(0x3A2F22), HEX(0x2E2418), HEX(0x8A7458), HEX(0xC9B48F), HEX(0x8A5200) },
    [PAPER_PDF]   = { HEX(0xFFFFFF), HEX(0x1F1F1F), HEX(0x1F1F1F), 0,             0,             HEX(0x7A4E00) },
    [PAPER_SLIDE] = { HEX(0xFFFFFF), HEX(0x3A3A3A), HEX(0x1F1F1F), 0,             HEX(0xC43E1C), HEX(0x9A5B00) },
};

static const ShapeTheme SHAPE_THEMES[SHAPE_THEME_COUNT] = {
    [SHAPE_THEME_DEFAULT] = {
        /* DWM rounds every color natively at ~8px
         * and the compositor antialiases the corners, so Glass/Charcoal/Cream all
         * get identical smooth corners — no SetWindowRgn, whose 1-bit mask would
         * stair-step the opaque themes. */
        .dwm_pref = THEME_DWMWCP_ROUND,
        .selection_radius = 10.0f, .pill_radius = 4.0f,
    },
    [SHAPE_THEME_SHARP] = {
        .dwm_pref = THEME_DWMWCP_DONOTROUND,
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
    [SHAPE_THEME_SHARP]   = {"sharp",   L"Sharp"},
};

const PaperTheme *theme_paper(PaperId id)
{
    if (id < 0 || id >= PAPER_COUNT) id = PAPER_WORD;
    return &PAPER_THEMES[id];
}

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
