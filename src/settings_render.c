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

/* Task 2 stub: real layout arrives in Task 3+. */
int settings_build_items(SettingsState *st, SettingsItem *out, int max)
{
    (void)st; (void)out; (void)max;
    return 0;
}

int settings_content_height(SettingsState *st) { (void)st; return 0; }

void settings_paint(SettingsState *st, HDC hdc_screen)
{
    RECT rc; GetClientRect(st->hwnd, &rc);
    int w = rc.right, h = rc.bottom;

    HDC memDC = CreateCompatibleDC(hdc_screen);
    HBITMAP memBmp = CreateCompatibleBitmap(hdc_screen, w, h);
    HBITMAP oldBmp = (HBITMAP)SelectObject(memDC, memBmp);

    /* Acrylic base: clear to black so the DWM blur composites through, exactly
     * like the launcher's Glass path (window.c window_bg_color). */
    HBRUSH black = CreateSolidBrush(RGB(0,0,0));
    RECT all = {0,0,w,h};
    FillRect(memDC, &all, black);
    DeleteObject(black);

    GpGraphics *g = NULL;
    GdipCreateFromHDC(memDC, &g);
    if (g) GdipSetSmoothingMode(g, SmoothingModeAntiAlias);

    /* 1px panel border tracing the 8px DWM edge (window.c outline pattern). */
    if (g)
        gp_draw_rr(g, 1.0f, 1.0f, (float)w - 2.0f, (float)h - 2.0f,
                   SET_CORNER_R, SET_ARGB_PANEL_BORDER, 1.0f);

    if (g) GdipDeleteGraphics(g);
    BitBlt(hdc_screen, 0, 0, w, h, memDC, 0, 0, SRCCOPY);
    SelectObject(memDC, oldBmp);
    DeleteObject(memBmp);
    DeleteDC(memDC);
}
