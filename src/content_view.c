#include "content_view.h"
#include "doc_glyphs.h"
#include "window_draw.h"
#include <string.h>

#define GLYPH_X        29
#define GLYPH_Y        10
#define TEXT_R        535
#define NAME_MAX_W    250
#define TITLE_GAP       8
#define LINE_GAP        2
#define SNIPPET_H      20
#define HL_PAD          2
#define FOLDER_MIN     30
#define TAG_R         580
#define TAG_Y          24
#define TAG_H          22
#define TAG_PAD         8
#define TAG_GAP         6
#define TAG_ICON       14
#define STATUS_GAP      8
#define LINE_SHIFT      4    /* the status line leaves up and arrives from below */

#define FONT_FILE    ((GfxFont){ PXF(16), FW_NORMAL })
#define FONT_SNIPPET ((GfxFont){ PXF(13), FW_NORMAL })

/* A color on its way in or out: k = 0 is what is under it, 1 the color itself. */
typedef struct { const LauncherWindow *win; COLORREF under; float k; } Fade;

static int mix(int a, int b, float k) { return (int)((float)a + (float)(b - a) * k + 0.5f); }

static COLORREF lerp(COLORREF a, COLORREF b, float k)
{
    return RGB(mix(GetRValue(a), GetRValue(b), k), mix(GetGValue(a), GetGValue(b), k), mix(GetBValue(a), GetBValue(b), k));
}

static DWORD tone(const Fade *f, COLORREF c)
{
    return ink(f->win, f->k >= 1.0f ? c : lerp(f->under, c, f->k));
}

static DWORD tone_argb(const Fade *f, DWORD argb)
{
    return (DWORD)((float)(argb >> 24) * f->k + 0.5f) << 24 | (argb & 0xFFFFFF);
}

static COLORREF over(COLORREF under, DWORD argb)
{
    return lerp(under, RGB(argb >> 16 & 0xFF, argb >> 8 & 0xFF, argb & 0xFF), (float)(argb >> 24) / 255.0f);
}

static float highlight_radius(const LauncherWindow *win)
{
    return PXF(win->shape->pill_radius < 3.0f ? win->shape->pill_radius : 3.0f);
}

void content_view_build_row(LauncherWindow *win, int doc)
{
    ContentRow *r = &win->content_rows[doc];
    int before = win->config ? win->config->content_preview_before : 24;
    int after = win->config ? win->config->content_preview_after : 120;
    for (;; before /= 2) {
        content_row_build(&win->content->docs[doc], before, after, r);
        int end = 0;
        for (int i = 0; i < r->hl_count; i++) if (r->hl[i].current) end = r->hl[i].start + r->hl[i].len;
        if (before < 2 || gfx_text_width(FONT_SNIPPET, r->preview, end) <= PX(TEXT_R - TEXT_LEFT_MARGIN)) return;
    }
}

static void draw_snippet(const Fade *f, GfxSurface *g, const ContentRow *r, int y, bool selected)
{
    const LauncherWindow *win = f->win;
    const ColorTheme *c = win->color;
    int x = PX(TEXT_LEFT_MARGIN), right = PX(TEXT_R), len = (int)wcslen(r->preview), pad = PX(HL_PAD);
    int ascent, descent;
    gfx_font_metrics(FONT_SNIPPET, &ascent, &descent);
    y += (PX(SNIPPET_H) - ascent - descent) / 2;
    for (int at = 0, h = 0; at < len && x < right; ) {
        bool hit = h < r->hl_count && r->hl[h].start == at;
        int end = hit ? at + r->hl[h].len : h < r->hl_count ? r->hl[h].start : len;
        bool current = hit && r->hl[h].current;
        int w = gfx_text_width(FONT_SNIPPET, r->preview + at, end - at);
        if (current) {
            int box = w + 2 * pad < right - x ? w + 2 * pad : right - x;
            gfx_fill_rrect(g, (float)x, (float)y, (float)box, (float)(ascent + descent), highlight_radius(win), tone_argb(f, c->match_fill));
            x += pad;
        }
        COLORREF color = current ? c->match_text : hit ? (selected ? c->weak_active : c->weak) : selected ? c->snippet_active : c->snippet;
        RECT t = { x, y, x + w < right ? x + w : right, y + ascent + descent };
        gfx_text(g, FONT_SNIPPET, r->preview + at, end - at, t, x + w > right ? GFX_ELLIPSIS : 0,
                 current ? tone_argb(f, argb_from(color, 0xFF)) : tone(f, color));
        if (hit && !current)
            gfx_line(g, (float)x, (float)(y + ascent) + PXF(3), (float)t.right, (float)(y + ascent) + PXF(3),
                     tone_argb(f, c->match_fill), PXF(1.5f));
        x += w + (current ? pad : 0);
        at = end;
        h += hit;
    }
}

static void draw_counter(const Fade *f, GfxSurface *g, const wchar_t *text, int width, int y, int h, bool selected)
{
    const LauncherWindow *win = f->win;
    RECT r = { PX(TEXT_R) - width, y, PX(TEXT_R), y + h };
    gfx_text(g, FONT_TYPE, text, (int)wcslen(text), r, 0, tone(f, selected ? win->color->counter_active : win->color->counter));
}

void content_view_draw_row(const LauncherWindow *win, GfxSurface *g, int row)
{
    const ColorTheme *c = win->color;
    int doc = win->result_targets[row].doc;
    const ContentRow *r = &win->content_rows[doc];
    bool selected = row == win->selected;
    int top = layout_row_top(row, win->dpi);
    float scale = PXF(1);
    gfx_path(g, doc_glyph(doc_format_for_path(r->path), r->path), PXF(GLYPH_X), (float)(top + PX(GLYPH_Y)), scale, 1.2f * scale,
             argb_from(c->doc_glyph, 0xFF));

    int na, nd, sa, sd;
    gfx_font_metrics(FONT_FILE, &na, &nd);
    gfx_font_metrics(FONT_TYPE, &sa, &sd);
    int y = top + (PX(RESULT_HEIGHT) - (na + nd + PX(LINE_GAP) + PX(SNIPPET_H))) / 2;
    int base = y + na, small_y = base - sa, snippet_y = y + na + nd + PX(LINE_GAP);

    /* Browsing to another match: first the old text leaves, then the new one arrives. */
    Fade now = { win, selected ? over(c->prime, c->selection_fill) : c->prime, 1.0f }, before = now;
    bool browsing = doc == win->browse_doc && !motion_done(&win->browse_tween, GetTickCount());
    if (browsing) {
        float t = motion_value(&win->browse_tween, GetTickCount());
        before.k = t < 0.5f ? 1.0f - 2.0f * t : 0.0f;
        now.k = t < 0.5f ? 0.0f : 2.0f * t - 1.0f;
    }
    const ContentRow *shown = now.k > 0.0f ? r : &win->content_prev;
    const Fade *f = now.k > 0.0f ? &now : &before;

    wchar_t counter[32], folder[MAX_PATH];
    content_counter_text(shown, counter, ARRAYSIZE(counter));
    int counter_w = gfx_text_width(FONT_TYPE, counter, (int)wcslen(counter));
    draw_counter(f, g, counter, counter_w, small_y, sa + sd, selected);

    int x = PX(TEXT_LEFT_MARGIN), len = (int)wcslen(r->name), name_w = gfx_text_width(FONT_FILE, r->name, len);
    if (name_w > PX(NAME_MAX_W)) name_w = PX(NAME_MAX_W);
    RECT name = { x, y, x + name_w, y + na + nd };
    gfx_text(g, FONT_FILE, r->name, len, name, GFX_ELLIPSIS, ink(win, selected ? c->name_active : c->name_inactive));
    x += name_w + PX(TITLE_GAP);
    folder_label(FONT_TYPE, r->path, PX(TEXT_R) - counter_w - PX(2 * TITLE_GAP) - x, PX(FOLDER_MIN), folder, MAX_PATH);
    RECT fr = { x, small_y, PX(TEXT_R), small_y + sa + sd };
    gfx_text(g, FONT_TYPE, folder, (int)wcslen(folder), fr, 0, ink(win, selected ? c->folder_active : c->type_label));

    draw_snippet(f, g, shown, snippet_y, selected);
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
    int len = (int)wcslen(text), w = gfx_text_width(FONT_SNIPPET, text, len), y = PX(WINDOW_HEIGHT_BASE) + dpi_hairline(win->dpi);
    RECT r = { x, y + dy, x + w, layout_status_height(win->dpi) + dy };
    gfx_text(g, FONT_SNIPPET, text, len, r, GFX_VCENTER, tone(f, color));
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
