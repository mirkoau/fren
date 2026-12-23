#ifndef FREN_THEME_H
#define FREN_THEME_H

#include <windows.h>
#include <stdbool.h>

/*
 * theme.{h,c} — the single source of color and corner-radius for the launcher.
 *
 * GOVERNANCE: there is exactly one place to get a paint color — the ColorTheme
 * struct. Paint code in window.c reads win->color->X and has nowhere else to
 * pull a color from. Adding a themed element therefore means ADDING A FIELD to
 * ColorTheme, which forces a concrete value in ALL THREE palette literals in
 * theme.c (they sit together). A field left unset defaults to 0 = black, which
 * is glaringly broken on the light Cream background and on the first manual
 * look — so an omission surfaces immediately instead of shipping. test_theme.c's
 * "every palette populated" check is the automated backstop. Whatever new UI is
 * built later, all three themes must get it at the same time.
 */

/* DWM corner-preference values (DWM_WINDOW_CORNER_PREFERENCE in dwmapi.h),
 * duplicated so this pure-data module needs no dwmapi include. */
#define THEME_DWMWCP_DONOTROUND 1
#define THEME_DWMWCP_ROUND      2

typedef enum {
    COLOR_THEME_GLASS = 0,
    COLOR_THEME_CHARCOAL,
    COLOR_THEME_CREAM,
    COLOR_THEME_COUNT
} ColorThemeId;

typedef enum {
    SHAPE_THEME_DEFAULT = 0,
    SHAPE_THEME_SHARP,
    SHAPE_THEME_COUNT
} ShapeThemeId;

typedef struct {
    DWORD    acrylic_tint;          /* AABBGGRR for ACCENT_POLICY.GradientColor */
    COLORREF placeholder, query, ghost, cursor;
    COLORREF name_active, name_inactive, type_label, separator, pill_text;
    COLORREF calc_glyph, prime;     /* prime = the solid window background when
                                     * opaque, and the Enter pill's fill on every theme */
    DWORD    selection_fill, border, pill_border; /* ARGB (0xAARRGGBB) */
    /* Frequent-results chips (ARGB). chip_bg/chip_bg_hot are translucent fills
     * over the chip surface (acrylic on Glass, opaque base on Charcoal/Cream).
     * chip_name/chip_key_* alphas blend normally. */
    DWORD    chip_bg, chip_bg_hot, chip_border;
    DWORD    chip_name, chip_name_hot, chip_key_border, chip_key_text;
    /* File rows (type_label is their folder) and section headers. *_active is the selected
     * row; folder_active: app rows' type label too. */
    COLORREF file_name, folder_active, counter_active, counter, doc_glyph;
    COLORREF section_label, section_action;
    /* In previews: weak_active are the matches other than the current one, which is
     * match_text on match_fill. */
    COLORREF weak_active, match_text, tag_text, status_text;
    DWORD    selection_fill_file, match_fill, tag_bg, scroll_thumb;      /* ARGB; tag_bg: file icons too */
    /* Document preview, for the kinds that aren't drawn on paper (PaperTheme). */
    COLORREF pv_heading, pv_body, pv_muted, pv_line_no;
    COLORREF code[7];               /* plain, keyword, string, comment, number, function, name */
    DWORD    pv_grid, pv_gutter, pv_dim, pv_chip, pv_wash;               /* ARGB */
    bool     opaque;                /* render solid (no acrylic), with ClearType text.
                                     * Translucent themes draw text as light "ink" (see
                                     * gfx.h), so dark-on-light Cream must be opaque. Glass is the only
                                     * translucent theme; Charcoal/Cream are opaque. */
} ColorTheme;

typedef struct {
    int   dwm_pref;                 /* THEME_DWMWCP_*: how DWM rounds the corners — ROUND
                                     * (~8px) for Default, DONOTROUND (square) for Sharp.
                                     * DWM antialiases the corners on every color. */
    float selection_radius;
    float pill_radius;
} ShapeTheme;

/* Previews that look like paper do so on every color theme. rule is 0 where unused. */
typedef enum { PAPER_WORD, PAPER_BOOK, PAPER_PDF, PAPER_SLIDE, PAPER_COUNT } PaperId;
typedef struct { COLORREF bg, text, heading, muted, rule, weak; } PaperTheme;

const PaperTheme *theme_paper(PaperId id);
const ColorTheme *theme_color(ColorThemeId id);
const ShapeTheme *theme_shape(ShapeThemeId id);

const wchar_t *theme_color_label(ColorThemeId id);
const wchar_t *theme_shape_label(ShapeThemeId id);
const char    *theme_color_key(ColorThemeId id);
const char    *theme_shape_key(ShapeThemeId id);
ColorThemeId   theme_color_from_key(const char *key);
ShapeThemeId   theme_shape_from_key(const char *key);

#endif /* FREN_THEME_H */
