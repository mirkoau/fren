#ifndef FREN_GFX_H
#define FREN_GFX_H

#include <windows.h>
#include <stdbool.h>

/*
 * gfx — the only drawing code in fren: Direct2D/DirectWrite behind a plain C API
 * (dwrite.h is C++ only, so the implementation is gfx.cpp).
 *
 * One lazily created D3D11 device (WARP when there is no usable GPU) is shared by every
 * window. A window's GfxSurface is a premultiplied-alpha swap chain shown through
 * DirectComposition, so its transparent pixels show the acrylic behind the window.
 * Nothing draws unless a window paints. UI thread only.
 *
 * Coordinates are device px; callers do their own DPI scaling (dpi.h).
 *
 * Colors are straight ARGB (0xAARRGGBB). Alpha 0 is special for text and gfx_fill_rect:
 * the color replaces what is under it but leaves the pixel transparent, so the backdrop
 * shines through *added* to it ("ink"). That is what GDI text always did on acrylic, and
 * the theme colors are tuned for it. It only makes sense on translucent surfaces.
 */
#ifdef __cplusplus
extern "C" {
#endif

typedef struct GfxSurface GfxSurface;

/* GFX_UI: the launcher and settings, natural letter spacing. The others have whole px
 * advances and no kerning, so the document preview can add up single characters. */
typedef enum { GFX_UI, GFX_SEGOE, GFX_MONO, GFX_GEORGIA, GFX_PALATINO, GFX_TIMES } GfxFamily;

typedef struct {
    float px;       /* em size */
    int   weight;   /* FW_* */
    GfxFamily family;
    bool  italic;
} GfxFont;          /* with system fallback */

/* hwnd needs WS_EX_NOREDIRECTIONBITMAP. NULL creates an offscreen surface. */
GfxSurface *gfx_surface_create(HWND hwnd);
void        gfx_surface_destroy(GfxSurface *s);

/* Starts a w x h frame cleared to `bg`; an alpha of 255 makes the surface opaque, which
 * also turns on ClearType. The surface may be larger than the window (it is clipped).
 * False = no device right now; draw nothing and don't call gfx_end. */
bool gfx_begin(GfxSurface *s, int w, int h, DWORD bg);
/* Presents. False = the device was lost: everything was torn down and every surface's
 * window invalidated; begin again to draw on a new device. */
bool gfx_end(GfxSurface *s);

/* Creates the device ahead of the first paint. */
void gfx_prewarm(void);
/* Releases memory that can be rebuilt; for when all windows are hidden. */
void gfx_trim(void);
void gfx_shutdown(void);

void gfx_fill_rect(GfxSurface *s, int x, int y, int w, int h, DWORD argb);
void gfx_fill_rrect(GfxSurface *s, float x, float y, float w, float h, float r, DWORD argb);
/* Stroke `pen` px wide just inside the rect. */
void gfx_border(GfxSurface *s, float x, float y, float w, float h, float r,
                DWORD argb, float pen);
void gfx_line(GfxSurface *s, float x0, float y0, float x1, float y1, DWORD argb, float pen);

/* An outline in SVG notation, only M L C Z in absolute coordinates, scaled and moved to x, y.
 * Stroked `pen` px wide with round ends, or filled when pen is 0. */
void gfx_path(GfxSurface *s, const char *svg_d, float x, float y, float scale, float pen, DWORD argb);

void gfx_push_clip(GfxSurface *s, RECT r);
void gfx_pop_clip(GfxSurface *s);
/* What is drawn until the pop fades in as a whole. */
void gfx_push_opacity(GfxSurface *s, RECT r, float alpha);
void gfx_pop_opacity(GfxSurface *s);

/* Text goes to the top left of the rect and is clipped to it. */
#define GFX_CENTER    1
#define GFX_VCENTER   2
#define GFX_WRAP      4
#define GFX_ELLIPSIS  8
#define GFX_FADE     16   /* fade out over the right 40 % of the rect */
void gfx_text(GfxSurface *s, GfxFont f, const wchar_t *text, int len, RECT r,
              int flags, DWORD argb);
int  gfx_text_width(GfxFont f, const wchar_t *text, int len);
/* Whole px above and below the baseline; their sum is the line height. */
void gfx_font_metrics(GfxFont f, int *ascent, int *descent);

/* `icon` stays the caller's; its bitmap is cached, so call gfx_icon_forget before
 * destroying it. */
void gfx_icon(GfxSurface *s, HICON icon, int x, int y, int size, float alpha);
void gfx_icon_forget(HICON icon);

/* PNG in memory that outlives the module (a resource), decoded at base x base px and
 * drawn at size x size. The latest (data, base) is cached. */
void gfx_png(GfxSurface *s, const void *data, DWORD len, int base,
             int x, int y, int size, float alpha);

#ifdef FREN_TESTS
bool gfx_read_pixels(GfxSurface *s, DWORD *out);   /* offscreen surfaces: w*h premultiplied BGRA */
void gfx_test_lose_device(void);                   /* the next gfx_end reports a lost device */
const wchar_t *gfx_test_adapter(void);
void gfx_test_force_warp(bool on);
#endif

#ifdef __cplusplus
}
#endif
#endif /* FREN_GFX_H */
