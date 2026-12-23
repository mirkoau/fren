#include "content_view.h"
#include "doc_glyphs.h"
#include "window_draw.h"
#include <string.h>

#define TITLE_GAP       8
#define TAG_R         580
#define TAG_Y          24
#define TAG_H          22
#define TAG_PAD         8
#define TAG_GAP         6
#define TAG_ICON       14
#define STATUS_GAP      8
#define LINE_SHIFT      4    /* the status line leaves up and arrives from below */

#define FONT_STATUS ((GfxFont){ PXF(13), FW_NORMAL })

/* A color on its way in or out: k = 0 is what is under it, 1 the color itself. */
typedef struct { const LauncherWindow *win; COLORREF under; float k; } Fade;

static DWORD tone(const Fade *f, COLORREF c)
{
    return ink(f->win, f->k >= 1.0f ? c : color_mix(f->under, c, f->k));
}

static DWORD tone_argb(const Fade *f, DWORD argb)
{
    return (DWORD)((float)(argb >> 24) * f->k + 0.5f) << 24 | (argb & 0xFFFFFF);
}

void content_view_draw_tag(const LauncherWindow *win, GfxSurface *g, int query_right)
{
    static const wchar_t TEXT[] = L"In documents";
    int text_w = gfx_text_width(FONT_TYPE, TEXT, ARRAYSIZE(TEXT) - 1);
    int w = PX(TAG_PAD) * 2 + PX(TAG_ICON) + PX(TAG_GAP) + text_w, x = PX(TAG_R) - w, y = PX(TAG_Y), h = PX(TAG_H);
    if (query_right + PX(TITLE_GAP) > x) return;
    Fade f = { win, win->color->prime, motion_value(&win->tag_tween, GetTickCount()) };
    gfx_fill_rrect(g, (float)x, (float)y, (float)w, (float)h, PXF(win->shape->pill_radius), tone_argb(&f, win->color->tag_bg));
    x += PX(TAG_PAD);
    /* The outline's own box starts 1.4 in. */
    gfx_path(g, DOC_GLYPH_TAG, (float)x + PXF(1.4f), (float)(y + (h - PX(TAG_ICON)) / 2) + PXF(1.4f), PXF(1), 0,
             tone_argb(&f, argb_from(win->color->tag_text, 0xFF)));
    x += PX(TAG_ICON) + PX(TAG_GAP);
    RECT r = { x, y, x + text_w, y + h };
    gfx_text(g, FONT_TYPE, TEXT, ARRAYSIZE(TEXT) - 1, r, GFX_VCENTER, tone(&f, win->color->tag_text));
}

static int draw_status_text(const Fade *f, GfxSurface *g, int x, int dy, const wchar_t *text, COLORREF color)
{
    const LauncherWindow *win = f->win;
    int len = (int)wcslen(text), w = gfx_text_width(FONT_STATUS, text, len), y = PX(WINDOW_HEIGHT_BASE) + dpi_hairline(win->dpi);
    RECT r = { x, y + dy, x + w, layout_status_height(win->dpi) + dy };
    gfx_text(g, FONT_STATUS, text, len, r, GFX_VCENTER, tone(f, color));
    return x + w + PX(STATUS_GAP);
}

static void draw_status(const Fade *f, GfxSurface *g, ContentLine line, int dy)
{
    const LauncherWindow *win = f->win;
    const ColorTheme *c = win->color;
    int x = PX(TEXT_LEFT_MARGIN);
    wchar_t progress[64];
    switch (line) {
    case CONTENT_LINE_OFF: {
        x = draw_status_text(f, g, x, dy, L"Document search is off", c->status_text);
        int w = gfx_text_width(FONT_ENTER, L"Enter", 5) + 2 * PX(5), h = PX(16);
        int y = (PX(WINDOW_HEIGHT_BASE) + dpi_hairline(win->dpi) + layout_status_height(win->dpi) - h) / 2 + dy;
        RECT key = { x, y, x + w, y + h };
        gfx_border(g, (float)x, (float)y, (float)w, (float)h, PXF(win->shape->pill_radius), tone_argb(f, c->pill_border), (float)dpi_hairline(win->dpi));
        gfx_text(g, FONT_ENTER, L"Enter", 5, key, GFX_CENTER | GFX_VCENTER, tone(f, c->status_text));
        draw_status_text(f, g, x + w + PX(STATUS_GAP), dy, L"Settings", c->type_label);
        break;
    }
    case CONTENT_LINE_SHORT:
        draw_status_text(f, g, x, dy, L"Keep typing to search inside documents", c->type_label);
        break;
    case CONTENT_LINE_INDEXING:
        x = draw_status_text(f, g, x, dy, L"No matches yet", c->status_text) - PX(2);
        content_progress_text(win->content_done, win->content_total, progress, ARRAYSIZE(progress));
        draw_status_text(f, g, x, dy, progress, c->type_label);
        if (win->content_total > 0) {
            float full = (float)(PX(WINDOW_WIDTH) - 2 * PX(SEPARATOR_INSET));
            gfx_fill_rect(g, PX(SEPARATOR_INSET), PX(WINDOW_HEIGHT_BASE), (int)(full * motion_value(&win->progress_tween, GetTickCount())),
                          dpi_hairline(win->dpi), tone_argb(f, c->match_fill));
        }
        break;
    case CONTENT_LINE_NONE:
        draw_status_text(f, g, x, dy, L"No matches in documents", c->type_label);
        break;
    }
}

void content_view_draw_status(const LauncherWindow *win, GfxSurface *g)
{
    DWORD now = GetTickCount();
    float t = motion_done(&win->line_tween, now) ? 1.0f : motion_value(&win->line_tween, now);
    bool old = t < 0.5f;
    Fade f = { win, win->color->prime, old ? 1.0f - 2.0f * t : 2.0f * t - 1.0f };
    float away = (1.0f - f.k) * PXF(LINE_SHIFT);
    draw_status(&f, g, old ? win->line_prev : win->content_status, (int)(old ? -away : away));
}
