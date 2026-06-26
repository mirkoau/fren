#include "settings_widgets.h"
#include <wchar.h>
#include <string.h>

/* ---- GDI+ flat C API (subset; mirror of window.c:27-71) ---------------- */
typedef int GpStatus;
typedef void GpGraphics; typedef void GpPath; typedef void GpBrush; typedef void GpPen;
#define SmoothingModeAntiAlias 4
#define FillModeAlternate      0
#define UnitPixel              2
GpStatus __stdcall GdipCreateFromHDC(HDC, GpGraphics**);
GpStatus __stdcall GdipDeleteGraphics(GpGraphics*);
GpStatus __stdcall GdipSetSmoothingMode(GpGraphics*, int);
GpStatus __stdcall GdipCreateSolidFill(DWORD, GpBrush**);
GpStatus __stdcall GdipDeleteBrush(GpBrush*);
GpStatus __stdcall GdipCreatePen1(DWORD, float, int, GpPen**);
GpStatus __stdcall GdipDeletePen(GpPen*);
GpStatus __stdcall GdipCreatePath(int, GpPath**);
GpStatus __stdcall GdipDeletePath(GpPath*);
GpStatus __stdcall GdipAddPathArc(GpPath*, float, float, float, float, float, float);
GpStatus __stdcall GdipAddPathLine(GpPath*, float, float, float, float);
GpStatus __stdcall GdipClosePathFigure(GpPath*);
GpStatus __stdcall GdipFillPath(GpGraphics*, GpBrush*, GpPath*);
GpStatus __stdcall GdipDrawPath(GpGraphics*, GpPen*, GpPath*);
GpStatus __stdcall GdipDrawLine(GpGraphics*, GpPen*, float, float, float, float);

/* ---- shared GDI+ helpers (mirror window.c) ----------------------------- */
static GpPath *make_round_rect_path(float x, float y, float w, float h, float r)
{
    GpPath *p = NULL;
    GdipCreatePath(FillModeAlternate, &p);
    if (!p) return NULL;
    if (r < 0.5f) {
        GdipAddPathLine(p, x, y, x+w, y);
        GdipAddPathLine(p, x+w, y, x+w, y+h);
        GdipAddPathLine(p, x+w, y+h, x, y+h);
        GdipClosePathFigure(p);
        return p;
    }
    float d = r * 2;
    GdipAddPathArc(p, x, y, d, d, 180, 90);
    GdipAddPathArc(p, x+w-d, y, d, d, 270, 90);
    GdipAddPathArc(p, x+w-d, y+h-d, d, d, 0, 90);
    GdipAddPathArc(p, x, y+h-d, d, d, 90, 90);
    GdipClosePathFigure(p);
    return p;
}

static void gp_fill_rr(GpGraphics *g, float x, float y, float w, float h,
                       float r, DWORD argb)
{
    GpPath *path = make_round_rect_path(x, y, w, h, r);
    if (!path) return;
    GpBrush *b = NULL;
    GdipCreateSolidFill(argb, &b);
    if (b) { GdipFillPath(g, b, path); GdipDeleteBrush(b); }
    GdipDeletePath(path);
}

static void gp_draw_rr(GpGraphics *g, float x, float y, float w, float h,
                       float r, DWORD argb, float pw)
{
    GpPath *path = make_round_rect_path(x, y, w, h, r);
    if (!path) return;
    GpPen *pen = NULL;
    GdipCreatePen1(argb, pw, UnitPixel, &pen);
    if (pen) { GdipDrawPath(g, pen, path); GdipDeletePen(pen); }
    GdipDeletePath(path);
}

/* Nav labels in page order (settings-local strings). */
static const wchar_t *SET_NAV_LABELS[SET_PAGE_COUNT] = {
    L"General", L"Theme", L"Indexed Directories", L"Aliases", L"Blacklist"
};

static int set_text_w(HDC ref, HFONT f, const wchar_t *s, int len)
{
    HDC dc = CreateCompatibleDC(ref);
    if (!dc) return 0;
    HFONT old = (HFONT)SelectObject(dc, f);
    SIZE sz = {0,0};
    GetTextExtentPoint32W(dc, s, len, &sz);
    SelectObject(dc, old);
    DeleteDC(dc);
    return sz.cx;
}

static SettingsItem *push_item(SettingsItem *out, int *n, int max,
                               SettingsItemKind k, int idx, bool dis,
                               int l, int t, int r, int b)
{
    if (*n >= max) return NULL;
    SettingsItem *it = &out[*n];
    it->kind = k; it->index = idx; it->disabled = dis;
    it->rect.left = l; it->rect.top = t; it->rect.right = r; it->rect.bottom = b;
    (*n)++;
    return it;
}

/* Per-page content builders return the items appended after the chrome.
 * Task 3 leaves these empty; Tasks 4-8 fill them in. */
static void build_general(SettingsState *st, SettingsItem *o, int *n, int max);
static void build_theme(SettingsState *st, SettingsItem *o, int *n, int max);
static void build_dirs(SettingsState *st, SettingsItem *o, int *n, int max);
static void build_aliases(SettingsState *st, SettingsItem *o, int *n, int max);
static void build_blacklist(SettingsState *st, SettingsItem *o, int *n, int max);

int settings_build_items(SettingsState *st, SettingsItem *out, int max)
{
    int n = 0;

    /* Close button (top-right). */
    int cx = SET_PANEL_W - SET_PAD - SET_CLOSE_SZ;
    push_item(out, &n, max, SI_CLOSE, 0, false,
              cx, SET_PAD, cx + SET_CLOSE_SZ, SET_PAD + SET_CLOSE_SZ);

    /* Sidebar nav. */
    int ny = SET_SIDEBAR_Y;
    for (int i = 0; i < SET_PAGE_COUNT; i++) {
        push_item(out, &n, max, SI_NAV, i, false,
                  SET_SIDEBAR_X, ny, SET_SIDEBAR_X + SET_SIDEBAR_W, ny + SET_NAV_H);
        ny += SET_NAV_H + SET_NAV_GAP;
    }

    /* Revert button (bottom-left, in the sidebar column). */
    {
        int th = 19; /* ~14px line height */
        int bh = th + SET_BTN_PY * 2;
        int by = SET_PANEL_H - SET_PAD - bh;
        push_item(out, &n, max, SI_REVERT, 0, false,
                  SET_PAD, by, SET_PAD + 130, by + bh);
    }

    /* Page content (appended last = topmost for hit-test). */
    switch (st->page) {
    case SET_PAGE_GENERAL:   build_general(st, out, &n, max);   break;
    case SET_PAGE_THEME:     build_theme(st, out, &n, max);     break;
    case SET_PAGE_DIRS:      build_dirs(st, out, &n, max);      break;
    case SET_PAGE_ALIASES:   build_aliases(st, out, &n, max);   break;
    case SET_PAGE_BLACKLIST: build_blacklist(st, out, &n, max); break;
    }
    return n;
}

/* Stubs for Tasks 4-8. */
static void build_general(SettingsState *s, SettingsItem *o, int *n, int m)  { (void)s;(void)o;(void)n;(void)m; }
static void build_theme(SettingsState *s, SettingsItem *o, int *n, int m)    { (void)s;(void)o;(void)n;(void)m; }
static void build_dirs(SettingsState *s, SettingsItem *o, int *n, int m)     { (void)s;(void)o;(void)n;(void)m; }
static void build_aliases(SettingsState *s, SettingsItem *o, int *n, int m)  { (void)s;(void)o;(void)n;(void)m; }
static void build_blacklist(SettingsState *s, SettingsItem *o, int *n, int m){ (void)s;(void)o;(void)n;(void)m; }

int settings_content_height(SettingsState *st) { (void)st; return 0; }

/* hover test: is item (kind,index) the hovered one? */
static bool is_hover(SettingsState *st, SettingsItemKind k, int idx)
{
    return st->has_hover && st->hover_kind == k && st->hover_index == idx;
}

static void draw_close(GpGraphics *g, HDC dc, SettingsState *st, const RECT *r);
static void draw_nav(GpGraphics *g, HDC dc, SettingsState *st, const SettingsItem *it);
static void draw_revert(GpGraphics *g, HDC dc, SettingsState *st, const RECT *r);

void settings_paint(SettingsState *st, HDC hdc_screen)
{
    RECT rc; GetClientRect(st->hwnd, &rc);
    int w = rc.right, h = rc.bottom;

    HDC memDC = CreateCompatibleDC(hdc_screen);
    HBITMAP memBmp = CreateCompatibleBitmap(hdc_screen, w, h);
    HBITMAP oldBmp = (HBITMAP)SelectObject(memDC, memBmp);

    HBRUSH black = CreateSolidBrush(RGB(0,0,0));
    RECT all = {0,0,w,h};
    FillRect(memDC, &all, black);
    DeleteObject(black);
    SetBkMode(memDC, TRANSPARENT);

    GpGraphics *g = NULL;
    GdipCreateFromHDC(memDC, &g);
    if (g) GdipSetSmoothingMode(g, SmoothingModeAntiAlias);

    /* Title. */
    SelectObject(memDC, st->hFontTitle);
    SetTextColor(memDC, SET_TXT_40);
    RECT tr = { SET_PAD, SET_PAD, 400, SET_PAD + 36 };
    DrawTextW(memDC, L"Settings", -1, &tr, DT_LEFT | DT_TOP | DT_SINGLELINE);

    /* Header divider. */
    if (g) {
        GpPen *pen = NULL;
        GdipCreatePen1(SET_ARGB_DIVIDER, 1.0f, UnitPixel, &pen);
        if (pen) {
            GdipDrawLine(g, pen, (float)SET_PAD, (float)SET_HEADER_DIV_Y,
                         (float)(SET_PAD + 810), (float)SET_HEADER_DIV_Y);
            GdipDeletePen(pen);
        }
    }

    SettingsItem items[SET_MAX_ITEMS];
    int n = settings_build_items(st, items, SET_MAX_ITEMS);
    for (int i = 0; i < n; i++) {
        const SettingsItem *it = &items[i];
        switch (it->kind) {
        case SI_CLOSE:  draw_close(g, memDC, st, &it->rect); break;
        case SI_NAV:    draw_nav(g, memDC, st, it); break;
        case SI_REVERT: draw_revert(g, memDC, st, &it->rect); break;
        default: break; /* page widgets: Tasks 4-8 */
        }
    }

    /* Panel border last so it sits above content. */
    if (g)
        gp_draw_rr(g, 1.0f, 1.0f, (float)w - 2.0f, (float)h - 2.0f,
                   SET_CORNER_R, SET_ARGB_PANEL_BORDER, 1.0f);

    if (g) GdipDeleteGraphics(g);
    BitBlt(hdc_screen, 0, 0, w, h, memDC, 0, 0, SRCCOPY);
    SelectObject(memDC, oldBmp);
    DeleteObject(memBmp);
    DeleteDC(memDC);
}

static void draw_close(GpGraphics *g, HDC dc, SettingsState *st, const RECT *r)
{
    (void)dc;
    if (!g) return;
    float x = (float)r->left, y = (float)r->top;
    float ww = (float)(r->right - r->left), hh = (float)(r->bottom - r->top);
    gp_fill_rr(g, x, y, ww, hh, SET_CLOSE_R,
               is_hover(st, SI_CLOSE, 0) ? 0x55000000u : SET_ARGB_CLOSE_BG);
    /* 14px X centered. */
    float cx = x + ww/2, cy = y + hh/2, k = 7.0f;
    GpPen *pen = NULL;
    GdipCreatePen1(0xCCFFFFFFu, 1.5f, UnitPixel, &pen);
    if (pen) {
        GdipDrawLine(g, pen, cx-k, cy-k, cx+k, cy+k);
        GdipDrawLine(g, pen, cx-k, cy+k, cx+k, cy-k);
        GdipDeletePen(pen);
    }
}

static void draw_nav(GpGraphics *g, HDC dc, SettingsState *st, const SettingsItem *it)
{
    const RECT *r = &it->rect;
    bool selected = (st->page == it->index);
    if (g) {
        if (selected)
            gp_fill_rr(g, (float)r->left, (float)r->top,
                       (float)(r->right-r->left), (float)(r->bottom-r->top),
                       SET_NAV_R, SET_ARGB_NAV_SEL);
        else if (is_hover(st, SI_NAV, it->index))
            gp_fill_rr(g, (float)r->left, (float)r->top,
                       (float)(r->right-r->left), (float)(r->bottom-r->top),
                       SET_NAV_R, SET_ARGB_HOVER);
    }
    SelectObject(dc, st->hFontBody);
    SetTextColor(dc, selected ? SET_TXT_WHITE : SET_TXT_80);
    RECT t = { r->left + SET_LISTROW_PX, r->top, r->right, r->bottom };
    DrawTextW(dc, SET_NAV_LABELS[it->index], -1, &t,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE);
}

static void draw_revert(GpGraphics *g, HDC dc, SettingsState *st, const RECT *r)
{
    float x = (float)r->left, y = (float)r->top;
    float ww = (float)(r->right-r->left), hh = (float)(r->bottom-r->top);
    if (g) {
        gp_fill_rr(g, x, y, ww, hh, SET_BTN_R,
                   is_hover(st, SI_REVERT, 0) ? 0x55000000u : SET_ARGB_REVERT_BG);
        gp_draw_rr(g, x+0.5f, y+0.5f, ww-1, hh-1, SET_BTN_R, SET_ARGB_REVERT_BORDER, 1.0f);
    }
    SelectObject(dc, st->hFontBody);
    SetTextColor(dc, SET_TXT_80);
    RECT t = { r->left, r->top, r->right, r->bottom };
    DrawTextW(dc, L"Revert to Default", -1, &t, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}
