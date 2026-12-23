#include "list_view.h"
#include "doc_glyphs.h"
#include "icon_loader.h"
#include "window_draw.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define FONT_FILE     ((GfxFont){ PXF(15), FW_NORMAL })
#define FONT_LOCATION ((GfxFont){ PXF(13), FW_NORMAL })

#define ROW_ICON_X         15
#define ROW_ICON_SIZE      48
#define TYPE_LABEL_GAP     10    /* between a name and its type or folder */

#define FILE_ICON_X        18
#define FILE_ICON_SIZE     32
#define FILE_ICON_RADIUS    7.0f
#define FILE_GLYPH_SIZE    20
#define FILE_TEXT_X        62
#define FILE_RIGHT        582    /* what a row says about the match ends here... */
#define FILE_PILL_ROOM     52    /* ...or left of the Enter pill */
#define FILE_LOCATION_MIN  30    /* no folder when there is less room than this */

#define HEAD_X             18
#define HEAD_RIGHT        582
#define HEAD_DETAIL_GAP     8
#define CHEVRON            14
#define CHEVRON_GAP         4
#define CHEVRON_SHIFT       2.0f /* on hover, the way it points */
#define TEXT_SHIFT          4.0f /* old text leaves up, new text arrives from below */

#define PILL_PAD           10
#define PILL_HEIGHT        21
#define THUMB_RIGHT       590
#define THUMB_WIDTH         3.0f
#define THUMB_INSET         2

static float mixf(float a, float b, float t) { return a + (b - a) * t; }

/* ---- moments ------------------------------------------------------------ */

static float view_progress(const LauncherWindow *win, DWORD now)
{
    return motion_done(&win->view_tween, now) ? 1.0f : motion_value(&win->view_tween, now);
}

void list_view_rest(const LauncherWindow *win, SectionBox out[SECTION_COUNT])
{
    memcpy(out, win->list.box, sizeof(win->list.box));
    if (win->list.scrolls != SECTION_NONE) out[win->list.scrolls].scroll = win->scroll_tween.to;
}

void list_view_boxes(const LauncherWindow *win, DWORD now, SectionBox out[SECTION_COUNT])
{
    float t = view_progress(win, now);
    list_view_rest(win, out);
    if (win->list.scrolls != SECTION_NONE)
        out[win->list.scrolls].scroll = floorf(motion_value(&win->scroll_tween, now) + 0.5f);
    for (int s = 0; t < 1.0f && s < SECTION_COUNT; s++) out[s] = list_box_mix(&win->view_from[s], &out[s], t);
}

static Highlight highlight_in(const LauncherWindow *win, const SectionBox box[SECTION_COUNT], DWORD now)
{
    ListSection s = list_section(&win->list, win->selected);
    float k = motion_value(&win->select_tween, now);
    return (Highlight){ (float)list_row_top(&win->list, box, win->selected, win->dpi) + win->select_from.y * k,
                        (float)list_row_h(s, win->dpi) + win->select_from.h * k,
                        (s == SECTION_FILES ? 1.0f : 0.0f) + win->select_from.file * k };
}

Highlight list_view_highlight(const LauncherWindow *win, DWORD now)
{
    SectionBox box[SECTION_COUNT];
    list_view_boxes(win, now, box);
    return highlight_in(win, box, now);
}

static void head_text(const LauncherWindow *win, ListSection s, HeadLook *h)
{
    static const wchar_t *NAMES[] = { L"apps", L"files" };
    int n = win->list.count[s];
    const wchar_t *more = win->capped[s] ? L"+" : L"";
    h->detail[0] = h->action[0] = L'\0';
    switch (win->list.head[s]) {
    case HEAD_PLAIN:
        if (win->list.scrolls == s) swprintf_s(h->detail, HEAD_TEXT_CAP, L" \x00B7 %d%ls", n, more);
        break;
    case HEAD_MORE:
        swprintf_s(h->action, HEAD_TEXT_CAP, L"Show %d%ls more", n - win->list.reach[s], more);
        break;
    case HEAD_OPEN:
        swprintf_s(h->detail, HEAD_TEXT_CAP, L" \x00B7 %d%ls", n, more);
        wcscpy_s(h->action, HEAD_TEXT_CAP, L"Show less");
        break;
    case HEAD_CLOSED:
        swprintf_s(h->detail, HEAD_TEXT_CAP, n == 1 && !*more ? L"%d%ls result" : L"%d%ls results", n, more);
        swprintf_s(h->action, HEAD_TEXT_CAP, L"Show all %ls", NAMES[s]);
        break;
    default: break;
    }
}

static HeadLook head_rest(const LauncherWindow *win, ListSection s, DWORD now)
{
    HeadKind kind = win->list.head[s];
    HeadLook h = { .kind = kind };
    head_text(win, s, &h);
    h.alpha = kind != HEAD_NONE ? 1.0f : 0.0f;
    h.up = kind == HEAD_OPEN ? 1.0f : 0.0f;
    /* An open section only offers to close while the mouse is on its header. */
    h.offer = kind == HEAD_OPEN ? motion_value(&win->head_hover[s], now) : kind > HEAD_PLAIN ? 1.0f : 0.0f;
    return h;
}

void list_view_heads(const LauncherWindow *win, DWORD now, HeadLook out[SECTION_COUNT])
{
    float t = view_progress(win, now), swap = motion_progress(win->view_tween.start, win->view_tween.dur, now);
    for (int s = 0; s < SECTION_COUNT; s++) {
        HeadLook to = head_rest(win, (ListSection)s, now);
        const HeadLook *from = &win->head_from[s];
        out[s] = swap < 0.5f ? *from : to;
        out[s].alpha = mixf(from->alpha, to.alpha, t);
        out[s].up = mixf(from->up, to.up, t);
        out[s].offer = mixf(from->offer, to.offer, t);
    }
}

/* ---- headers ------------------------------------------------------------ */

static void head_label(const LauncherWindow *win, GfxSurface *g, const wchar_t *text, int x, int y, COLORREF c, float k)
{
    if (k <= 0.0f || !text[0]) return;
    int len = (int)wcslen(text);
    RECT r = { x, y + PX(2), x + gfx_text_width(FONT_TYPE, text, len) + 1, y + PX(LIST_HEAD_H) };
    gfx_text(g, FONT_TYPE, text, len, r, GFX_VCENTER, ink(win, k >= 1.0f ? c : color_mix(win->color->prime, c, k)));
}

/* The parts of a header that differ between its kinds. */
static void head_parts(const LauncherWindow *win, GfxSurface *g, const HeadLook *h, int x, int y, float hover, float k)
{
    const ColorTheme *c = win->color;
    bool closed = h->kind == HEAD_CLOSED;
    head_label(win, g, h->detail, closed ? x + PX(HEAD_DETAIL_GAP) : x, y, closed ? c->counter : c->section_label, k);
    int right = PX(HEAD_RIGHT - CHEVRON - CHEVRON_GAP) - gfx_text_width(FONT_TYPE, h->action, (int)wcslen(h->action));
    COLORREF rest = closed ? c->section_action : c->section_label, hot = closed ? c->name_active : c->section_action;
    head_label(win, g, h->action, right, y, color_mix(rest, hot, hover), k * h->offer);
}

static void draw_head(const LauncherWindow *win, GfxSurface *g, ListSection s, float head_y, DWORD now)
{
    HeadLook look[SECTION_COUNT], to = head_rest(win, s, now);
    const HeadLook *from = &win->head_from[s];
    list_view_heads(win, now, look);
    float alpha = look[s].alpha, offer = look[s].offer, hover = motion_value(&win->head_hover[s], now);
    if (alpha <= 0.0f) return;

    int y = (int)head_y, h = PX(LIST_HEAD_H);
    const wchar_t *name = s == SECTION_APPS ? L"Apps" : L"Files";
    int x = PX(HEAD_X), after = x + gfx_text_width(FONT_TYPE, name, (int)wcslen(name));
    if (alpha < 1.0f) gfx_push_opacity(g, (RECT){ 0, y, PX(WINDOW_WIDTH), y + h }, alpha);
    head_label(win, g, name, x, y, win->color->section_label, 1.0f);

    float swap = motion_progress(win->view_tween.start, win->view_tween.dur, now);
    if (from->kind == to.kind || from->kind == HEAD_NONE || to.kind == HEAD_NONE) {
        head_parts(win, g, to.kind == HEAD_NONE ? from : &to, after, y, hover, 1.0f);
    } else {
        /* Half the time each: the old words leave, then the new ones arrive. */
        float k = swap < 0.5f ? 1.0f - 2.0f * swap : 2.0f * swap - 1.0f;
        int away = (int)((1.0f - k) * PXF(TEXT_SHIFT) + 0.5f);
        head_parts(win, g, swap < 0.5f ? from : &to, after, swap < 0.5f ? y - away : y + away, hover, k);
    }

    if (offer > 0.0f) {
        const ColorTheme *c = win->color;
        bool closed = look[s].kind == HEAD_CLOSED;
        COLORREF color = color_mix(closed ? c->section_action : c->section_label, closed ? c->name_active : c->section_action, hover);
        /* Turns over through flat, as in the accordion recipe. */
        float point = 1.0f - 2.0f * look[s].up, bend = 1.46f * point;
        char d[80];
        snprintf(d, sizeof(d), "M4.08 %.3fL7 %.3fL9.92 %.3f", 7.0f - bend, 7.0f + bend, 7.0f - bend);
        gfx_path(g, d, (float)PX(HEAD_RIGHT - CHEVRON), (float)(y + (h - PX(CHEVRON)) / 2) + PXF(CHEVRON_SHIFT) * hover * point,
                 PXF(1), PXF(1.2f), argb_from(color, (DWORD)(255.0f * offer + 0.5f)));
    }
    if (alpha < 1.0f) gfx_pop_opacity(g);
}

/* ---- rows --------------------------------------------------------------- */

const wchar_t *list_view_icon_key(const LauncherWindow *win, int row)
{
    const ResultTarget *t = &win->result_targets[row];
    int index = win->results[row].index;
    /* Found by name: the file's own icon. Found only by its text: our glyph for the format. */
    if (list_section(&win->list, row) == SECTION_FILES)
        return index == CONTENT_SENTINEL && !t->named && doc_format_for_path(t->path) != DOC_NONE ? NULL : t->path;
    return index == CALC_SENTINEL || index == SETTINGS_SENTINEL ? NULL : t->icon_src[0] ? t->icon_src : t->path;
}

/* NULL while the loader thread fetches it: the row shows without until then. */
static HICON row_icon(LauncherWindow *win, int row)
{
    const wchar_t *key = list_view_icon_key(win, row);
    HICON icon = NULL;
    if (key && !icon_cache_lookup(&win->icon_cache, key, &icon)) {
        icon_loader_request(key, PX(ROW_ICON_SIZE));
        icon = NULL;
    }
    return icon;
}

/* `on`: how much of the highlight is on the row, 0..1. */
static void draw_app_row(LauncherWindow *win, GfxSurface *g, int i, int y, float on)
{
    const ColorTheme *c = win->color;
    int index = win->results[i].index, w = PX(WINDOW_WIDTH), h = PX(APP_ROW_H);
    const wchar_t *name = index == CALC_SENTINEL ? win->calc_text : index == SETTINGS_SENTINEL ? L"fren Settings"
                        : win->result_targets[i].name;
    const wchar_t *type = index == CALC_SENTINEL ? L"Copy answer" : index == SETTINGS_SENTINEL ? L"Built-in" : L"Application";
    int size = PX(ROW_ICON_SIZE), icon_x = PX(ROW_ICON_X), icon_y = y + (h - size) / 2;
    HICON icon = row_icon(win, i);
    if (icon) {
        gfx_icon(g, icon, icon_x, icon_y, size, 1.0f);
    } else if (index == CALC_SENTINEL) {
        RECT r = { icon_x, icon_y, icon_x + size, icon_y + size };
        gfx_text(g, FONT_NAME_BOLD, L"=", 1, r, GFX_CENTER | GFX_VCENTER, ink(win, c->calc_glyph));
    }

    /* The highlight only changes colors; the weight stays, so nothing shifts. */
    int len = (int)wcslen(name), x = PX(TEXT_LEFT_MARGIN), ascent, descent;
    gfx_font_metrics(FONT_NAME, &ascent, &descent);
    int top = y + h / 2 - ascent / 2 - descent / 2, baseline = top + ascent;
    RECT name_r = { x, top, w - PX(10), top + ascent + descent };
    gfx_text(g, FONT_NAME, name, len, name_r, 0, ink(win, color_mix(c->name_inactive, c->name_active, on)));

    int type_x = x + gfx_text_width(FONT_NAME, name, len) + PX(TYPE_LABEL_GAP);
    gfx_font_metrics(FONT_TYPE, &ascent, &descent);
    RECT type_r = { type_x, baseline - ascent, w - PX(10), baseline + descent };
    gfx_text(g, FONT_TYPE, type, (int)wcslen(type), type_r, 0, ink(win, color_mix(c->type_label, c->folder_active, on)));
}

/* What the row was found by. */
static void file_note(const LauncherWindow *win, int i, wchar_t out[32])
{
    out[0] = L'\0';
    if (win->results[i].index == CONTENT_SENTINEL)
        content_counter_text(&win->content->docs[win->result_targets[i].doc], out, 32);
    else if (win->config && win->config->content_search && win->config->content_mixed)
        wcscpy_s(out, 32, L"File name");
}

static void draw_file_row(LauncherWindow *win, GfxSurface *g, int i, int y, float on, DWORD now)
{
    static wchar_t profile[MAX_PATH];
    const ColorTheme *c = win->color;
    const ResultTarget *t = &win->result_targets[i];
    int h = PX(FILE_ROW_H), box = PX(FILE_ICON_SIZE), bx = PX(FILE_ICON_X), by = y + (h - box) / 2;
    int glyph = PX(FILE_GLYPH_SIZE), gx = bx + (box - glyph) / 2, gy = by + (box - glyph) / 2;
    if (!profile[0]) GetEnvironmentVariableW(L"USERPROFILE", profile, MAX_PATH);

    gfx_fill_rrect(g, (float)bx, (float)by, (float)box, (float)box, win->shape->selection_radius > 0.0f ? PXF(FILE_ICON_RADIUS) : 0.0f, c->tag_bg);
    if (!list_view_icon_key(win, i)) {
        gfx_path(g, doc_glyph(doc_format_for_path(t->path), t->path), (float)gx, (float)gy, PXF(1), PXF(1.2f), argb_from(c->doc_glyph, 0xFF));
    } else {
        HICON icon = row_icon(win, i);
        if (icon) gfx_icon(g, icon, gx, gy, glyph, 1.0f);
    }

    wchar_t note[32], where[MAX_PATH];
    int ascent, descent, right = PX(FILE_RIGHT) - (int)(on * (float)PX(FILE_PILL_ROOM) + 0.5f);
    gfx_font_metrics(FONT_FILE, &ascent, &descent);
    int top = y + (h - ascent - descent) / 2, baseline = top + ascent, x = PX(FILE_TEXT_X);
    int note_a, note_d;
    gfx_font_metrics(FONT_TYPE, &note_a, &note_d);
    file_note(win, i, note);
    if (note[0]) {
        /* The first step through the matches turns "17 matches" into "2 / 17". */
        bool swaps = win->results[i].index == CONTENT_SENTINEL && t->doc == win->browse_doc && win->browse_prev[0];
        float s = swaps ? motion_progress(win->browse_tween.start, win->browse_tween.dur, now) : 1.0f;
        float k = s < 0.5f ? 1.0f - 2.0f * s : 2.0f * s - 1.0f;
        const wchar_t *text = s < 0.5f ? win->browse_prev : note;
        int len = (int)wcslen(text), w = gfx_text_width(FONT_TYPE, text, len);
        RECT r = { right - w, baseline - note_a, right + 1, baseline + note_d };
        if (k < 1.0f) gfx_push_opacity(g, r, k);
        gfx_text(g, FONT_TYPE, text, len, r, 0, ink(win, color_mix(c->counter, c->counter_active, on)));
        if (k < 1.0f) gfx_pop_opacity(g);
        right -= w + PX(TYPE_LABEL_GAP);
    }

    int len = (int)wcslen(t->name), name_w = gfx_text_width(FONT_FILE, t->name, len);
    if (name_w > right - x) name_w = right - x;
    if (name_w <= 0) return;
    RECT name_r = { x, top, x + name_w + 1, top + ascent + descent };
    gfx_text(g, FONT_FILE, t->name, len, name_r, GFX_ELLIPSIS, ink(win, color_mix(c->file_name, c->name_active, on)));

    x += name_w + PX(TYPE_LABEL_GAP);
    if (right - x < PX(FILE_LOCATION_MIN)) return;
    gfx_font_metrics(FONT_LOCATION, &ascent, &descent);
    list_location(t->path, profile, where, MAX_PATH);
    RECT where_r = { x, baseline - ascent, right, baseline + descent };
    gfx_text(g, FONT_LOCATION, where, (int)wcslen(where), where_r, GFX_ELLIPSIS, ink(win, color_mix(c->type_label, c->folder_active, on)));
}

static void draw_section(LauncherWindow *win, GfxSurface *g, ListSection s, const SectionBox box[SECTION_COUNT],
                         const Highlight *hl, DWORD now)
{
    const SectionBox *b = &box[s];
    int first = s == SECTION_FILES ? win->list.count[SECTION_APPS] : 0, h = list_row_h(s, win->dpi);
    RECT body = { 0, (int)b->body_y, PX(WINDOW_WIDTH), (int)(b->body_y + b->body_h) };
    if (body.bottom <= body.top || b->alpha <= 0.0f || !win->list.count[s]) return;
    gfx_push_clip(g, body);
    if (b->alpha < 1.0f) gfx_push_opacity(g, body, b->alpha);
    for (int j = (int)b->scroll / h; j < win->list.count[s]; j++) {
        int i = first + j, y = list_row_top(&win->list, box, i, win->dpi);
        if (y >= body.bottom) break;
        float on = 1.0f - fabsf(hl->y + hl->h / 2 - (float)y - (float)h / 2) / (float)h;
        if (on < 0.0f) on = 0.0f;
        if (s == SECTION_APPS) draw_app_row(win, g, i, y, on);
        else                   draw_file_row(win, g, i, y, on, now);
    }
    if (b->alpha < 1.0f) gfx_pop_opacity(g);
    gfx_pop_clip(g);
}

/* ---- the list ----------------------------------------------------------- */

void list_view_draw_pill(const LauncherWindow *win, GfxSurface *g, int mid, int right, bool key)
{
    int w = gfx_text_width(FONT_ENTER, L"Enter", 5) + PX(PILL_PAD), h = PX(PILL_HEIGHT);
    int x = right - w, y = mid - h / 2;
    float radius = PXF(win->shape->pill_radius);
    /* On the highlight it is a solid key in the window's own color (Glass: its black prime). */
    if (key) gfx_fill_rrect(g, (float)x, (float)y, (float)w, (float)h, radius, argb_from(win->color->prime, 0xFF));
    gfx_border(g, (float)x, (float)y, (float)w, (float)h, radius, win->color->pill_border, (float)dpi_hairline(win->dpi));
    RECT r = { x, y, x + w, y + h };
    gfx_text(g, FONT_ENTER, L"Enter", 5, r, GFX_CENTER | GFX_VCENTER, ink(win, win->color->pill_text));
}

static DWORD fill_mix(DWORD a, DWORD b, float t)
{
    DWORD out = 0;
    for (int sh = 0; sh < 32; sh += 8)
        out |= (DWORD)(mixf((float)(a >> sh & 0xFF), (float)(b >> sh & 0xFF), t) + 0.5f) << sh;
    return out;
}

static void draw_thumb(const LauncherWindow *win, GfxSurface *g, const SectionBox box[SECTION_COUNT], DWORD now)
{
    const SectionBox *b = &box[win->thumb_section];
    float all = (float)(win->list.count[win->thumb_section] * list_row_h(win->thumb_section, win->dpi));
    float shown = motion_value(&win->bar_tween, now) * b->alpha, track = b->body_h - 2 * PXF(THUMB_INSET), tw = PXF(THUMB_WIDTH);
    if (all <= b->body_h || track <= tw || shown <= 0.0f) return;
    float h = track * b->body_h / all, at = b->scroll / (all - b->body_h);
    DWORD c = win->color->scroll_thumb, alpha = (DWORD)((float)(c >> 24) * shown + 0.5f);
    gfx_fill_rrect(g, PXF(THUMB_RIGHT) - tw, b->body_y + PXF(THUMB_INSET) + (at < 1.0f ? at : 1.0f) * (track - h), tw, h, tw / 2,
                   alpha << 24 | (c & 0xFFFFFF));
}

void list_view_draw(LauncherWindow *win, GfxSurface *g)
{
    DWORD now = GetTickCount();     /* one moment for the whole frame */
    SectionBox box[SECTION_COUNT];
    const SectionBox *a = &box[SECTION_APPS], *f = &box[SECTION_FILES];
    list_view_boxes(win, now, box);
    Highlight hl = highlight_in(win, box, now);

    /* It may cross the header between two sections, but not leave the list. */
    float top = a->alpha > 0.0f && a->body_h > 0.0f ? a->body_y : f->body_y;
    float bottom = f->alpha > 0.0f && f->body_h > 0.0f ? f->body_y + f->body_h : a->body_y + a->body_h;
    RECT list = { 0, (int)top, PX(WINDOW_WIDTH), (int)bottom };
    float inset = PXF(mixf(7.0f, 8.0f, hl.file)), radius = PXF(win->shape->selection_radius * mixf(1.0f, 0.8f, hl.file));
    gfx_push_clip(g, list);
    gfx_fill_rrect(g, inset, hl.y, PXF(WINDOW_WIDTH) - 2 * inset, hl.h, radius,
                   fill_mix(win->color->selection_fill, win->color->selection_fill_file, hl.file));
    gfx_pop_clip(g);

    for (int s = 0; s < SECTION_COUNT; s++) {
        draw_head(win, g, (ListSection)s, box[s].head_y, now);
        draw_section(win, g, (ListSection)s, box, &hl, now);
    }
    gfx_push_clip(g, list);
    list_view_draw_pill(win, g, (int)(hl.y + hl.h / 2 + 0.5f), (int)(PXF(mixf(585.0f, 582.0f, hl.file)) + 0.5f), true);
    gfx_pop_clip(g);
    draw_thumb(win, g, box, now);
}
