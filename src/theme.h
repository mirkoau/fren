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
    SHAPE_THEME_SOFT,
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
    bool     opaque;                /* render solid (no acrylic). Acrylic blur washes
                                     * out GDI text and ignores SetWindowRgn, so opaque
                                     * is required for dark text (Cream) and for exact
                                     * region rounding. Glass is the only translucent one. */
} ColorTheme;

typedef struct {
    int   window_radius;            /* px; 0 = square */
    int   dwm_pref;                 /* THEME_DWMWCP_*: how DWM rounds when NOT region-clipped
                                     * (Default/Sharp). Region shapes force DONOTROUND. */
    bool  use_region;               /* clip via SetWindowRgn (Soft only — its 32px radius is
                                     * beyond DWM's reach; 1-bit edge). Applied on every color:
                                     * it clips painted content even on acrylic Glass (the blur
                                     * stays square but Glass's 20% tint hides that). Default/
                                     * Sharp use DWM rounding instead (antialiased). */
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
