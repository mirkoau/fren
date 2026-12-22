#include "preview_window.h"
#include "preview_layout.h"
#include "window_draw.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define TIMER_ID 1
#define TICK_MS  8
#define SLIDE    8          /* appears this much closer to the launcher */

typedef struct { PvLayout l; PvKind kind; } Page;

static struct {
    LauncherWindow *win;
    HWND hwnd;
    GfxSurface *surface;
    Page *page, *prev;       /* prev is what fades out */
    RECT rect;               /* where it rests */
    int  w, h, slide;        /* slide: signed, towards the launcher */
    bool shown, leaving;
    BYTE alpha, limit;       /* limit: the launcher's own alpha */
    MotionTween swap;        /* prev -> page */
    MotionTween appear;      /* 0..1 */
} s;

static const wchar_t CLASS[] = L"FrenPreview";

static GfxFont font_of(const LauncherWindow *win, int f)
{
    static const struct { float px; int weight; GfxFamily family; bool italic; } F[PF_COUNT] = {
        [PF_CELL]        = { 11.0f, FW_NORMAL, GFX_SEGOE },
        [PF_ROW_NO]      = { 10.0f, FW_NORMAL, GFX_SEGOE },
        [PF_SLIDE_TITLE] = { 15.0f, FW_NORMAL, GFX_SEGOE },
        [PF_SLIDE]       = { 11.0f, FW_NORMAL, GFX_SEGOE },
        [PF_LABEL]       = { 10.0f, FW_NORMAL, GFX_SEGOE },
        [PF_NOTES]       = { 12.0f, FW_NORMAL, GFX_SEGOE },
        [PF_CODE]        = { 11.0f, FW_NORMAL, GFX_MONO },
        [PF_TEXT]        = { 12.5f, FW_NORMAL, GFX_SEGOE },
        [PF_H1]          = { 20.0f, FW_NORMAL, GFX_SEGOE },
        [PF_H2]          = { 14.0f, FW_SEMIBOLD, GFX_SEGOE },
        [PF_INLINE_CODE] = { 11.0f, FW_NORMAL, GFX_MONO },
        [PF_BOOK]        = { 12.5f, FW_NORMAL, GFX_PALATINO },
        [PF_CHAPTER]     = { 17.0f, FW_NORMAL, GFX_PALATINO, true },
        [PF_WORD]        = { 12.0f, FW_NORMAL, GFX_GEORGIA },
        [PF_WORD_H]      = { 16.0f, FW_NORMAL, GFX_GEORGIA },
        [PF_PDF]         = { 10.5f, FW_NORMAL, GFX_TIMES },
    };
    return (GfxFont){ PXF(F[f].px), F[f].weight, F[f].family, F[f].italic };
}

/* Letters are looked up once per font: a layout measures hundreds of words. */
static float measure(void *ctx, PvFont font, const wchar_t *text, int len)
{
    static short widths[PF_COUNT][95];
    static int widths_dpi;
    const LauncherWindow *win = (const LauncherWindow *)ctx;
    GfxFont f = font_of(win, font);
    if (widths_dpi != win->dpi) { memset(widths, 0, sizeof widths); widths_dpi = win->dpi; }
    int sum = 0;
    for (int i = 0; i < len; i++) {
        if (text[i] < 32 || text[i] > 126) { sum = gfx_text_width(f, text, len); break; }
        short *w = &widths[font][text[i] - 32];
        if (!*w) *w = (short)(gfx_text_width(f, &text[i], 1) + 1);   /* 0 = not known yet */
        sum += *w - 1;
    }
    return (float)sum * DPI_BASE / (float)win->dpi;
}

static DWORD color_of(const LauncherWindow *win, PvKind kind, int c)
{
    const ColorTheme *t = win->color;
    const PaperTheme *p = theme_paper(kind == PV_BOOK ? PAPER_BOOK : kind == PV_PDF ? PAPER_PDF : kind == PV_SLIDE ? PAPER_SLIDE : PAPER_WORD);
    switch (c) {
    case PC_BODY:          return ink(win, t->pv_body);
    case PC_HEADING:       return ink(win, t->pv_heading);
    case PC_MUTED:         return ink(win, t->pv_muted);
    case PC_LINE_NO:       return ink(win, t->pv_line_no);
    case PC_WEAK:          return ink(win, t->weak_active);
    case PC_MATCH_TEXT:    return argb_from(t->match_text, 0xFF);
    case PC_MATCH_FILL:    return t->match_fill;
    case PC_WASH:          return t->pv_wash;
    case PC_GRID:          return t->pv_grid;
    case PC_GUTTER:        return t->pv_gutter;
    case PC_CHIP:          return t->pv_chip;
    case PC_DIM:           return t->pv_dim;
    case PC_PAPER:         return argb_from(p->bg, 0xFF);
    case PC_PAPER_TEXT:    return argb_from(p->text, 0xFF);
    case PC_PAPER_HEADING: return argb_from(p->heading, 0xFF);
    case PC_PAPER_RULE:    return argb_from(p->rule, 0xFF);
    case PC_PAPER_WEAK:    return argb_from(p->weak, 0xFF);
    default:               return ink(win, t->code[c - PC_CODE]);
    }
}

static int px(const LauncherWindow *win, float v) { return (int)floorf(PXF(v) + 0.5f); }

static void draw_page(const LauncherWindow *win, GfxSurface *g, const Page *page)
{
    for (int i = 0; i < page->l.count; i++) {
        const PvOp *o = &page->l.ops[i];
        DWORD c = color_of(win, page->kind, o->color);
        int x = px(win, o->x), y = px(win, o->y), right = px(win, o->x + o->w), bottom = px(win, o->y + o->h);
        int hair = dpi_hairline(win->dpi);
        if (o->w == 1) right = x + hair;
        if (o->h == 1) bottom = y + hair;
        float r = win->shape->pill_radius > 0 ? PXF(o->r) : 0;
        switch (o->kind) {
        case PV_RECT:
            gfx_fill_rect(g, x, y, right - x, bottom - y, c);
            break;
        case PV_ROUND:
            gfx_fill_rrect(g, (float)x, (float)y, (float)(right - x), (float)(bottom - y), r, c);
            break;
        case PV_OUTLINE:
            gfx_border(g, (float)x, (float)y, (float)(right - x), (float)(bottom - y), 0, c, PXF(o->r));
            break;
        case PV_TEXT_RUN: {
            RECT box = { x, y, right + PX(4), bottom };   /* room for slanted letters */
            if (o->color == PC_MATCH_FILL && win->color->opaque) c = ink(win, win->color->weak_active);   /* the fill is too pale for text on Cream */
            gfx_text(g, font_of(win, o->font), page->l.text + o->text_off, o->text_len, box, GFX_VCENTER, c);
            break;
        }
        case PV_UNDERLINE: {
            int ascent, descent;
            gfx_font_metrics(font_of(win, o->font), &ascent, &descent);
            float base = (float)(y + (bottom - y - ascent - descent) / 2 + ascent) + PXF(3);
            gfx_line(g, (float)x, base, (float)right, base, c, PXF(1.5f));
            break;
        }
        }
    }
}

static DWORD background(const LauncherWindow *win) { return win->color->opaque ? argb_from(win->color->prime, 0xFF) : 0; }

static void draw(GfxSurface *g)
{
    const LauncherWindow *win = s.win;
    DWORD now = GetTickCount();
    if (motion_done(&s.swap, now)) {
        draw_page(win, g, s.page);
        return;
    }
    float t = motion_value(&s.swap, now);
    RECT all = { 0, 0, s.w, s.h };
    bool covers = win->color->opaque || s.page->kind == PV_WORD || s.page->kind == PV_BOOK;
    if (covers) {
        draw_page(win, g, s.prev);
    } else {
        gfx_push_opacity(g, all, 1.0f - t);
        draw_page(win, g, s.prev);
        gfx_pop_opacity(g);
    }
    gfx_push_opacity(g, all, t);
    if (win->color->opaque) gfx_fill_rect(g, 0, 0, s.w, s.h, background(win));
    draw_page(win, g, s.page);
    gfx_pop_opacity(g);
}

static void paint(void)
{
    for (int attempt = 0; attempt < 2; attempt++) {
        if (!gfx_begin(s.surface, s.w, s.h, background(s.win))) return;
        draw(s.surface);
        if (gfx_end(s.surface)) return;
    }
}

static void apply_appear(void)
{
    float t = motion_value(&s.appear, GetTickCount());
    BYTE own = (BYTE)(t * 255.0f + 0.5f), a = own < s.limit ? own : s.limit;
    if (!s.leaving) {
        int x = s.rect.left + (int)((1.0f - t) * (float)s.slide);
        SetWindowPos(s.hwnd, NULL, x, s.rect.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (a == s.alpha) return;
    s.alpha = a;
    SetLayeredWindowAttributes(s.hwnd, 0, a, LWA_ALPHA);
}

static LRESULT CALLBACK preview_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_DPICHANGED:
        return 0;                    /* the launcher shows it again at the new size */
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);         /* validate first: a lost device re-invalidates */
        if (s.shown) paint();
        return 0;
    }
    case WM_TIMER: {
        DWORD now = GetTickCount();
        static bool was_swapping;
        bool more = !motion_done(&s.swap, now), swapping = more || was_swapping;   /* the last frame too */
        was_swapping = more;
        if (!more && motion_done(&s.appear, now)) KillTimer(hwnd, TIMER_ID);
        apply_appear();
        if (s.leaving && motion_done(&s.appear, now)) {
            preview_window_hide(true);
            return 0;
        }
        if (swapping) InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }
    case WM_MOUSEWHEEL:
        return SendMessageW(s.win->hwnd, msg, wParam, lParam);
    case WM_LBUTTONUP:
        if (!s.leaving) PostMessageW(s.win->hwnd, WM_KEYDOWN, VK_RETURN, 0);   /* else another row is selected by now */
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static bool ready(LauncherWindow *win)
{
    s.win = win;
    if (!s.page) s.page = (Page *)calloc(1, sizeof(Page));
    if (!s.prev) s.prev = (Page *)calloc(1, sizeof(Page));
    return s.page && s.prev;
}

static bool create(LauncherWindow *win)
{
    if (s.hwnd) return true;
    static bool registered;
    if (!registered) {
        WNDCLASSEXW wc = { .cbSize = sizeof(wc), .lpfnWndProc = preview_proc, .hInstance = win->hInstance,
                           .hCursor = LoadCursorW(NULL, IDC_HAND), .lpszClassName = CLASS };
        registered = RegisterClassExW(&wc) != 0;
    }
    s.hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_NOREDIRECTIONBITMAP,
                             CLASS, L"", WS_POPUP, 0, 0, 10, 10, win->hwnd, NULL, win->hInstance, NULL);
    if (!s.hwnd) return false;
    window_apply_visual(win, s.hwnd);
    s.surface = gfx_surface_create(s.hwnd);
    return true;
}

static bool same_page(const Page *a, const Page *b)
{
    return a->kind == b->kind && a->l.count == b->l.count && a->l.text_len == b->l.text_len &&
           !memcmp(a->l.text, b->l.text, (size_t)a->l.text_len * sizeof(wchar_t)) &&
           !memcmp(a->l.ops, b->l.ops, (size_t)a->l.count * sizeof(PvOp));
}

static void lay_out(Page *p, LauncherWindow *win, const ContentDoc *doc, int w, int h)
{
    p->kind = pv_kind(doc->format);
    pv_layout(doc, (float)w * DPI_BASE / (float)win->dpi, (float)h * DPI_BASE / (float)win->dpi, measure, win, &p->l);
}

void preview_window_show(LauncherWindow *win, const ContentDoc *doc, int height)
{
    RECT bar, r;
    MONITORINFO mi = { sizeof(mi) };
    GetWindowRect(win->hwnd, &bar);
    if (!GetMonitorInfoW(MonitorFromWindow(win->hwnd, MONITOR_DEFAULTTONEAREST), &mi) ||
        !layout_overlay_rect(&bar, height, &mi.rcWork, win->dpi, &r) || !ready(win) || !create(win)) {
        preview_window_hide(false);
        return;
    }
    Page *next = s.prev;
    int w = r.right - r.left, h = r.bottom - r.top;
    DWORD now = GetTickCount();
    lay_out(next, win, doc, w, h);
    bool resized = w != s.w || h != s.h;
    if (!s.shown || !same_page(next, s.page)) {
        s.prev = s.page;
        s.page = next;
        s.swap = (MotionTween){ 0.0f, 1.0f, now, s.shown && !resized ? motion_duration(MOTION_BROWSE_MS) : 0 };
    } else {
        s.swap = (MotionTween){ 1.0f, 1.0f, now, 0 };   /* prev was overwritten */
    }
    s.w = w;
    s.h = h;
    s.limit = win->fade_timer ? (BYTE)win->fade_alpha : 255;
    s.rect = r;
    s.slide = r.left > bar.left ? -PX(SLIDE) : PX(SLIDE);
    SetWindowPos(s.hwnd, NULL, 0, 0, w, h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    if (s.shown && s.leaving) motion_to(&s.appear, 1.0f, now, motion_duration(MOTION_OPEN_MS));
    s.leaving = false;
    if (!s.shown) {
        s.appear = (MotionTween){ 0.0f, 1.0f, now, motion_duration(MOTION_OPEN_MS) };
        s.alpha = 1;                 /* anything else than what apply_appear will find */
        s.shown = true;
        paint();                     /* the first frame is there before the window is */
        apply_appear();
        ShowWindow(s.hwnd, SW_SHOWNOACTIVATE);
    }
    apply_appear();
    SetCoalescableTimer(s.hwnd, TIMER_ID, TICK_MS, NULL, TIMERV_NO_COALESCING);
    InvalidateRect(s.hwnd, NULL, FALSE);
}

void preview_window_hide(bool at_once)
{
    if (!s.shown) return;
    DWORD ms = motion_duration(MOTION_CLOSE_MS);
    if (!at_once && ms && s.limit > 0) {
        if (s.leaving) return;
        s.leaving = true;
        motion_to(&s.appear, 0.0f, GetTickCount(), ms);
        SetCoalescableTimer(s.hwnd, TIMER_ID, TICK_MS, NULL, TIMERV_NO_COALESCING);
        return;
    }
    s.shown = s.leaving = false;
    KillTimer(s.hwnd, TIMER_ID);
    ShowWindow(s.hwnd, SW_HIDE);
}

void preview_window_set_alpha(BYTE alpha)
{
    s.limit = alpha;
    if (s.shown) apply_appear();
}

void preview_window_destroy(void)
{
    preview_window_hide(true);
    gfx_surface_destroy(s.surface);
    if (s.hwnd) DestroyWindow(s.hwnd);
    free(s.page);
    free(s.prev);
    memset(&s, 0, sizeof(s));
}

#ifdef FREN_TESTS
void preview_window_draw(LauncherWindow *win, const ContentDoc *doc, GfxSurface *g, int w, int h)
{
    if (!ready(win)) return;
    s.w = w;
    s.h = h;
    s.swap = (MotionTween){ 1.0f, 1.0f, 0, 0 };
    lay_out(s.page, win, doc, w, h);
    draw(g);
}

HWND preview_window_hwnd(void) { return s.hwnd; }
#endif
