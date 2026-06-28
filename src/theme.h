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
    COLORREF calc_glyph, prime;     /* prime = opaque base for ClearType priming AND
                                     * the solid window background when opaque */
    DWORD    selection_fill, border, pill_border; /* ARGB (0xAARRGGBB) for GDI+ */
    /* Frequent-results chips (ARGB). chip_bg/chip_bg_hot are translucent fills
     * over the chip surface (acrylic on Glass, opaque base on Charcoal/Cream).
     * chip_name/chip_key_* alphas are honored via per-pixel alpha text in
     * window.c (GDI SetTextColor would otherwise drop the alpha). */
    DWORD    chip_bg, chip_bg_hot, chip_border;
    DWORD    chip_name, chip_name_hot, chip_key_border, chip_key_text;
    bool     opaque;                /* render solid (no acrylic). The acrylic blur washes
                                     * out dark GDI text, so opaque is required for the
                                     * dark-on-light Cream theme. Glass is the only
                                     * translucent theme; Charcoal/Cream are opaque. */
} ColorTheme;

typedef struct {
    int   dwm_pref;                 /* THEME_DWMWCP_*: how DWM rounds the corners — ROUND
                                     * (~8px) for Default, DONOTROUND (square) for Sharp.
                                     * DWM antialiases the corners on every color. */
    float selection_radius;
    float pill_radius;
} ShapeTheme;

const ColorTheme *theme_color(ColorThemeId id);
const ShapeTheme *theme_shape(ShapeThemeId id);

const wchar_t *theme_color_label(ColorThemeId id);
const wchar_t *theme_shape_label(ShapeThemeId id);
const char    *theme_color_key(ColorThemeId id);
const char    *theme_shape_key(ShapeThemeId id);
ColorThemeId   theme_color_from_key(const char *key);
ShapeThemeId   theme_shape_from_key(const char *key);

#endif /* FREN_THEME_H */
