#include "gfx.h"

#include <d3d11.h>
#include <dxgi1_3.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <dcomp.h>
#include <wincodec.h>
#include <math.h>
#include <stdlib.h>
#include <new>

template <class T> static void drop(T *&p)
{
    if (p) p->Release();
    p = nullptr;
}

struct GfxSurface {
    HWND                 hwnd;   /* NULL = offscreen */
    int                  w, h;
    bool                 opaque;
    IDXGISwapChain1     *swap;
    IDCompositionTarget *target;
    IDCompositionVisual *visual;
    ID2D1Bitmap1        *bmp;    /* the back buffer, or the offscreen bitmap */
    GfxSurface          *next;
};

/* Everything tied to the device; released as a whole when it is lost. */
static struct {
    ID3D11Device        *d3d;
    IDXGIDevice3        *dxgi;
    IDXGIFactory2       *factory;
    IDCompositionDevice *dcomp;
    ID2D1Device         *d2d;
    ID2D1DeviceContext  *ctx;
    ID2D1SolidColorBrush *brush;
} gpu;

/* Device independent; created once. */
static ID2D1Factory1      *g_d2d;
static IDWriteFactory     *g_dwrite;
static IDWriteTypography  *g_no_kerning;
static IWICImagingFactory *g_wic;
static GfxSurface         *g_surfaces;

#define FONT_CAP 32
static struct {
    GfxFont            f;
    IDWriteTextFormat *fmt;
    IDWriteInlineObject *ellipsis;
    int                ascent, descent;
} g_fonts[FONT_CAP];
static int g_font_count;

#define ICON_CAP 24
static struct { HICON icon; ID2D1Bitmap1 *bmp; unsigned used; } g_icons[ICON_CAP];
static unsigned g_icon_tick;

#define INK_CAP 24
static struct { DWORD rgb; ID2D1BitmapBrush1 *brush; } g_inks[INK_CAP];

static struct { const void *data; int base; ID2D1Bitmap1 *bmp; } g_png;

#ifdef FREN_TESTS
static bool g_test_lost, g_test_warp;
#endif

/* ---- device ------------------------------------------------------------- */

static void bitmaps_release(void)
{
    for (int i = 0; i < ICON_CAP; i++) {
        drop(g_icons[i].bmp);
        g_icons[i].icon = NULL;
    }
    drop(g_png.bmp);
}

static void inks_release(void)
{
    for (int i = 0; i < INK_CAP; i++) drop(g_inks[i].brush);
}

static void surface_release(GfxSurface *s)
{
    if (gpu.ctx) gpu.ctx->SetTarget(nullptr);
    drop(s->bmp);
    drop(s->visual);
    drop(s->target);
    drop(s->swap);
    s->w = s->h = 0;
}

static void gpu_release(void)
{
    bitmaps_release();
    inks_release();
    for (GfxSurface *s = g_surfaces; s; s = s->next) surface_release(s);
    drop(gpu.brush);
    drop(gpu.ctx);
    drop(gpu.d2d);
    drop(gpu.dcomp);
    drop(gpu.factory);
    drop(gpu.dxgi);
    drop(gpu.d3d);
}

static bool gpu_create(D3D_DRIVER_TYPE type)
{
    /* Everything runs on the UI thread and draws little: keep the driver from spinning
     * up its own worker threads. */
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_SINGLETHREADED |
                 D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS;
    IDXGIAdapter *adapter = nullptr;
    HRESULT hr = D3D11CreateDevice(nullptr, type, nullptr, flags, nullptr, 0,
                                   D3D11_SDK_VERSION, &gpu.d3d, nullptr, nullptr);
    if (SUCCEEDED(hr)) hr = gpu.d3d->QueryInterface(&gpu.dxgi);
    if (SUCCEEDED(hr)) hr = gpu.dxgi->GetAdapter(&adapter);
    if (SUCCEEDED(hr)) hr = adapter->GetParent(__uuidof(IDXGIFactory2), (void **)&gpu.factory);
    drop(adapter);
    if (SUCCEEDED(hr)) hr = DCompositionCreateDevice(gpu.dxgi, __uuidof(IDCompositionDevice),
                                                     (void **)&gpu.dcomp);
    if (SUCCEEDED(hr)) hr = g_d2d->CreateDevice(gpu.dxgi, &gpu.d2d);
    if (SUCCEEDED(hr)) hr = gpu.d2d->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &gpu.ctx);
    if (SUCCEEDED(hr)) hr = gpu.ctx->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 1), &gpu.brush);
    if (FAILED(hr)) {
        gpu_release();
        return false;
    }
    gpu.ctx->SetUnitMode(D2D1_UNIT_MODE_PIXELS);
    return true;
}

static bool dwrite_ready(void)
{
    if (g_dwrite) return true;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   (IUnknown **)&g_dwrite))) return false;
    if (SUCCEEDED(g_dwrite->CreateTypography(&g_no_kerning)))
        g_no_kerning->AddFontFeature(DWRITE_FONT_FEATURE{ DWRITE_FONT_FEATURE_TAG_KERNING, 0 });
    return true;
}

static bool gpu_ready(void)
{
    if (gpu.ctx) return true;
    if (!g_d2d && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &g_d2d))) return false;
#ifdef FREN_TESTS
    if (g_test_warp) return gpu_create(D3D_DRIVER_TYPE_WARP);
#endif
    return gpu_create(D3D_DRIVER_TYPE_HARDWARE) || gpu_create(D3D_DRIVER_TYPE_WARP);
}

static void device_lost(void)
{
    gpu_release();
    for (GfxSurface *s = g_surfaces; s; s = s->next)
        if (s->hwnd) InvalidateRect(s->hwnd, NULL, FALSE);
}

/* ---- surfaces ----------------------------------------------------------- */

static bool bind_back_buffer(GfxSurface *s)
{
    IDXGISurface *buf = nullptr;
    HRESULT hr = s->swap->GetBuffer(0, __uuidof(IDXGISurface), (void **)&buf);
    if (SUCCEEDED(hr))
        hr = gpu.ctx->CreateBitmapFromDxgiSurface(buf, D2D1::BitmapProperties1(
                 D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                 D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)),
                 &s->bmp);
    drop(buf);
    return SUCCEEDED(hr);
}

static bool surface_create_swap(GfxSurface *s, int w, int h)
{
    DXGI_SWAP_CHAIN_DESC1 d = {};
    d.Width = w;
    d.Height = h;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.BufferCount = 2;
    d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    d.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    HRESULT hr = gpu.factory->CreateSwapChainForComposition(gpu.d3d, &d, nullptr, &s->swap);
    if (SUCCEEDED(hr)) hr = gpu.dcomp->CreateTargetForHwnd(s->hwnd, TRUE, &s->target);
    if (SUCCEEDED(hr)) hr = gpu.dcomp->CreateVisual(&s->visual);
    if (SUCCEEDED(hr)) hr = s->visual->SetContent(s->swap);
    if (SUCCEEDED(hr)) hr = s->target->SetRoot(s->visual);
    if (SUCCEEDED(hr)) hr = gpu.dcomp->Commit();
    return SUCCEEDED(hr) && bind_back_buffer(s);
}

static bool surface_resize(GfxSurface *s, int w, int h)
{
    bool ok;
    if (!s->hwnd) {
        drop(s->bmp);
        ok = SUCCEEDED(gpu.ctx->CreateBitmap(D2D1::SizeU(w, h), nullptr, 0,
                 D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,
                 D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)),
                 &s->bmp));
    } else if (!s->swap) {
        ok = surface_create_swap(s, w, h);
    } else {
        drop(s->bmp);
        ok = SUCCEEDED(s->swap->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0)) &&
             bind_back_buffer(s);
    }
    if (!ok) {
        surface_release(s);
        return false;
    }
    s->w = w;
    s->h = h;
    return true;
}

GfxSurface *gfx_surface_create(HWND hwnd)
{
    GfxSurface *s = new (std::nothrow) GfxSurface();
    if (!s) return nullptr;
    s->hwnd = hwnd;
    s->next = g_surfaces;
    g_surfaces = s;
    return s;
}

void gfx_surface_destroy(GfxSurface *s)
{
    if (!s) return;
    for (GfxSurface **p = &g_surfaces; *p; p = &(*p)->next)
        if (*p == s) { *p = s->next; break; }
    surface_release(s);
    delete s;
}

static D2D1_COLOR_F color(DWORD argb)
{
    const float k = 1.0f / 255.0f;
    return D2D1::ColorF((float)((argb >> 16) & 0xFF) * k, (float)((argb >> 8) & 0xFF) * k,
                        (float)(argb & 0xFF) * k, (float)(argb >> 24) * k);
}

/* A solid brush can't hold a color with no alpha (it premultiplies to black), so ink is
 * a 1x1 premultiplied bitmap brush, cached per color. */
static ID2D1Brush *ink_brush(DWORD rgb)
{
    int i;
    for (i = 0; i < INK_CAP && g_inks[i].brush; i++)
        if (g_inks[i].rgb == rgb) return g_inks[i].brush;
    if (i == INK_CAP) {
        inks_release();
        i = 0;
    }
    ID2D1Bitmap1 *px = nullptr;
    if (SUCCEEDED(gpu.ctx->CreateBitmap(D2D1::SizeU(1, 1), &rgb, 4, D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_NONE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)), &px)))
        gpu.ctx->CreateBitmapBrush(px, &g_inks[i].brush);
    drop(px);
    g_inks[i].rgb = rgb;
    return g_inks[i].brush;
}

/* The brush for `argb`; ink replaces the pixels under it instead of blending. */
static ID2D1Brush *ink_begin(DWORD argb)
{
    if (!(argb >> 24)) {
        ID2D1Brush *b = ink_brush(argb);
        if (b) {
            gpu.ctx->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_COPY);
            return b;
        }
    }
    gpu.brush->SetColor(color(argb));
    return gpu.brush;
}

static void ink_end(DWORD argb)
{
    if (!(argb >> 24)) gpu.ctx->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
}

bool gfx_begin(GfxSurface *s, int w, int h, DWORD bg)
{
    if (!s || w <= 0 || h <= 0) return false;
    for (int attempt = 0; ; attempt++) {
        if (!gpu_ready()) return false;
        if (s->bmp && s->w == w && s->h == h) break;
        if (surface_resize(s, w, h)) break;
        if (attempt || SUCCEEDED(gpu.d3d->GetDeviceRemovedReason())) return false;
        device_lost();
    }
    s->opaque = (bg >> 24) == 0xFF;
    gpu.ctx->SetTarget(s->bmp);
    gpu.ctx->BeginDraw();
    gpu.ctx->SetTextAntialiasMode(s->opaque ? D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE
                                            : D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    gpu.ctx->Clear(bg >> 24 ? color(bg) : D2D1::ColorF(0, 0, 0, 0));
    return true;
}

bool gfx_end(GfxSurface *s)
{
    HRESULT hr = gpu.ctx->EndDraw();
    gpu.ctx->SetTarget(nullptr);
    if (SUCCEEDED(hr) && s->swap) hr = s->swap->Present(0, 0);
#ifdef FREN_TESTS
    if (g_test_lost) {
        g_test_lost = false;
        hr = D2DERR_RECREATE_TARGET;
    }
#endif
    if (hr == D2DERR_RECREATE_TARGET || hr == DXGI_ERROR_DEVICE_REMOVED ||
        hr == DXGI_ERROR_DEVICE_RESET) {
        device_lost();
        return false;
    }
    return true;
}

void gfx_prewarm(void)
{
    gpu_ready();
    dwrite_ready();
}

void gfx_trim(void)
{
    if (!gpu.ctx) return;
    bitmaps_release();
    gpu.d2d->ClearResources(0);
    gpu.dxgi->Trim();
}

void gfx_shutdown(void)
{
    gpu_release();
    for (int i = 0; i < g_font_count; i++) {
        drop(g_fonts[i].fmt);
        drop(g_fonts[i].ellipsis);
    }
    g_font_count = 0;
    drop(g_wic);
    drop(g_no_kerning);
    drop(g_dwrite);
    drop(g_d2d);
}

/* ---- shapes ------------------------------------------------------------- */

void gfx_fill_rect(GfxSurface *, int x, int y, int w, int h, DWORD argb)
{
    ID2D1Brush *b = ink_begin(argb);
    gpu.ctx->FillRectangle(D2D1::RectF((float)x, (float)y, (float)(x + w), (float)(y + h)), b);
    ink_end(argb);
}

void gfx_fill_rrect(GfxSurface *, float x, float y, float w, float h, float r, DWORD argb)
{
    if (!(argb >> 24)) return;
    gpu.brush->SetColor(color(argb));
    D2D1_RECT_F rc = D2D1::RectF(x, y, x + w, y + h);
    if (r < 0.5f) gpu.ctx->FillRectangle(rc, gpu.brush);
    else          gpu.ctx->FillRoundedRectangle(D2D1::RoundedRect(rc, r, r), gpu.brush);
}

void gfx_border(GfxSurface *, float x, float y, float w, float h, float r, DWORD argb, float pen)
{
    gpu.brush->SetColor(color(argb));
    float k = pen / 2;
    D2D1_RECT_F rc = D2D1::RectF(x + k, y + k, x + w - k, y + h - k);
    if (r < 0.5f) gpu.ctx->DrawRectangle(rc, gpu.brush, pen);
    else          gpu.ctx->DrawRoundedRectangle(D2D1::RoundedRect(rc, r, r), gpu.brush, pen);
}

void gfx_line(GfxSurface *, float x0, float y0, float x1, float y1, DWORD argb, float pen)
{
    gpu.brush->SetColor(color(argb));
    gpu.ctx->DrawLine(D2D1::Point2F(x0, y0), D2D1::Point2F(x1, y1), gpu.brush, pen);
}

void gfx_path(GfxSurface *, const char *d, float x, float y, float scale, float pen, DWORD argb)
{
    ID2D1PathGeometry *geo = nullptr;
    ID2D1GeometrySink *sink = nullptr;
    ID2D1StrokeStyle *round = nullptr;
    if (FAILED(g_d2d->CreatePathGeometry(&geo)) || FAILED(geo->Open(&sink))) {
        drop(geo);
        return;
    }
    bool open = false;
    while (*d) {
        char op = *d++;
        D2D1_POINT_2F p[3] = {};
        int n = op == 'M' || op == 'L' ? 1 : op == 'C' ? 3 : 0;
        for (int i = 0; i < n; i++) {
            char *end;
            p[i].x = x + strtof(d, &end) * scale;
            p[i].y = y + strtof(end, &end) * scale;
            d = end;
        }
        if (op == 'M') {
            if (open) sink->EndFigure(D2D1_FIGURE_END_OPEN);
            sink->BeginFigure(p[0], D2D1_FIGURE_BEGIN_FILLED);
            open = true;
        } else if (op == 'L' && open) {
            sink->AddLine(p[0]);
        } else if (op == 'C' && open) {
            sink->AddBezier(D2D1::BezierSegment(p[0], p[1], p[2]));
        } else if (op == 'Z' && open) {
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            open = false;
        }
    }
    if (open) sink->EndFigure(D2D1_FIGURE_END_OPEN);
    if (SUCCEEDED(sink->Close())) {
        gpu.brush->SetColor(color(argb));
        if (pen > 0) {
            g_d2d->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND), nullptr, 0, &round);
            gpu.ctx->DrawGeometry(geo, gpu.brush, pen, round);
        } else {
            gpu.ctx->FillGeometry(geo, gpu.brush);
        }
    }
    drop(round);
    drop(sink);
    drop(geo);
}

static D2D1_RECT_F rectf(const RECT &r)
{
    return D2D1::RectF((float)r.left, (float)r.top, (float)r.right, (float)r.bottom);
}

void gfx_push_clip(GfxSurface *, RECT r)
{
    gpu.ctx->PushAxisAlignedClip(rectf(r), D2D1_ANTIALIAS_MODE_ALIASED);
}

void gfx_pop_clip(GfxSurface *) { gpu.ctx->PopAxisAlignedClip(); }

void gfx_push_opacity(GfxSurface *s, RECT r, float alpha)
{
    /* Starting from what is already there keeps ClearType, but needs an opaque surface. */
    gpu.ctx->PushLayer(D2D1::LayerParameters1(rectf(r), nullptr, D2D1_ANTIALIAS_MODE_ALIASED,
        D2D1::IdentityMatrix(), alpha, nullptr,
        s->opaque ? D2D1_LAYER_OPTIONS1_INITIALIZE_FROM_BACKGROUND : D2D1_LAYER_OPTIONS1_NONE), nullptr);
}

void gfx_pop_opacity(GfxSurface *) { gpu.ctx->PopLayer(); }

/* ---- text --------------------------------------------------------------- */

static bool font_installed(const wchar_t *name)
{
    IDWriteFontCollection *fonts = nullptr;
    UINT32 i;
    BOOL found = FALSE;
    if (SUCCEEDED(g_dwrite->GetSystemFontCollection(&fonts))) fonts->FindFamilyName(name, &i, &found);
    drop(fonts);
    return found != FALSE;
}

static const wchar_t *family_name(GfxFont f)
{
    static const wchar_t *mono;
    static int variable = -1;
    switch (f.family) {
    case GFX_UI:   /* Windows 11's UI font: one cut for text, one for large sizes */
        if (variable < 0) variable = font_installed(L"Segoe UI Variable Text");
        return !variable ? L"Segoe UI" : f.px >= 24.0f ? L"Segoe UI Variable Display" : L"Segoe UI Variable Text";
    case GFX_MONO:
        if (!mono) mono = font_installed(L"Cascadia Mono") ? L"Cascadia Mono" : L"Consolas";
        return mono;
    case GFX_GEORGIA:  return L"Georgia";
    case GFX_PALATINO: return L"Palatino Linotype";
    case GFX_TIMES:    return L"Times New Roman";
    default:           return L"Segoe UI";
    }
}

static DWRITE_FONT_STYLE font_style(GfxFont f)
{
    return f.italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL;
}

/* Rounded the way GDI rounds TEXTMETRIC, so lines sit where they always did. GFX_UI uses
 * Segoe UI's, which every row was laid out with. */
static void read_metrics(GfxFont f, int *ascent, int *descent)
{
    IDWriteFontCollection *fonts = nullptr;
    IDWriteFontFamily *family = nullptr;
    IDWriteFont *font = nullptr;
    IDWriteFontFace *face = nullptr;
    UINT32 i = 0;
    BOOL found = FALSE;
    DWRITE_FONT_METRICS m = {};
    if (SUCCEEDED(g_dwrite->GetSystemFontCollection(&fonts)) &&
        SUCCEEDED(fonts->FindFamilyName(f.family == GFX_UI ? L"Segoe UI" : family_name(f), &i, &found)) && found &&
        SUCCEEDED(fonts->GetFontFamily(i, &family)) &&
        SUCCEEDED(family->GetFirstMatchingFont((DWRITE_FONT_WEIGHT)f.weight,
                  DWRITE_FONT_STRETCH_NORMAL, font_style(f), &font)) &&
        SUCCEEDED(font->CreateFontFace(&face)) &&
        SUCCEEDED(face->GetGdiCompatibleMetrics(f.px, 1.0f, nullptr, &m)) && m.designUnitsPerEm) {
        *ascent  = (int)floorf((float)m.ascent * f.px / m.designUnitsPerEm + 0.5f);
        *descent = (int)floorf((float)m.descent * f.px / m.designUnitsPerEm + 0.5f);
    } else {
        *ascent  = (int)(f.px * 1.08f + 0.5f);
        *descent = (int)(f.px * 0.25f + 0.5f);
    }
    drop(face);
    drop(font);
    drop(family);
    drop(fonts);
}

/* Index into g_fonts, or -1. */
static int font_slot(GfxFont f)
{
    if (!dwrite_ready()) return -1;
    for (int i = 0; i < g_font_count; i++)
        if (g_fonts[i].f.px == f.px && g_fonts[i].f.weight == f.weight &&
            g_fonts[i].f.family == f.family && g_fonts[i].f.italic == f.italic) return i;
    if (g_font_count == FONT_CAP) {   /* only after several DPI changes */
        for (int i = 0; i < FONT_CAP; i++) {
            drop(g_fonts[i].fmt);
            drop(g_fonts[i].ellipsis);
        }
        g_font_count = 0;
    }
    auto *slot = &g_fonts[g_font_count];
    slot->f = f;
    slot->ellipsis = nullptr;
    if (FAILED(g_dwrite->CreateTextFormat(family_name(f), nullptr, (DWRITE_FONT_WEIGHT)f.weight,
                   font_style(f), DWRITE_FONT_STRETCH_NORMAL, f.px, L"",
                   &slot->fmt)))
        return -1;
    read_metrics(f, &slot->ascent, &slot->descent);
    slot->fmt->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM,
                              (float)(slot->ascent + slot->descent), (float)slot->ascent);
    slot->fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    g_dwrite->CreateEllipsisTrimmingSign(slot->fmt, &slot->ellipsis);
    return g_font_count++;
}

static IDWriteTextLayout *make_layout(int slot, const wchar_t *text, int len, float w)
{
    IDWriteTextLayout *l = nullptr;
    if (slot < 0 || len < 0) return nullptr;
    if (g_fonts[slot].f.family == GFX_UI) {
        g_dwrite->CreateTextLayout(text, (UINT32)len, g_fonts[slot].fmt, w, 1e5f, &l);
        return l;
    }
    g_dwrite->CreateGdiCompatibleTextLayout(text, (UINT32)len, g_fonts[slot].fmt, w, 1e5f, 1.0f,
                                            nullptr, FALSE, &l);
    if (l && g_no_kerning) l->SetTypography(g_no_kerning, DWRITE_TEXT_RANGE{ 0, (UINT32)len });
    return l;
}

int gfx_text_width(GfxFont f, const wchar_t *text, int len)
{
    DWRITE_TEXT_METRICS m = {};
    IDWriteTextLayout *l = make_layout(font_slot(f), text, len, 1e5f);
    if (l) l->GetMetrics(&m);
    drop(l);
    return (int)ceilf(m.widthIncludingTrailingWhitespace - 0.01f);
}

void gfx_font_metrics(GfxFont f, int *ascent, int *descent)
{
    int i = font_slot(f);
    *ascent  = i < 0 ? 0 : g_fonts[i].ascent;
    *descent = i < 0 ? 0 : g_fonts[i].descent;
}

static ID2D1LinearGradientBrush *fade_brush(const RECT &r, DWORD argb)
{
    ID2D1GradientStopCollection *stops = nullptr;
    ID2D1LinearGradientBrush *b = nullptr;
    D2D1_GRADIENT_STOP gs[2] = { { 0.0f, color(argb) }, { 1.0f, color(argb) } };
    gs[1].color.a = 0.0f;
    float w = (float)(r.right - r.left);
    if (SUCCEEDED(gpu.ctx->CreateGradientStopCollection(gs, 2, &stops)))
        gpu.ctx->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(
            D2D1::Point2F(r.left + w * 0.6f, 0), D2D1::Point2F((float)r.right, 0)), stops, &b);
    drop(stops);
    return b;
}

void gfx_text(GfxSurface *, GfxFont f, const wchar_t *text, int len, RECT r, int flags, DWORD argb)
{
    int slot = font_slot(f);
    if (len <= 0 || r.right <= r.left) return;
    IDWriteTextLayout *l = make_layout(slot, text, len, (float)(r.right - r.left));
    if (!l) return;

    int line = g_fonts[slot].ascent + g_fonts[slot].descent;
    int y = r.top;
    if (flags & GFX_VCENTER) y += (r.bottom - r.top - line) / 2;
    if (flags & GFX_CENTER)  l->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    if (flags & GFX_WRAP) {
        l->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        r.bottom += g_fonts[slot].descent;   /* boxes are sized in lines, a little tight */
    }
    if (flags & GFX_ELLIPSIS) {
        DWRITE_TRIMMING t = { DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
        l->SetTrimming(&t, g_fonts[slot].ellipsis);
    }

    ID2D1LinearGradientBrush *fade = (flags & GFX_FADE) ? fade_brush(r, argb) : nullptr;
    ID2D1Brush *b = ink_begin(argb);
    gpu.ctx->PushAxisAlignedClip(rectf(r), D2D1_ANTIALIAS_MODE_ALIASED);
    gpu.ctx->DrawTextLayout(D2D1::Point2F((float)r.left, (float)y), l, fade ? fade : b);
    gpu.ctx->PopAxisAlignedClip();
    ink_end(argb);
    drop(fade);
    drop(l);
}

/* ---- bitmaps ------------------------------------------------------------ */

static bool wic_ready(void)
{
    return g_wic || SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                              CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&g_wic)));
}

static ID2D1Bitmap1 *upload(IWICBitmapSource *src)
{
    IWICFormatConverter *conv = nullptr;
    ID2D1Bitmap1 *bmp = nullptr;
    if (SUCCEEDED(g_wic->CreateFormatConverter(&conv)) &&
        SUCCEEDED(conv->Initialize(src, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                   nullptr, 0.0, WICBitmapPaletteTypeCustom)))
        gpu.ctx->CreateBitmapFromWicBitmap(conv, nullptr, &bmp);
    drop(conv);
    return bmp;
}

static void draw_bitmap(ID2D1Bitmap1 *bmp, int x, int y, int size, float alpha)
{
    D2D1_RECT_F dst = D2D1::RectF((float)x, (float)y, (float)(x + size), (float)(y + size));
    D2D1_SIZE_U px = bmp->GetPixelSize();
    bool exact = (int)px.width == size && (int)px.height == size;
    gpu.ctx->DrawBitmap(bmp, &dst, alpha, exact ? D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR
                                                : D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC,
                        nullptr, nullptr);
}

static ID2D1Bitmap1 *icon_bitmap(HICON icon)
{
    int victim = 0;
    for (int i = 0; i < ICON_CAP; i++) {
        if (g_icons[i].icon == icon) {
            g_icons[i].used = ++g_icon_tick;
            return g_icons[i].bmp;
        }
        if (g_icons[i].used < g_icons[victim].used) victim = i;
    }
    IWICBitmap *src = nullptr;
    ID2D1Bitmap1 *bmp = nullptr;
    if (wic_ready() && SUCCEEDED(g_wic->CreateBitmapFromHICON(icon, &src))) bmp = upload(src);
    drop(src);
    if (!bmp) return nullptr;
    drop(g_icons[victim].bmp);
    g_icons[victim].icon = icon;
    g_icons[victim].bmp = bmp;
    g_icons[victim].used = ++g_icon_tick;
    return bmp;
}

void gfx_icon(GfxSurface *, HICON icon, int x, int y, int size, float alpha)
{
    if (!icon || size <= 0 || alpha <= 0.0f) return;
    ID2D1Bitmap1 *bmp = icon_bitmap(icon);
    if (bmp) draw_bitmap(bmp, x, y, size, alpha);
}

void gfx_icon_forget(HICON icon)
{
    for (int i = 0; icon && i < ICON_CAP; i++)
        if (g_icons[i].icon == icon) {
            drop(g_icons[i].bmp);
            g_icons[i].icon = NULL;
            g_icons[i].used = 0;
        }
}

static ID2D1Bitmap1 *load_png(const void *data, DWORD len, int base)
{
    IWICStream *stream = nullptr;
    IWICBitmapDecoder *dec = nullptr;
    IWICBitmapFrameDecode *frame = nullptr;
    IWICFormatConverter *conv = nullptr;
    IWICBitmapScaler *scale = nullptr;
    ID2D1Bitmap1 *bmp = nullptr;
    /* Premultiply before scaling, or transparent pixels bleed into the edges. */
    if (wic_ready() && SUCCEEDED(g_wic->CreateStream(&stream)) &&
        SUCCEEDED(stream->InitializeFromMemory((BYTE *)data, len)) &&
        SUCCEEDED(g_wic->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnDemand, &dec)) &&
        SUCCEEDED(dec->GetFrame(0, &frame)) &&
        SUCCEEDED(g_wic->CreateFormatConverter(&conv)) &&
        SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                   nullptr, 0.0, WICBitmapPaletteTypeCustom)) &&
        SUCCEEDED(g_wic->CreateBitmapScaler(&scale)) &&
        SUCCEEDED(scale->Initialize(conv, base, base, WICBitmapInterpolationModeFant)))
        bmp = upload(scale);
    drop(scale);
    drop(conv);
    drop(frame);
    drop(dec);
    drop(stream);
    return bmp;
}

void gfx_png(GfxSurface *, const void *data, DWORD len, int base,
             int x, int y, int size, float alpha)
{
    if (!data || base <= 0 || size <= 0 || alpha <= 0.0f) return;
    if (!g_png.bmp || g_png.data != data || g_png.base != base) {
        drop(g_png.bmp);
        g_png.bmp = load_png(data, len, base);
        g_png.data = data;
        g_png.base = base;
    }
    if (g_png.bmp) draw_bitmap(g_png.bmp, x, y, size, alpha);
}

/* ---- dev harness -------------------------------------------------------- */
#ifdef FREN_TESTS
bool gfx_read_pixels(GfxSurface *s, DWORD *out)
{
    ID2D1Bitmap1 *cpu = nullptr;
    D2D1_MAPPED_RECT m = {};
    if (!s->bmp) return false;
    HRESULT hr = gpu.ctx->CreateBitmap(D2D1::SizeU(s->w, s->h), nullptr, 0,
        D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)), &cpu);
    if (SUCCEEDED(hr)) hr = cpu->CopyFromBitmap(nullptr, s->bmp, nullptr);
    if (SUCCEEDED(hr)) hr = cpu->Map(D2D1_MAP_OPTIONS_READ, &m);
    if (SUCCEEDED(hr)) {
        for (int y = 0; y < s->h; y++)
            memcpy(out + (size_t)y * s->w, m.bits + (size_t)y * m.pitch, (size_t)s->w * 4);
        cpu->Unmap();
    }
    drop(cpu);
    return SUCCEEDED(hr);
}

void gfx_test_lose_device(void) { g_test_lost = true; }

void gfx_test_force_warp(bool on)
{
    g_test_warp = on;
    gpu_release();
}

const wchar_t *gfx_test_adapter(void)
{
    static DXGI_ADAPTER_DESC d;
    IDXGIAdapter *a = nullptr;
    if (!gpu_ready() || FAILED(gpu.dxgi->GetAdapter(&a))) return L"none";
    a->GetDesc(&d);
    drop(a);
    return d.Description;
}
#endif
