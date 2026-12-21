/*
 * window.c — fren main launcher window
 *
 * GDI + GDI+ (antialiased rounded rects), acrylic blur via undocumented
 * SetWindowCompositionAttribute, double-buffered WM_PAINT.
 */

#include "window.h"
#include "resource.h"
#include "calc.h"
#include "blocklist.h"
#include "frequent.h"
#include "sound.h"
#include "icon_loader.h"
#include "result_merge.h"
#include "file_search.h"
#include "file_search_worker.h"

#include <objbase.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wchar.h>
#include <string.h>
#include <stdio.h>
#include <time.h>

/* AlphaBlend — pull in wingdi.h declaration via pragma */
#pragma comment(lib, "msimg32.lib")

/* -----------------------------------------------------------------------
 * GDI+ flat API declarations (C-compatible, no C++ headers needed)
 * --------------------------------------------------------------------- */

typedef int GpStatus;
typedef void GpGraphics;
typedef void GpPath;
typedef void GpBrush;
typedef void GpPen;

typedef struct {
    UINT32 GdiplusVersion;
    void  *DebugEventCallback;
    BOOL   SuppressBackgroundThread;
    BOOL   SuppressExternalCodecs;
} GdiplusStartupInput;

#define SmoothingModeAntiAlias 4
#define FillModeAlternate      0
#define UnitPixel              2

GpStatus __stdcall GdiplusStartup(ULONG_PTR*, const GdiplusStartupInput*, void*);
void     __stdcall GdiplusShutdown(ULONG_PTR);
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
GpStatus __stdcall GdipDrawEllipse(GpGraphics*, GpPen*, float, float, float, float);
GpStatus __stdcall GdipDrawLine(GpGraphics*, GpPen*, float, float, float, float);

typedef void GpImage;
typedef void GpBitmap;
typedef int   InterpolationMode;
#define InterpolationModeHighQualityBicubic 7

GpStatus __stdcall GdipCreateBitmapFromStream(IStream*, GpBitmap**);
GpStatus __stdcall GdipDrawImageRectI(GpGraphics*, GpImage*, int, int, int, int);
GpStatus __stdcall GdipDisposeImage(GpImage*);
GpStatus __stdcall GdipSetInterpolationMode(GpGraphics*, InterpolationMode);

static ULONG_PTR gdip_token = 0;
/* Cache key (and extraction source) for an entry's icon. */
static const wchar_t *entry_icon_key(const IndexEntry *e)
{
    return e->icon_src[0] ? e->icon_src : e->path;
}

static GpBitmap *search_icon_bmp = NULL;

/* -----------------------------------------------------------------------
 * Acrylic blur (undocumented Win10/11 API)
 * --------------------------------------------------------------------- */

typedef enum {
    ACCENT_DISABLED                  = 0,
    ACCENT_ENABLE_GRADIENT           = 1,
    ACCENT_ENABLE_TRANSPARENTGRADIENT = 2,
    ACCENT_ENABLE_BLURBEHIND         = 3,
    ACCENT_ENABLE_ACRYLICBLURBEHIND  = 4
} ACCENT_STATE;

typedef struct {
    ACCENT_STATE AccentState;
    DWORD        AccentFlags;
    DWORD        GradientColor; /* AABBGGRR */
    DWORD        AnimationId;
} ACCENT_POLICY;

typedef struct {
    DWORD   Attrib;   /* 19 = WCA_ACCENT_POLICY */
    PVOID   pvData;
    SIZE_T  cbData;
} WINDOWCOMPOSITIONATTRIBDATA;

typedef BOOL (WINAPI *pfnSWCA)(HWND, WINDOWCOMPOSITIONATTRIBDATA *);
static pfnSWCA pSetWindowCompositionAttribute = NULL;

static void set_window_accent(HWND hwnd, ACCENT_STATE state, DWORD tint)
{
    if (!pSetWindowCompositionAttribute) {
        HMODULE hUser32 = GetModuleHandleW(L"user32.dll");
        if (hUser32)
            pSetWindowCompositionAttribute =
                (pfnSWCA)GetProcAddress(hUser32, "SetWindowCompositionAttribute");
    }
    if (!pSetWindowCompositionAttribute) return;

    ACCENT_POLICY accent;
    accent.AccentState   = state;
    accent.AccentFlags   = 0;
    accent.GradientColor = tint;
    accent.AnimationId   = 0;

    WINDOWCOMPOSITIONATTRIBDATA data;
    data.Attrib  = 19; /* WCA_ACCENT_POLICY */
    data.pvData  = &accent;
    data.cbData  = sizeof(accent);

    pSetWindowCompositionAttribute(hwnd, &data);
}

/*
 * Whether the window paints solid (no acrylic blur). Follows the COLOR theme
 * alone — the shape never overrides it. Cream/Charcoal are opaque; Glass is the
 * only translucent theme and stays acrylic (the user expects glass to look like
 * glass). The acrylic blur washes out GDI dark text, so dark text (Cream)
 * requires opaque.
 */
static bool window_is_opaque(const LauncherWindow *win)
{
    return win->color->opaque;
}

/* The color the window is actually cleared to. Opaque themes paint their solid
 * prime surface; translucent themes (Glass) clear to black so the acrylic blur
 * composites over it. The Enter pill primes its interior with this same color
 * so it always matches the window surface. */
static COLORREF window_bg_color(const LauncherWindow *win)
{
    return window_is_opaque(win) ? win->color->prime : RGB(0, 0, 0);
}

static void apply_acrylic(LauncherWindow *win)
{
    if (window_is_opaque(win))
        set_window_accent(win->hwnd, ACCENT_DISABLED, 0);
    else
        set_window_accent(win->hwnd, ACCENT_ENABLE_ACRYLICBLURBEHIND,
                          win->color->acrylic_tint);
}

/* -----------------------------------------------------------------------
 * Helpers
 * --------------------------------------------------------------------- */

static const wchar_t WINDOW_CLASS[] = L"FrenLauncher";

#define RESULT_ROW_TOP_PAD   9    /* gap above the first row and below the last */

static int calc_window_height(int result_count)
{
    if (result_count <= 0) return WINDOW_HEIGHT_BASE;
    return WINDOW_HEIGHT_BASE + RESULT_ROW_TOP_PAD
           + result_count * RESULT_HEIGHT + RESULT_ROW_TOP_PAD;
}

static float ease_out_quad(float t)
{
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    return 1.0f - (1.0f - t) * (1.0f - t);
}

/* Measure the pixel width of a string using a given font on a scratch DC. */
static int measure_text_width(HDC ref_dc, HFONT hFont,
                               const wchar_t *text, int len)
{
    HDC mdc = CreateCompatibleDC(ref_dc);
    if (!mdc) return 0;
    HFONT old = (HFONT)SelectObject(mdc, hFont);
    SIZE sz = {0, 0};
    GetTextExtentPoint32W(mdc, text, len, &sz);
    SelectObject(mdc, old);
    DeleteDC(mdc);
    return sz.cx;
}

/* Apply the active shape theme. DWM rounds the corners natively (ROUND ≈ 8px for
 * Default, DONOTROUND/square for Sharp) and the compositor antialiases them, so
 * Glass/Charcoal/Cream all get identical smooth corners. The radius is size-
 * independent, so this only needs to run when the shape theme changes. */
static void apply_window_shape(LauncherWindow *win)
{
    INT pref = win->shape->dwm_pref;
    DwmSetWindowAttribute(win->hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */,
                          &pref, sizeof(pref));
}

/* -----------------------------------------------------------------------
 * GDI+ antialiased drawing helpers
 * --------------------------------------------------------------------- */

static GpPath *make_round_rect_path(float x, float y, float w, float h, float r)
{
    GpPath *path = NULL;
    GdipCreatePath(FillModeAlternate, &path);
    if (!path) return NULL;
    if (r < 0.5f) {
        /* Square corners: arcs of diameter 0 degenerate, so add the edges. */
        GdipAddPathLine(path, x,     y,     x + w, y);
        GdipAddPathLine(path, x + w, y,     x + w, y + h);
        GdipAddPathLine(path, x + w, y + h, x,     y + h);
        GdipClosePathFigure(path);
        return path;
    }
    float d = r * 2;
    GdipAddPathArc(path, x, y, d, d, 180, 90);              /* top-left     */
    GdipAddPathArc(path, x + w - d, y, d, d, 270, 90);      /* top-right    */
    GdipAddPathArc(path, x + w - d, y + h - d, d, d, 0, 90);/* bottom-right */
    GdipAddPathArc(path, x, y + h - d, d, d, 90, 90);       /* bottom-left  */
    GdipClosePathFigure(path);
    return path;
}

/* COLORREF (0x00BBGGRR) -> opaque GDI+ ARGB (0xFFRRGGBB), for prime fills. */
static DWORD argb_opaque_from_colorref(COLORREF c)
{
    return 0xFF000000u | ((DWORD)GetRValue(c) << 16)
                       | ((DWORD)GetGValue(c) << 8)
                       |  (DWORD)GetBValue(c);
}

static void gdip_fill_round_rect(GpGraphics *g,
                                  float x, float y, float w, float h,
                                  float r, DWORD argb)
{
    GpPath *path = make_round_rect_path(x, y, w, h, r);
    if (!path) return;
    GpBrush *brush = NULL;
    GdipCreateSolidFill(argb, &brush);
    if (brush) {
        GdipFillPath(g, brush, path);
        GdipDeleteBrush(brush);
    }
    GdipDeletePath(path);
}

static void gdip_draw_round_rect(GpGraphics *g,
                                  float x, float y, float w, float h,
                                  float r, DWORD argb, float pen_width)
{
    GpPath *path = make_round_rect_path(x, y, w, h, r);
    if (!path) return;
    GpPen *pen = NULL;
    GdipCreatePen1(argb, pen_width, UnitPixel, &pen);
    if (pen) {
        GdipDrawPath(g, pen, path);
        GdipDeletePen(pen);
    }
    GdipDeletePath(path);
}

/* Chip visibility helpers — forward-declared here so set_dropdown_visible (the
 * dropdown chokepoint, just below) can refresh the row. Defined far later. */
static void chips_update_visibility(LauncherWindow *win);
static void chips_hide(LauncherWindow *win);

/* -----------------------------------------------------------------------
 * Results / search
 * --------------------------------------------------------------------- */

#define HEIGHT_TIMER_ID     5
#define CHIP_FADE_TIMER_ID  6
#define SELECT_TIMER_ID     7
#define MOTION_TICK         8   /* ms; all motion is time-based */

static void stop_height_anim(LauncherWindow *win)
{
    if (win->height_timer) KillTimer(win->hwnd, HEIGHT_TIMER_ID);
    win->height_timer = 0;
}

static void apply_height(LauncherWindow *win, int height)
{
    SetWindowPos(win->hwnd, NULL, 0, 0, WINDOW_WIDTH, height,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

/* Grows/shrinks the window toward `height`; rows are revealed by the clip.
 * A new target mid-flight continues from the current height. */
static void set_window_height(LauncherWindow *win, int height)
{
    RECT r;
    GetWindowRect(win->hwnd, &r);
    int current = r.bottom - r.top;
    if (win->height_timer && (int)win->height_tween.to == height) return;

    DWORD dur = motion_duration(height > current ? MOTION_OPEN_MS : MOTION_CLOSE_MS);
    if (current == height || !dur || !IsWindowVisible(win->hwnd)) {
        stop_height_anim(win);
        apply_height(win, height);
        return;
    }
    win->height_tween = (MotionTween){ (float)current, (float)height, GetTickCount(), dur };
    win->height_timer = SetCoalescableTimer(win->hwnd, HEIGHT_TIMER_ID, MOTION_TICK,
                                            NULL, TIMERV_NO_COALESCING);
}

/* Highlight position in rows. Anything that sets `selected` directly (new
 * results) snaps, because the tween no longer targets it. */
static float highlight_pos(const LauncherWindow *win)
{
    if ((int)win->select_tween.to != win->selected) return (float)win->selected;
    return motion_value(&win->select_tween, GetTickCount());
}

/* A user-driven selection move: the highlight slides there. */
static void select_row(LauncherWindow *win, int row)
{
    float from = highlight_pos(win);
    win->selected = row;
    win->selection_touched = true;
    win->select_tween = (MotionTween){ from, (float)row, GetTickCount(),
                                       motion_duration(MOTION_SELECT_MS) };
    SetCoalescableTimer(win->hwnd, SELECT_TIMER_ID, MOTION_TICK, NULL,
                        TIMERV_NO_COALESCING);
    sound_play(SOUND_TICK);
    InvalidateRect(win->hwnd, NULL, TRUE);
}

static void set_dropdown_visible(LauncherWindow *win, bool visible)
{
    win->dropdown_visible = visible;
    int height = visible ? calc_window_height(win->result_count)
                         : WINDOW_HEIGHT_BASE;
    set_window_height(win, height);
    InvalidateRect(win->hwnd, NULL, TRUE);
    chips_update_visibility(win);   /* dropdown open -> hide chips; close -> show */
}

#define DROPDOWN_TIMER_ID   2
#define DROPDOWN_DELAY_MS   1000
#define DROPDOWN_GRACE_MS   1000

/* Result sentinels (SETTINGS_/CALC_/FILE_SENTINEL) live in search.h. */

static void start_icon_anim(LauncherWindow *win, int target);

static void compute_preview(LauncherWindow *win, const wchar_t *name)
{
    int nlen = (int)wcslen(name);
    int qlen = win->query_len;

    if (qlen < 2 || qlen >= nlen) return;

    /* Check case-insensitive prefix match */
    bool is_prefix = true;
    for (int i = 0; i < qlen; i++) {
        if (towlower(win->query[i]) != towlower(name[i])) {
            is_prefix = false;
            break;
        }
    }

    if (!is_prefix) {
        /* Check typo prefix: edit distance of query vs name[0..qlen+2] */
        int check_len = qlen + 2;
        if (check_len > nlen) check_len = nlen;
        int dist = edit_distance(win->query, qlen, name, check_len, 2);
        if (dist > 2) return;
    }

    /* Store the ghost text (everything after query_len) */
    const wchar_t *tail = name + qlen;
    int tail_len = nlen - qlen;
    wcsncpy(win->preview, tail, MAX_QUERY_LEN - 1);
    win->preview[MAX_QUERY_LEN - 1] = L'\0';
    win->preview_len = tail_len;
    win->has_preview = true;
}

/* Decides whether/when the dropdown shows for the current result_count. */
static void settle_dropdown(LauncherWindow *win)
{
    KillTimer(win->hwnd, DROPDOWN_TIMER_ID);
    win->dropdown_timer = 0;

    if (win->result_count == 0) {
        set_dropdown_visible(win, false);
    } else if (win->dropdown_visible) {
        /* Already open — keep it open, just resize + repaint */
        set_window_height(win, calc_window_height(win->result_count));
        InvalidateRect(win->hwnd, NULL, TRUE);
    } else {
        /* Dropdown hidden — decide whether/when to show */
        bool past_grace = (win->typing_start_tick == 0) ||
                          (GetTickCount() - win->typing_start_tick >= DROPDOWN_GRACE_MS);

        if (!win->has_preview && past_grace) {
            /* Not confident and past grace — show now */
            set_dropdown_visible(win, true);
        } else {
            /* Confident or within grace — start idle timer */
            win->dropdown_timer = SetTimer(win->hwnd, DROPDOWN_TIMER_ID,
                                           DROPDOWN_DELAY_MS, NULL);
            InvalidateRect(win->hwnd, NULL, TRUE);
        }
    }
}

static void update_results(LauncherWindow *win)
{
    /* Clear preview */
    win->has_preview      = false;
    win->preview[0]       = L'\0';
    win->preview_len      = 0;
    win->preview_entry_idx = -1;

    if (win->query_len == 0) {
        win->result_count = 0;
        win->selected     = 0;
    } else {
        const Index *idx = indexer_lock_read(win->indexer);
        win->result_count = search_query(win->query,
                                         idx->entries, idx->keys,
                                         idx->path_slots, idx->path_size, idx->count,
                                         win->usage,
                                         win->query_memory,
                                         win->aliases,
                                         win->blocklist,
                                         win->results);

        bool needs_icon[MAX_RESULTS];
        for (int i = 0; i < win->result_count; i++) {
            const IndexEntry *e = &idx->entries[win->results[i].index];
            ResultTarget *t = &win->result_targets[i];
            wcsncpy_s(t->path, MAX_PATH, e->path, _TRUNCATE);
            wcsncpy_s(t->name, 260, e->name, _TRUNCATE);
            wcsncpy_s(t->icon_src, MAX_PATH, e->icon_src, _TRUNCATE);
            t->type = e->type;
            needs_icon[i] = !icon_cache_contains(&win->icon_cache, entry_icon_key(e));
        }

        /* Compute autocomplete preview from top result. Gate on base_score
         * reaching the word-boundary tier: below it (substring/subsequence/typo)
         * the top result is too loose, and its ghost text reads as a misleading
         * autocomplete. base_score is the pre-frecency tier signal, so a cold or
         * pinned entry can't sneak a weak match past the gate. */
        if (win->result_count > 0 && win->query_len >= 2 &&
            win->results[0].base_score >= SCORE_WORD_BOUNDARY) {
            int top_idx = win->results[0].index;
            if (top_idx >= 0 && top_idx < idx->count) {
                win->preview_entry_idx = top_idx;
                compute_preview(win, idx->entries[top_idx].name);
            }
        }

        indexer_unlock_read(win->indexer);
        win->selected = 0;

        /* Queue icons for uncached rows on the loader thread: shell extraction
         * can block, so it never runs on the UI thread or under the read lock. */
        for (int i = 0; i < win->result_count; i++)
            if (needs_icon[i]) {
                const ResultTarget *t = &win->result_targets[i];
                icon_loader_request(t->icon_src[0] ? t->icon_src : t->path);
            }

        /* Inject built-in "fren Settings" result */
        int settings_score = search_score(win->query, L"fren Settings");
        if (settings_score > 0 && win->result_count < MAX_RESULTS) {
            win->results[win->result_count].index = -1; /* sentinel */
            win->results[win->result_count].score = settings_score;
            win->results[win->result_count].base_score = settings_score;
            win->results[win->result_count].pinned = false;
            win->result_count++;
        }

        /* If no preview yet, check "fren Settings" as preview source. Same tier
         * gate — settings_score is a raw search_score, so compare it directly. */
        if (!win->has_preview && settings_score >= SCORE_WORD_BOUNDARY) {
            compute_preview(win, L"fren Settings");
            if (win->has_preview)
                win->preview_entry_idx = -1;
        }

        /* Math evaluator: if the query is a complete expression, pin the answer
         * on top as a calc row. Shown alongside app results so a rare false
         * positive never hides a real app. */
        double calc_value;
        if (calc_eval(win->query, &calc_value)) {
            calc_format(calc_value, win->calc_text,
                        (int)(sizeof(win->calc_text) / sizeof(wchar_t)));

            /* A math query must not autocomplete to an app name. */
            win->has_preview       = false;
            win->preview[0]        = L'\0';
            win->preview_len       = 0;
            win->preview_entry_idx = -1;

            /* Shift existing rows down by one; drop only the lowest row if full. */
            int keep = win->result_count;
            if (keep > MAX_RESULTS - 1)
                keep = MAX_RESULTS - 1;
            for (int i = keep; i > 0; i--) {
                win->results[i] = win->results[i - 1];
                win->result_targets[i] = win->result_targets[i - 1];
            }
            win->results[0].index      = CALC_SENTINEL;
            win->results[0].score      = 0;
            win->results[0].base_score = 0;
            win->results[0].pinned     = false;
            win->result_count          = keep + 1;
            win->selected              = 0;
        }
    }

    /* File tier: remember the app rows, drop the previous query's file rows and ask
     * the worker for this query. The merge happens when the answer arrives. */
    win->app_count = win->result_count;
    for (int i = 0; i < win->app_count; i++) {
        win->app_results[i] = win->results[i];
        win->app_targets[i] = win->result_targets[i];
    }
    free(win->file_set);
    win->file_set = NULL;
    win->file_gen++;
    win->selection_touched = false;
    if (win->query_len >= FILE_SEARCH_MIN_QUERY && win->config && win->config->index_files)
        file_search_submit(win->query, win->file_gen);

    /* Trigger icon animation if the confident match changed */
    {
        int target = win->preview_entry_idx; /* -1 = fren logo */
        int heading = win->icon_anim_start_tick ? win->icon_anim_target : win->icon_shown;
        if (target != heading) {
            start_icon_anim(win, target);
        }
    }

    settle_dropdown(win);
}

/* Merges the file worker's rows into the snapshotted app rows (rules in
 * result_merge.h) and rebuilds results[]/result_targets[] from them. */
static void merge_file_results(LauncherWindow *win)
{
    MergeAppInfo info[MAX_RESULTS];
    MergedRow rows[MAX_RESULTS];
    const FileResultSet *fs = win->file_set;

    for (int i = 0; i < win->app_count; i++) {
        bool real = win->app_results[i].index >= 0;
        info[i].path = real ? win->app_targets[i].path : NULL;
        info[i].icon_src = real ? win->app_targets[i].icon_src : NULL;
    }
    int n = merge_results(win->app_results, info, win->app_count,
                          fs ? fs->rows : NULL, fs ? fs->count : 0, rows);

    /* Identity of the highlighted row: a sentinel index, or a path. */
    int old_idx = 0;
    wchar_t old_path[MAX_PATH] = L"";
    if (win->selected >= 0 && win->selected < win->result_count) {
        old_idx = win->results[win->selected].index;
        if (old_idx >= 0 || old_idx == FILE_SENTINEL)
            wcsncpy_s(old_path, MAX_PATH, win->result_targets[win->selected].path, _TRUNCATE);
    }
    int old_selected = win->selected;

    int found = -1;
    for (int i = 0; i < n; i++) {
        SearchResult *r = &win->results[i];
        ResultTarget *t = &win->result_targets[i];
        if (rows[i].kind == MERGED_APP) {
            *r = win->app_results[rows[i].src];
            *t = win->app_targets[rows[i].src];
        } else {
            const FileResult *f = &fs->rows[rows[i].src];
            r->index = FILE_SENTINEL;
            r->score = r->base_score = f->score;
            r->pinned = false;
            wcsncpy_s(t->path, MAX_PATH, f->path, _TRUNCATE);
            wcsncpy_s(t->name, 260, f->name, _TRUNCATE);
            t->icon_src[0] = L'\0';
            t->type = INDEX_TYPE_FILE;
            if (!icon_cache_contains(&win->icon_cache, t->path))
                icon_loader_request(t->path);
        }
        bool same = (r->index == old_idx) &&
                    (r->index >= 0 || r->index == FILE_SENTINEL
                         ? _wcsicmp(t->path, old_path) == 0 : true);
        if (same && found < 0 && win->result_count > 0) found = i;
    }
    win->result_count = n;
    win->selected = merge_selection_after(win->selection_touched, found, old_selected, n);

    /* Don't re-arm a pending reveal timer for a late arrival. */
    if (win->dropdown_visible || win->dropdown_timer == 0)
        settle_dropdown(win);
    else
        InvalidateRect(win->hwnd, NULL, TRUE);
}

/* -----------------------------------------------------------------------
 * Execute
 * --------------------------------------------------------------------- */

static void execute_selected(LauncherWindow *win)
{
    if (win->result_count == 0) return;

    sound_play(SOUND_LAUNCH);

    int entry_idx = win->results[win->selected].index;

    /* Math-evaluator answer: copy the formatted result to the clipboard. No
     * usage / query-memory recording for calc rows. */
    if (entry_idx == CALC_SENTINEL) {
        if (OpenClipboard(win->hwnd)) {
            EmptyClipboard();
            size_t n = wcslen(win->calc_text) + 1;
            HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, n * sizeof(wchar_t));
            if (hMem) {
                wchar_t *dst = (wchar_t *)GlobalLock(hMem);
                if (dst) {
                    wmemcpy(dst, win->calc_text, n);
                    GlobalUnlock(hMem);
                    SetClipboardData(CF_UNICODETEXT, hMem);
                } else {
                    GlobalFree(hMem);
                }
            }
            CloseClipboard();
        }
        return;
    }

    /* Built-in "fren Settings" result */
    if (entry_idx == SETTINGS_SENTINEL) {
        /* Find the hidden message window and send IDM_SETTINGS */
        HWND hMsg = FindWindowW(L"FrenMsg", NULL);
        if (hMsg)
            PostMessageW(hMsg, WM_COMMAND, IDM_SETTINGS, 0);
        return;
    }

    if (entry_idx < 0 && entry_idx != FILE_SENTINEL) return;
    /* Local copy: ShellExecuteW can pump messages, and an index-swap refresh
     * would rewrite result_targets mid-launch. */
    wchar_t path_copy[MAX_PATH];
    wcsncpy_s(path_copy, MAX_PATH, win->result_targets[win->selected].path, _TRUNCATE);
    int type = win->result_targets[win->selected].type;

    if (entry_idx == FILE_SENTINEL) {
        /* Enter opens the file/folder; Ctrl+Enter reveals it in Explorer. */
        if (GetKeyState(VK_CONTROL) & 0x8000) {
            PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(path_copy);
            if (pidl) {
                SHOpenFolderAndSelectItems(pidl, 0, NULL, 0);
                ILFree(pidl);
            }
        } else {
            ShellExecuteW(NULL, L"open", path_copy, NULL, NULL, SW_SHOWNORMAL);
        }
    } else if (type == INDEX_TYPE_APP) {
        ShellExecuteW(NULL, L"open", path_copy, NULL, NULL, SW_SHOWNORMAL);
    } else {
        wchar_t cmd[MAX_PATH + 20];
        _snwprintf(cmd, sizeof(cmd) / sizeof(wchar_t),
                   L"/select,\"%s\"", path_copy);
        ShellExecuteW(NULL, L"open", L"explorer.exe", cmd, NULL, SW_SHOWNORMAL);
    }

    if (win->usage)
        usage_record_launch(win->usage, path_copy);

    /* Record (query, path) for absolute-pin memory. Skip built-in "fren Settings"
     * — that branch already returned above when entry_idx == -1. */
    if (win->query_memory && win->query[0] != L'\0')
        query_memory_record(win->query_memory, win->query, path_copy);
}

/* Ctrl+P / Ctrl+Shift+P: pin the highlighted result to the top for the current
 * query (or remove that explicit pin). Re-runs the search so the row moves. */
static void pin_selected(LauncherWindow *win, bool pin)
{
    if (!win->query_memory || win->result_count == 0 || win->query[0] == L'\0') return;

    int entry_idx = win->results[win->selected].index;
    if (entry_idx < 0 && entry_idx != FILE_SENTINEL) return;   /* settings/calc rows have no path; file rows can be pinned */

    const ResultTarget *t = &win->result_targets[win->selected];
    wchar_t path_copy[MAX_PATH];
    wcsncpy_s(path_copy, MAX_PATH, t->path, _TRUNCATE);

    if (pin) query_memory_pin(win->query_memory, win->query, path_copy);
    else     query_memory_unpin(win->query_memory, win->query, path_copy);
    sound_play(SOUND_CLICK);
    update_results(win);
}

/* Shift+Del on a highlighted result: hide that entry. Built-in/calc sentinels
 * (negative index) have no path and are skipped. The block filters at search
 * time, so re-running update_results drops the row immediately. */
static void block_selected(LauncherWindow *win)
{
    if (!win->blocklist || win->result_count == 0) return;

    int entry_idx = win->results[win->selected].index;
    if (entry_idx < 0) return;   /* SETTINGS_SENTINEL / CALC_SENTINEL */

    const ResultTarget *t = &win->result_targets[win->selected];
    if (blocklist_add(win->blocklist, t->path, t->name)) {
        blocklist_save(win->blocklist);
        update_results(win);   /* re-filters; resets selection; reflows dropdown */
    }
}

/* -----------------------------------------------------------------------
 * Painting (pure GDI, double-buffered)
 * --------------------------------------------------------------------- */

/*
 * Load search icon PNG from embedded resource into GDI+ bitmap.
 * Called once after GdiplusStartup.
 */
static void load_search_icon(HINSTANCE hInst)
{
    if (search_icon_bmp) return;

    HRSRC hRes = FindResourceW(hInst, MAKEINTRESOURCEW(IDR_SEARCH_PNG), RT_RCDATA);
    if (!hRes) return;
    HGLOBAL hMem = LoadResource(hInst, hRes);
    if (!hMem) return;
    void *data = LockResource(hMem);
    DWORD size = SizeofResource(hInst, hRes);
    if (!data || !size) return;

    HGLOBAL hBuf = GlobalAlloc(GMEM_MOVEABLE, size);
    if (!hBuf) return;
    void *buf = GlobalLock(hBuf);
    memcpy(buf, data, size);
    GlobalUnlock(hBuf);

    IStream *stream = NULL;
    if (SUCCEEDED(CreateStreamOnHGlobal(hBuf, TRUE, &stream))) {
        GdipCreateBitmapFromStream(stream, &search_icon_bmp);
        stream->lpVtbl->Release(stream);
    } else {
        GlobalFree(hBuf);
    }
}

static void draw_search_icon(GpGraphics *g, int x, int y, int size)
{
    if (!search_icon_bmp) return;
    GdipSetInterpolationMode(g, InterpolationModeHighQualityBicubic);
    GdipDrawImageRectI(g, (GpImage *)search_icon_bmp, x, y, size, size);
}

/* -----------------------------------------------------------------------
 * Icon swap animation helpers
 * --------------------------------------------------------------------- */

#define ICON_ANIM_TIMER_ID  3
#define ICON_ANIM_INTERVAL  8     /* ms — target ~120 fps, halves vsync beat */

#define FADE_TIMER_ID       4
#define FADE_INTERVAL       8     /* ms per frame */
#define ICON_X              15
#define ICON_Y              11
#define ICON_SIZE           48

/* Layout — used by paint_window() */
#define TEXT_LEFT_MARGIN    73
#define TEXT_RIGHT_MARGIN   10
#define CURSOR_HEIGHT       28
#define SEPARATOR_INSET     20
#define RESULT_ROW_VOFFSET   3    /* rows draw this far above their slot; see result_row_mid */
#define RESULT_ICON_X       15
#define RESULT_ICON_SIZE    48
#define TYPE_LABEL_GAP      10    /* px between name end and type label */
#define PILL_WIDTH_PAD      10    /* horizontal padding around Enter text */
#define PILL_HEIGHT         21
#define PILL_RIGHT_MARGIN   15
#define SELECTION_INSET     7.0f  /* left inset of selection pill */
#define SELECTION_HMARGIN   14    /* total horizontal margin (2 * inset) */

/* --- Frequent-results chips --------------------------------------------- */
#define CHIP_ROW_GAP        18    /* px of wallpaper between bar bottom and row */
#define CHIP_GAP            10    /* px between adjacent chips */
#define CHIP_PAD_X          10
#define CHIP_PAD_Y           5
#define CHIP_ICON_SIZE      16
#define CHIP_ICON_NAME_GAP   5
#define CHIP_NAME_KEY_GAP   10
#define CHIP_KEY_PAD_X       5
#define CHIP_KEY_PAD_Y       3
#define CHIP_KEY_RADIUS      4.0f
#define CHIP_HEIGHT         29    /* CHIP_PAD_Y*2 + 19 content */
/* Max name-box width before truncation. Tunable. The spec suggests sizing so
 * four max-width chips fit within WINDOW_WIDTH (~74px); 120 favors readability
 * since chips are independent popups not clipped to the launcher. */
#define CHIP_NAME_MAX      120
/* Hover highlight ease: hot_t glides 0<->1 over 250ms on pointer enter/exit.
 * Each chip is its own window, so the timer id is local to the chip's proc. */
#define CHIP_HOVER_TIMER_ID 7
#define CHIP_HOVER_INTERVAL 8     /* ms — ~120fps, matches the icon-swap anim */
#define CHIP_HOVER_DURATION 250   /* ms — total enter/exit length */
static const wchar_t CHIP_CLASS[] = L"FrenChip";

/* Draw an HICON with global alpha onto a DC via AlphaBlend. */
static void draw_hicon_alpha(HDC hdc, int x, int y, int size,
                             HICON icon, BYTE alpha)
{
    if (!icon || alpha == 0) return;
    if (alpha == 255) {
        DrawIconEx(hdc, x, y, icon, size, size, 0, NULL, DI_NORMAL);
        return;
    }

    HDC tmpDC = CreateCompatibleDC(hdc);
    BITMAPINFO bmi;
    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth       = size;
    bmi.bmiHeader.biHeight      = -size; /* top-down */
    bmi.bmiHeader.biPlanes      = 1;
    bmi.bmiHeader.biBitCount    = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void *bits = NULL;
    HBITMAP tmpBmp = CreateDIBSection(tmpDC, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
    HBITMAP oldBmp = (HBITMAP)SelectObject(tmpDC, tmpBmp);
    memset(bits, 0, size * size * 4);
    DrawIconEx(tmpDC, 0, 0, icon, size, size, 0, NULL, DI_NORMAL);

    BLENDFUNCTION bf;
    bf.BlendOp             = AC_SRC_OVER;
    bf.BlendFlags          = 0;
    bf.SourceConstantAlpha = alpha;
    bf.AlphaFormat         = AC_SRC_ALPHA;
    AlphaBlend(hdc, x, y, size, size, tmpDC, 0, 0, size, size, bf);

    SelectObject(tmpDC, oldBmp);
    DeleteObject(tmpBmp);
    DeleteDC(tmpDC);
}

/* Icon to draw for an index entry. Freshly-built entries carry a live HICON;
   entries loaded from the on-disk snapshot have icon == NULL and are rehydrated
   lazily (per visible row) via the UI-thread icon cache — never mutating the
   shared Index, so no race with the indexer swap. */
static HICON window_entry_icon(LauncherWindow *win, const IndexEntry *e)
{
    const wchar_t *key = entry_icon_key(e);
    HICON icon = NULL;
    if (icon_cache_lookup(&win->icon_cache, key, &icon)) return icon;
    icon_loader_request(key);   /* row paints without an icon until WM_FREN_ICON_READY */
    return NULL;
}

/* Draw the fren search-icon PNG with global alpha via a temp GDI+ surface. */
static void draw_search_icon_alpha(HDC hdc, int x, int y, int size, BYTE alpha)
{
    if (!search_icon_bmp || alpha == 0) return;

    HDC tmpDC = CreateCompatibleDC(hdc);
    BITMAPINFO bmi;
    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth       = size;
    bmi.bmiHeader.biHeight      = -size;
    bmi.bmiHeader.biPlanes      = 1;
    bmi.bmiHeader.biBitCount    = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void *bits = NULL;
    HBITMAP tmpBmp = CreateDIBSection(tmpDC, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
    HBITMAP oldBmp = (HBITMAP)SelectObject(tmpDC, tmpBmp);
    memset(bits, 0, size * size * 4);

    GpGraphics *tmpG = NULL;
    GdipCreateFromHDC(tmpDC, &tmpG);
    if (tmpG) {
        GdipSetInterpolationMode(tmpG, InterpolationModeHighQualityBicubic);
        GdipDrawImageRectI(tmpG, (GpImage *)search_icon_bmp, 0, 0, size, size);
        GdipDeleteGraphics(tmpG);
    }

    BLENDFUNCTION bf;
    bf.BlendOp             = AC_SRC_OVER;
    bf.BlendFlags          = 0;
    bf.SourceConstantAlpha = alpha;
    bf.AlphaFormat         = AC_SRC_ALPHA;
    AlphaBlend(hdc, x, y, size, size, tmpDC, 0, 0, size, size, bf);

    SelectObject(tmpDC, oldBmp);
    DeleteObject(tmpBmp);
    DeleteDC(tmpDC);
}

/* Current weights (0..1) of the outgoing and incoming header icons. */
static void icon_weights(const LauncherWindow *win, float *out, float *in)
{
    float t = motion_ease_in_out(motion_progress(win->icon_anim_start_tick,
                                                 MOTION_ICON_SWAP_MS, GetTickCount()));
    *out = win->icon_out_from * (1.0f - t);
    *in  = win->icon_in_from + (1.0f - win->icon_in_from) * t;
}

/* Starts (or redirects) the header icon swap. Mid-flight, the new swap starts
 * from the current weights so nothing jumps. */
static void start_icon_anim(LauncherWindow *win, int target)
{
    float out_from = 1.0f, in_from = 0.0f;
    if (win->icon_anim_start_tick) {
        float wo, wi;
        icon_weights(win, &wo, &wi);
        if (target == win->icon_shown) {            /* reversal */
            win->icon_shown = win->icon_anim_target;
            out_from = wi;
            in_from  = wo;
        } else if (wi >= wo) {                      /* keep the stronger one */
            win->icon_shown = win->icon_anim_target;
            out_from = wi;
        } else {
            out_from = wo;
        }
    }
    win->icon_anim_target = target;
    if (!motion_duration(MOTION_ICON_SWAP_MS)) {
        if (win->icon_anim_timer) KillTimer(win->hwnd, ICON_ANIM_TIMER_ID);
        win->icon_anim_timer = 0;
        win->icon_anim_start_tick = 0;
        win->icon_shown = target;
        InvalidateRect(win->hwnd, NULL, FALSE);
        return;
    }
    win->icon_out_from = out_from;
    win->icon_in_from  = in_from;
    DWORD tick = GetTickCount();
    win->icon_anim_start_tick = tick ? tick : 1; /* 0 reserved for "not animating" */
    win->icon_anim_timer  = SetCoalescableTimer(win->hwnd, ICON_ANIM_TIMER_ID,
                                                ICON_ANIM_INTERVAL, NULL,
                                                TIMERV_NO_COALESCING);
    InvalidateRect(win->hwnd, NULL, FALSE);
}

/* Drawn top of result row 0 (rows sit RESULT_ROW_VOFFSET above their slot). */
#define RESULT_ROWS_TOP (WINDOW_HEIGHT_BASE + RESULT_ROW_TOP_PAD - RESULT_ROW_VOFFSET)

/* Vertical center of result row i. Shared by the row painter and the Enter
 * pill that tracks the selection, so the two can't drift apart. */
static int result_row_mid(int i)
{
    return RESULT_ROWS_TOP + i * RESULT_HEIGHT + RESULT_HEIGHT / 2;
}

/* Vertical center of the (possibly sliding) selection highlight. */
static int highlight_y(const LauncherWindow *win)
{
    return result_row_mid(0) + (int)(highlight_pos(win) * RESULT_HEIGHT + 0.5f);
}

/* Result row under client y, or -1: the inverse of result_row_mid, so
 * hover/click bands line up exactly with the drawn rows. */
static int result_row_at_y(const LauncherWindow *win, int y)
{
    int rel = y - RESULT_ROWS_TOP;
    if (rel < 0) return -1;
    int i = rel / RESULT_HEIGHT;
    return i < win->result_count ? i : -1;
}

static void draw_line(HDC dc, int x0, int y0, int x1, int y1, COLORREF color)
{
    HPEN pen = CreatePen(PS_SOLID, 1, color);
    HPEN old = (HPEN)SelectObject(dc, pen);
    MoveToEx(dc, x0, y0, NULL);
    LineTo(dc, x1, y1);
    SelectObject(dc, old);
    DeleteObject(pen);
}

/* One icon of the header swap at weight w: fades and scales 0.25 -> 1 about the
 * slot centre. entry_idx -1 is the search glyph. */
static void draw_slot_icon(LauncherWindow *win, HDC dc, int entry_idx, float w)
{
    int size = (int)(ICON_SIZE * (0.25f + 0.75f * w) + 0.5f);
    int x = ICON_X + (ICON_SIZE - size) / 2;
    int y = ICON_Y + (ICON_SIZE - size) / 2;
    BYTE alpha = (BYTE)(255.0f * w + 0.5f);
    if (entry_idx == -1) {
        draw_search_icon_alpha(dc, x, y, size, alpha);
        return;
    }
    const Index *idx = indexer_lock_read(win->indexer);
    if (entry_idx >= 0 && entry_idx < idx->count)
        draw_hicon_alpha(dc, x, y, size,
                         window_entry_icon(win, &idx->entries[entry_idx]), alpha);
    indexer_unlock_read(win->indexer);
}

static void paint_icon_slot(LauncherWindow *win, HDC memDC, GpGraphics *g)
{
    int savedDC = SaveDC(memDC);
    IntersectClipRect(memDC, ICON_X, ICON_Y,
                      ICON_X + ICON_SIZE, ICON_Y + ICON_SIZE);

    if (win->icon_anim_start_tick) {
        float out, in;
        icon_weights(win, &out, &in);
        draw_slot_icon(win, memDC, win->icon_shown, out);
        draw_slot_icon(win, memDC, win->icon_anim_target, in);
    } else if (win->icon_shown == -1) {
        if (g) draw_search_icon(g, ICON_X, ICON_Y, ICON_SIZE);
    } else {
        const Index *idx = indexer_lock_read(win->indexer);
        if (win->icon_shown >= 0 && win->icon_shown < idx->count) {
            HICON ic = window_entry_icon(win, &idx->entries[win->icon_shown]);
            if (ic)
                DrawIconEx(memDC, ICON_X, ICON_Y, ic,
                           ICON_SIZE, ICON_SIZE, 0, NULL, DI_NORMAL);
            else if (g)
                draw_search_icon(g, ICON_X, ICON_Y, ICON_SIZE);
        }
        indexer_unlock_read(win->indexer);
    }

    RestoreDC(memDC, savedDC);
}

/* Query (or placeholder), ghost autocomplete, and the blinking caret. */
static void paint_query(LauncherWindow *win, HDC memDC, HDC hdc_screen, int w)
{
    RECT textRect = { TEXT_LEFT_MARGIN, 0, w - TEXT_RIGHT_MARGIN, WINDOW_HEIGHT_BASE };
    bool show_ghost = win->query_len > 0 && win->has_preview && win->preview_len > 0;
    int query_px = (win->query_len > 0 && (show_ghost || win->cursor_visible))
        ? measure_text_width(hdc_screen, win->hFontName, win->query, win->query_len)
        : 0;

    if (win->query_len == 0) {
        SelectObject(memDC, win->hFontPlaceholder);
        SetTextColor(memDC, win->color->placeholder);
        DrawTextW(memDC, L"Search anything...", -1, &textRect,
                  DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    } else {
        SelectObject(memDC, win->hFontName);
        SetTextColor(memDC, win->color->query);
        DrawTextW(memDC, win->query, win->query_len, &textRect,
                  DT_LEFT | DT_SINGLELINE | DT_VCENTER);

        if (show_ghost) {
            RECT ghostRect = textRect;
            ghostRect.left += query_px;
            SetTextColor(memDC, win->color->ghost);
            DrawTextW(memDC, win->preview, win->preview_len, &ghostRect,
                      DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        }
    }

    if (win->cursor_visible) {
        int cursor_x = TEXT_LEFT_MARGIN + query_px;
        int cy0 = (WINDOW_HEIGHT_BASE - CURSOR_HEIGHT) / 2;
        draw_line(memDC, cursor_x, cy0, cursor_x, cy0 + CURSOR_HEIGHT,
                  win->color->cursor);
    }
}

#define FILE_ENTER_RESERVE  80   /* keeps a file row's folder text off the Enter pill */

/* Parent folder of `path` (a drive root keeps its backslash), shortened in the
 * middle with an ellipsis to fit max_px; empty when there is no room. */
static void folder_label(HDC ref, HFONT font, const wchar_t *path, int max_px,
                         wchar_t *out, int cap)
{
    const wchar_t *sl = wcsrchr(path, L'\\');
    int len = sl ? (int)(sl - path) : 0;
    out[0] = L'\0';
    if (len == 2 && path[1] == L':') len = 3;
    if (len <= 0 || len >= cap - 2 || max_px < 40) return;
    wmemcpy(out, path, (size_t)len);
    out[len] = L'\0';
    if (measure_text_width(ref, font, out, len) <= max_px) return;

    /* Binary search the largest number of kept characters that fits. */
    wchar_t cut[MAX_PATH];
    int lo = 0, hi = len - 1;
    while (lo < hi) {
        int keep = (lo + hi + 1) / 2;
        int head = (keep + 1) / 2, tail = keep / 2;
        wmemcpy(cut, path, (size_t)head);
        cut[head] = L'\x2026';
        wmemcpy(cut + head + 1, path + len - tail, (size_t)tail);
        cut[head + 1 + tail] = L'\0';
        if (measure_text_width(ref, font, cut, head + 1 + tail) <= max_px) lo = keep;
        else hi = keep - 1;
    }
    int head = (lo + 1) / 2, tail = lo / 2;
    wmemcpy(out, path, (size_t)head);
    out[head] = L'\x2026';
    wmemcpy(out + head + 1, path + len - tail, (size_t)tail);
    out[head + 1 + tail] = L'\0';
}

/* Draws result row i. Caller holds the index read lock (idx). */
static void paint_result_row(LauncherWindow *win, HDC memDC, HDC hdc_screen,
                             GpGraphics *g, int w, const Index *idx, int i)
{
    int entry_idx = win->results[i].index;
    const wchar_t *display_name;
    const wchar_t *type_label;
    HICON display_icon = NULL;
    wchar_t file_label[MAX_PATH];
    bool is_file = false;

    if (entry_idx == FILE_SENTINEL) {
        const ResultTarget *t = &win->result_targets[i];
        display_name = t->name;
        type_label = L"";
        is_file = true;
        if (!icon_cache_lookup(&win->icon_cache, t->path, &display_icon)) {
            icon_loader_request(t->path);
            display_icon = NULL;
        }
    } else if (entry_idx == CALC_SENTINEL) {
        display_name = win->calc_text;
        type_label = L"Copy answer";
    } else if (entry_idx == SETTINGS_SENTINEL) {
        display_name = L"fren Settings";
        type_label = L"Built-in";
    } else if (entry_idx >= 0 && entry_idx < idx->count) {
        const IndexEntry *entry = &idx->entries[entry_idx];
        display_name = entry->name;
        display_icon = window_entry_icon(win, entry);
        type_label = (entry->type == INDEX_TYPE_APP) ? L"Application" : L"File";
    } else {
        return;
    }

    int row_mid = result_row_mid(i);
    int row_y   = row_mid - RESULT_HEIGHT / 2;   /* drawn top of the row */
    bool selected = (i == win->selected);

    int icon_y = row_y + (RESULT_HEIGHT - RESULT_ICON_SIZE) / 2;
    if (display_icon) {
        DrawIconEx(memDC, RESULT_ICON_X, icon_y, display_icon,
                   RESULT_ICON_SIZE, RESULT_ICON_SIZE, 0, NULL, DI_NORMAL);
    } else if (entry_idx == CALC_SENTINEL) {
        /* No app icon — draw a muted '=' glyph as the calculator affordance. */
        RECT glyphRect = { RESULT_ICON_X, icon_y,
                           RESULT_ICON_X + RESULT_ICON_SIZE,
                           icon_y + RESULT_ICON_SIZE };
        SelectObject(memDC, win->hFontNameBold);
        SetTextColor(memDC, win->color->calc_glyph);
        DrawTextW(memDC, L"=", -1, &glyphRect,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    /* Selection only changes opacity (80% → 100%); weight stays constant to
     * avoid layout shift. */
    SelectObject(memDC, win->hFontName);
    SetTextColor(memDC, selected ? win->color->name_active
                                 : win->color->name_inactive);

    TEXTMETRICW tmName;
    GetTextMetricsW(memDC, &tmName);
    int name_top = row_mid - tmName.tmAscent / 2 - tmName.tmDescent / 2;
    int name_baseline = name_top + tmName.tmAscent;

    RECT nameRect = { TEXT_LEFT_MARGIN, name_top,
                      w - TEXT_RIGHT_MARGIN, name_top + tmName.tmHeight };
    DrawTextW(memDC, display_name, -1, &nameRect, DT_LEFT | DT_SINGLELINE);

    /* type label — baseline-aligned with name */
    int name_px = measure_text_width(hdc_screen, win->hFontName, display_name,
                                     (int)wcslen(display_name));

    SelectObject(memDC, win->hFontType);
    SetTextColor(memDC, win->color->type_label);

    TEXTMETRICW tmType;
    GetTextMetricsW(memDC, &tmType);
    int type_top = name_baseline - tmType.tmAscent;

    if (is_file) {
        /* Secondary text = parent folder, middle-ellipsized; clear of the Enter pill. */
        int avail = w - TEXT_RIGHT_MARGIN - FILE_ENTER_RESERVE -
                    (TEXT_LEFT_MARGIN + name_px + TYPE_LABEL_GAP);
        folder_label(hdc_screen, win->hFontType, win->result_targets[i].path, avail,
                     file_label, MAX_PATH);
        type_label = file_label;
    }

    RECT typeRect = { TEXT_LEFT_MARGIN + name_px + TYPE_LABEL_GAP, type_top,
                      w - TEXT_RIGHT_MARGIN, type_top + tmType.tmHeight };
    DrawTextW(memDC, type_label, -1, &typeRect,
              DT_LEFT | DT_SINGLELINE | DT_VCENTER);
}

/* Enter-key hint pill: centered on the search bar when the dropdown is
 * hidden, otherwise on the selected row so the hint follows the selection. */
static void paint_enter_pill(LauncherWindow *win, HDC memDC, HDC hdc_screen,
                             GpGraphics *g, int w)
{
    const wchar_t *enter_text = L"Enter";
    int enter_len = 5;
    int text_w = measure_text_width(hdc_screen, win->hFontEnter,
                                    enter_text, enter_len);
    int pill_w = text_w + PILL_WIDTH_PAD;
    int pill_h = PILL_HEIGHT;

    int pill_center_y = win->dropdown_visible ? highlight_y(win)
                                              : WINDOW_HEIGHT_BASE / 2;
    int pill_x = w - PILL_RIGHT_MARGIN - pill_w;
    int pill_y = pill_center_y - pill_h / 2;

    /* Over a GDI+ fill (selection pill) the memDC alpha channel is
     * non-opaque, which makes ClearType render garbled. Prime the pill
     * interior with the opaque window background (rounded, matching the border) so
     * ClearType has a valid surface — this also gives the pill a
     * consistent look regardless of whether it sits on plain acrylic
     * or on the selection highlight. GDI+ fill with alpha=255 forces
     * the destination alpha to 255. */
    if (g && win->dropdown_visible) {
        gdip_fill_round_rect(g, (float)pill_x, (float)pill_y,
                             (float)pill_w, (float)pill_h,
                             win->shape->pill_radius,
                             argb_opaque_from_colorref(window_bg_color(win)));
    }

    if (g) {
        gdip_draw_round_rect(g, (float)pill_x + 0.5f, (float)pill_y + 0.5f,
                             (float)(pill_w - 1), (float)(pill_h - 1),
                             win->shape->pill_radius,
                             win->color->pill_border, 1.0f);
    }

    SelectObject(memDC, win->hFontEnter);
    SetTextColor(memDC, win->color->pill_text);

    RECT er = { pill_x, pill_y, pill_x + pill_w, pill_y + pill_h };
    DrawTextW(memDC, enter_text, enter_len, &er,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

static void paint_window(LauncherWindow *win, HDC hdc_screen)
{
    RECT rc;
    GetClientRect(win->hwnd, &rc);
    int w = rc.right;
    int h = rc.bottom;

    /* --- double buffer ------------------------------------------------ */
    HDC     memDC  = CreateCompatibleDC(hdc_screen);
    HBITMAP memBmp = CreateCompatibleBitmap(hdc_screen, w, h);
    HBITMAP oldBmp = (HBITMAP)SelectObject(memDC, memBmp);

    /* window_bg_color: acrylic (Glass) clears to black so the blur shows through;
     * opaque themes (Charcoal/Cream) clear to the solid prime surface. */
    HBRUSH clearBrush = CreateSolidBrush(window_bg_color(win));
    RECT   allRc      = {0, 0, w, h};
    FillRect(memDC, &allRc, clearBrush);
    DeleteObject(clearBrush);

    /* --- GDI+ graphics for antialiased drawing ----------------------- */
    GpGraphics *g = NULL;
    GdipCreateFromHDC(memDC, &g);
    if (g) GdipSetSmoothingMode(g, SmoothingModeAntiAlias);
    SetBkMode(memDC, TRANSPARENT);   /* every text helper below relies on it */

    paint_icon_slot(win, memDC, g);
    paint_query(win, memDC, hdc_screen, w);

    if (win->dropdown_visible) {
        if (win->result_count > 0)
            draw_line(memDC, SEPARATOR_INSET, WINDOW_HEIGHT_BASE,
                      w - SEPARATOR_INSET, WINDOW_HEIGHT_BASE,
                      win->color->separator);

        if (g && win->result_count > 0)
            gdip_fill_round_rect(g, SELECTION_INSET,
                                 (float)(highlight_y(win) - RESULT_HEIGHT / 2),
                                 (float)(w - SELECTION_HMARGIN),
                                 (float)RESULT_HEIGHT,
                                 win->shape->selection_radius,
                                 win->color->selection_fill);

        const Index *idx = indexer_lock_read(win->indexer);
        for (int i = 0; i < win->result_count; i++)
            paint_result_row(win, memDC, hdc_screen, g, w, idx, i);
        indexer_unlock_read(win->indexer);
    }

    /* No window outline on any theme — the fill (or DWM-rounded edge) defines
     * the panel; a stroke is no longer drawn. */

    if (win->result_count > 0)
        paint_enter_pill(win, memDC, hdc_screen, g, w);

    if (g) GdipDeleteGraphics(g);

    BitBlt(hdc_screen, 0, 0, w, h, memDC, 0, 0, SRCCOPY);

    SelectObject(memDC, oldBmp);
    DeleteObject(memBmp);
    DeleteDC(memDC);
}

/* -----------------------------------------------------------------------
 * Frequent-results chips
 * --------------------------------------------------------------------- */

/* Render `text` into a (w x h) box at (x,y) with true per-pixel alpha. Alpha is
 * synthesized from white-on-black glyph coverage (so it is independent of the
 * text color), scaled by global_alpha, recolored to `color`, premultiplied, and
 * AlphaBlended. With ramp=true the alpha additionally fades to 0 across the
 * right 40% of the box (the long-name mask). This avoids GDI SetTextColor
 * dropping the ARGB alpha, and works identically on light and dark themes. */
static void draw_text_alpha(HDC dst, int x, int y, int w, int h, HFONT font,
                            const wchar_t *text, COLORREF color,
                            int global_alpha, UINT dt_flags, bool ramp)
{
    if (w <= 0 || h <= 0) return;
    HDC dc = CreateCompatibleDC(dst);
    BITMAPINFO bmi;
    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth       = w;
    bmi.bmiHeader.biHeight      = -h;       /* top-down */
    bmi.bmiHeader.biPlanes      = 1;
    bmi.bmiHeader.biBitCount    = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void *bits = NULL;
    HBITMAP bmp = CreateDIBSection(dc, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
    HBITMAP oldb = (HBITMAP)SelectObject(dc, bmp);
    memset(bits, 0, (size_t)w * h * 4);     /* transparent black */

    SetBkMode(dc, TRANSPARENT);
    SelectObject(dc, font);
    SetTextColor(dc, RGB(255, 255, 255));   /* white coverage on black */
    RECT tr = { 0, 0, w, h };
    DrawTextW(dc, text, -1, &tr, dt_flags);

    int rampStart = ramp ? (w * 60) / 100 : w;
    int nr = GetRValue(color), ng = GetGValue(color), nb = GetBValue(color);
    unsigned char *base = (unsigned char *)bits;
    for (int row = 0; row < h; row++) {
        unsigned char *p = base + (size_t)row * w * 4;
        for (int col = 0; col < w; col++, p += 4) {
            int cov = p[0];                 /* B, G, R — grayscale-ish */
            if (p[1] > cov) cov = p[1];
            if (p[2] > cov) cov = p[2];
            int a = cov * global_alpha / 255;
            if (ramp && col >= rampStart) {
                int denom = w - rampStart; if (denom < 1) denom = 1;
                a = a * (255 - 255 * (col - rampStart) / denom) / 255;
            }
            p[0] = (unsigned char)(nb * a / 255);
            p[1] = (unsigned char)(ng * a / 255);
            p[2] = (unsigned char)(nr * a / 255);
            p[3] = (unsigned char)a;
        }
    }

    BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    AlphaBlend(dst, x, y, w, h, dc, 0, 0, w, h, bf);

    SelectObject(dc, oldb);
    DeleteObject(bmp);
    DeleteDC(dc);
}

/* ARGB (0xAARRGGBB) -> COLORREF / alpha for the per-pixel-alpha text path. */
static COLORREF argb_to_colorref(DWORD argb)
{
    return RGB((argb >> 16) & 0xFF, (argb >> 8) & 0xFF, argb & 0xFF);
}
static int argb_alpha(DWORD argb) { return (int)((argb >> 24) & 0xFF); }

/* Per-channel linear blend between two ARGB colors. t<=0 -> a, t>=1 -> b. */
static DWORD argb_lerp(DWORD a, DWORD b, float t)
{
    if (t <= 0.0f) return a;
    if (t >= 1.0f) return b;
    DWORD out = 0;
    for (int sh = 0; sh < 32; sh += 8) {
        int ca = (a >> sh) & 0xFF, cb = (b >> sh) & 0xFF;
        float v = ca + (cb - ca) * t;
        int   c = (int)(v + 0.5f);
        if (c < 0) c = 0; else if (c > 255) c = 255;
        out |= (DWORD)c << sh;
    }
    return out;
}

/* Retargets a chip's hover or press tween from wherever it is now. */
static void chip_animate(FrenChip *chip, MotionTween *tw, float target, DWORD ms)
{
    motion_to(tw, target, GetTickCount(), motion_duration(ms));
    if (!chip->anim_timer)
        chip->anim_timer = SetCoalescableTimer(chip->hwnd, CHIP_HOVER_TIMER_ID,
                                               CHIP_HOVER_INTERVAL, NULL,
                                               TIMERV_NO_COALESCING);
}

static void chip_apply_visual(LauncherWindow *win, HWND h)
{
    if (window_is_opaque(win))
        set_window_accent(h, ACCENT_DISABLED, 0);
    else
        set_window_accent(h, ACCENT_ENABLE_ACRYLICBLURBEHIND, win->color->acrylic_tint);
    INT pref = win->shape->dwm_pref;
    DwmSetWindowAttribute(h, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */,
                          &pref, sizeof(pref));
}

/* Open an app path and record the launch (frequent list self-reinforces).
 * Chips are always INDEX_TYPE_APP, so this opens the target directly; no
 * query-memory recording (there is no query). */
static void launch_path(LauncherWindow *win, const wchar_t *path)
{
    ShellExecuteW(NULL, L"open", path, NULL, NULL, SW_SHOWNORMAL);
    if (win->usage)
        usage_record_launch(win->usage, path);
}

static void chip_launch(FrenChip *chip)
{
    LauncherWindow *win = chip->win;
    if (chip->slot >= win->chip_count) return;   /* slot not currently populated */
    sound_play(SOUND_LAUNCH);
    wchar_t path[MAX_PATH];
    wcsncpy_s(path, MAX_PATH, chip->path, _TRUNCATE);
    launch_path(win, path);
    window_hide(win);
}

static void paint_chip(FrenChip *chip, HDC hdc_screen)
{
    LauncherWindow *win = chip->win;
    RECT rc; GetClientRect(chip->hwnd, &rc);
    int w = rc.right, h = rc.bottom;

    HDC     memDC  = CreateCompatibleDC(hdc_screen);
    HBITMAP memBmp = CreateCompatibleBitmap(hdc_screen, w, h);
    HBITMAP oldBmp = (HBITMAP)SelectObject(memDC, memBmp);

    /* Glass clears to black (acrylic composites over it); opaque themes clear
     * to their solid prime surface. Same rule as the launcher. */
    HBRUSH clearBrush = CreateSolidBrush(window_bg_color(win));
    RECT   allRc      = { 0, 0, w, h };
    FillRect(memDC, &allRc, clearBrush);
    DeleteObject(clearBrush);

    GpGraphics *g = NULL;
    GdipCreateFromHDC(memDC, &g);
    if (g) GdipSetSmoothingMode(g, SmoothingModeAntiAlias);

    float radius = (win->shape->dwm_pref == THEME_DWMWCP_ROUND) ? 8.0f : 0.0f;

    /* chip background, eased between rest and hot by hot_t. No outline — the
     * fill defines the chip, matching the search bar (no stroke is drawn). */
    DWORD now = GetTickCount();
    float hot = motion_value(&chip->hover, now);
    float down = motion_value(&chip->press, now);
    DWORD fill = argb_lerp(win->color->chip_bg, win->color->chip_bg_hot, hot);
    /* Press dips the pill to ~97%; the content stays put so it stays sharp. */
    float dx = down * 0.015f * (float)w, dy = down;
    if (g)
        gdip_fill_round_rect(g, dx, dy, (float)w - 2 * dx, (float)h - 2 * dy,
                             radius, fill);

    /* icon: 16x16, downscaled from the stored 48x48 HICON */
    if (chip->icon) {
        int icon_y = (h - CHIP_ICON_SIZE) / 2;
        DrawIconEx(memDC, CHIP_PAD_X, icon_y, chip->icon,
                   CHIP_ICON_SIZE, CHIP_ICON_SIZE, 0, NULL, DI_NORMAL);
    }

    int name_x = CHIP_PAD_X + CHIP_ICON_SIZE + CHIP_ICON_NAME_GAP;

    /* name — eased between the theme's chip_name (0.8 rest) and chip_name_hot */
    DWORD nameArgb = argb_lerp(win->color->chip_name, win->color->chip_name_hot,
                               hot);
    draw_text_alpha(memDC, name_x, 0, chip->name_area, h, win->hFontChip,
                    chip->name, argb_to_colorref(nameArgb), argb_alpha(nameArgb),
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX,
                    chip->truncated);

    /* key-hint: bordered rounded box + the slot number (Shift+N) */
    int digit_w = measure_text_width(hdc_screen, win->hFontEnter, L"4", 1);
    int key_w   = digit_w + CHIP_KEY_PAD_X * 2;
    int key_h   = 10 + CHIP_KEY_PAD_Y * 2;
    int key_x   = name_x + chip->name_area + CHIP_NAME_KEY_GAP;
    int key_y   = (h - key_h) / 2;
    if (g)
        gdip_draw_round_rect(g, (float)key_x + 0.5f, (float)key_y + 0.5f,
                             (float)(key_w - 1), (float)(key_h - 1),
                             CHIP_KEY_RADIUS, win->color->chip_key_border, 1.0f);

    wchar_t digit[2] = { (wchar_t)(L'1' + chip->slot), 0 };
    DWORD keyArgb = win->color->chip_key_text;
    draw_text_alpha(memDC, key_x, key_y, key_w, key_h, win->hFontEnter,
                    digit, argb_to_colorref(keyArgb), argb_alpha(keyArgb),
                    DT_CENTER | DT_VCENTER | DT_SINGLELINE, false);

    if (g) GdipDeleteGraphics(g);
    BitBlt(hdc_screen, 0, 0, w, h, memDC, 0, 0, SRCCOPY);
    SelectObject(memDC, oldBmp);
    DeleteObject(memBmp);
    DeleteDC(memDC);
}

static LRESULT CALLBACK chip_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    FrenChip *chip = (FrenChip *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_CREATE: {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lParam;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        return 0;
    }
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;        /* a click never steals the launcher's focus */
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        if (chip) paint_chip(chip, hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEMOVE:
        if (chip && !chip->hot) {
            chip->hot = true;
            chip_animate(chip, &chip->hover, 1.0f, MOTION_HOVER_IN_MS);
            sound_play(SOUND_TICK);
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
        }
        return 0;
    case WM_MOUSELEAVE:
        if (chip && chip->hot) {
            chip->hot = false;
            chip_animate(chip, &chip->hover, 0.0f, MOTION_HOVER_OUT_MS);
            chip_animate(chip, &chip->press, 0.0f, MOTION_RELEASE_MS);
        }
        return 0;
    case WM_TIMER:
        if (chip && wParam == CHIP_HOVER_TIMER_ID) {
            DWORD now = GetTickCount();
            if (motion_done(&chip->hover, now) && motion_done(&chip->press, now)) {
                KillTimer(hwnd, CHIP_HOVER_TIMER_ID);
                chip->anim_timer = 0;
            }
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        break;
    case WM_LBUTTONDOWN:
        if (chip) chip_animate(chip, &chip->press, 1.0f, MOTION_PRESS_MS);
        return 0;
    case WM_LBUTTONUP:
        if (chip) chip_animate(chip, &chip->press, 0.0f, MOTION_RELEASE_MS);
        if (chip) chip_launch(chip);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void chips_create(LauncherWindow *win)
{
    if (win->chips_created) return;
    for (int i = 0; i < CHIP_MAX; i++) {
        FrenChip *c = &win->chips[i];
        c->win  = win;
        c->slot = i;
        c->icon = NULL;
        c->hot  = false;
        c->hwnd = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_LAYERED,
            CHIP_CLASS, L"", WS_POPUP,
            0, 0, 10, CHIP_HEIGHT,
            win->hwnd, NULL, win->hInstance, c);
        if (c->hwnd) chip_apply_visual(win, c->hwnd);
    }
    win->chips_created = true;
}

static void chips_hide(LauncherWindow *win)
{
    if (!win->chips_created) return;
    if (win->chip_timer) KillTimer(win->hwnd, CHIP_FADE_TIMER_ID);
    win->chip_timer = 0;
    for (int i = 0; i < CHIP_MAX; i++) {
        FrenChip *c = &win->chips[i];
        if (c->hwnd) ShowWindow(c->hwnd, SW_HIDE);
        c->hot = false;
        /* Drop any in-flight hover ease so the chip reopens cleanly at rest. */
        if (c->anim_timer) { KillTimer(c->hwnd, CHIP_HOVER_TIMER_ID); c->anim_timer = 0; }
        c->hover = (MotionTween){0};
        c->press = (MotionTween){0};
        if (c->icon) {
            DestroyIcon(c->icon);
            c->icon = NULL;
        }
    }
    win->chip_count = 0;
}

static void chips_destroy(LauncherWindow *win)
{
    if (!win->chips_created) return;
    for (int i = 0; i < CHIP_MAX; i++) {
        if (win->chips[i].icon) {
            DestroyIcon(win->chips[i].icon);
            win->chips[i].icon = NULL;
        }
        if (win->chips[i].hwnd) {
            DestroyWindow(win->chips[i].hwnd);
            win->chips[i].hwnd = NULL;
        }
    }
    win->chips_created = false;
    win->chip_count = 0;
}

/* Build name/path/icon snapshot for the top <=4 frequent apps under a brief
 * indexer read lock; CopyIcon so the chip owns the handle independent of the
 * indexer's swap-and-destroy. Sets win->chip_count. */
static void chips_build_snapshot(LauncherWindow *win)
{
    for (int i = 0; i < CHIP_MAX; i++) {
        if (win->chips[i].icon) {
            DestroyIcon(win->chips[i].icon);
            win->chips[i].icon = NULL;
        }
    }

    int idxs[FREQUENT_MAX];
    const Index *idx = indexer_lock_read(win->indexer);
    int n = frequent_select(idx->entries, idx->count, win->usage,
                            (ULONGLONG)time(NULL), idxs);
    for (int i = 0; i < n; i++) {
        const IndexEntry *e = &idx->entries[idxs[i]];
        wcsncpy_s(win->chips[i].name, 260, e->name, _TRUNCATE);
        wcsncpy_s(win->chips[i].path, MAX_PATH, e->path, _TRUNCATE);
        /* The chip owns its own CopyIcon. Index-owned icons must be copied
           under the lock (a swap destroys them). */
        wcsncpy_s(win->chips[i].icon_src, MAX_PATH, e->icon_src, _TRUNCATE);
        win->chips[i].icon = NULL;
        win->chips[i].hot  = false;
        win->chips[i].hover = (MotionTween){0};
        win->chips[i].press = (MotionTween){0};
    }
    indexer_unlock_read(win->indexer);

    /* Snapshot entries loaded from disk have no icon; rehydrate outside the
       lock (shell icon extraction can block) so boot-time chips aren't blank. */
    for (int i = 0; i < n; i++) {
        if (win->chips[i].icon) continue;
        const wchar_t *key = win->chips[i].icon_src[0] ? win->chips[i].icon_src : win->chips[i].path;
        HICON src = icon_cache_get(&win->icon_cache, key);
        win->chips[i].icon = src ? CopyIcon(src) : NULL;
    }
    win->chip_count = n;
}

/* Apply a constant layered-window alpha to every populated chip so the row
 * fades in lockstep with the launcher (driven off the same FADE_TIMER tick). */
static void chips_set_alpha(LauncherWindow *win, BYTE alpha)
{
    if (!win->chips_created) return;
    for (int i = 0; i < win->chip_count; i++) {
        HWND h = win->chips[i].hwnd;
        if (h && IsWindowVisible(h))
            SetLayeredWindowAttributes(h, 0, alpha, LWA_ALPHA);
    }
}

static void chips_show(LauncherWindow *win)
{
    chips_create(win);
    bool was_shown = win->chip_count > 0;
    chips_build_snapshot(win);
    if (win->chip_count == 0) { chips_hide(win); return; }

    HDC ref = GetDC(NULL);
    int digit_w = measure_text_width(ref, win->hFontEnter, L"4", 1);
    int key_w   = digit_w + CHIP_KEY_PAD_X * 2;

    RECT lr; GetWindowRect(win->hwnd, &lr);
    int y = lr.bottom + CHIP_ROW_GAP;

    /* Measure every chip first so the row can be centered under the launcher. */
    int total = 0;
    for (int i = 0; i < win->chip_count; i++) {
        FrenChip *c = &win->chips[i];
        int npx = measure_text_width(ref, win->hFontChip, c->name,
                                     (int)wcslen(c->name));
        c->truncated = npx > CHIP_NAME_MAX;
        c->name_area = c->truncated ? CHIP_NAME_MAX : npx;
        c->width = CHIP_PAD_X * 2 + CHIP_ICON_SIZE + CHIP_ICON_NAME_GAP
                   + c->name_area + CHIP_NAME_KEY_GAP + key_w;
        total += c->width + (i ? CHIP_GAP : 0);
    }

    /* Centered under the launcher; start at the launcher's current fade alpha
     * when a fade is in flight (0 on first show) so the row fades in with it. */
    int x = lr.left + ((lr.right - lr.left) - total) / 2;
    /* With no window fade running, a row that was hidden fades in on its own. */
    if (!was_shown && !win->fade_timer) {
        win->chip_tween = (MotionTween){ 0.0f, 255.0f, GetTickCount(),
                                         motion_duration(MOTION_FADE_IN_MS) };
        win->chip_timer = SetTimer(win->hwnd, CHIP_FADE_TIMER_ID, MOTION_TICK, NULL);
    }
    BYTE a = win->fade_timer  ? (BYTE)win->fade_alpha
           : win->chip_timer  ? (BYTE)motion_value(&win->chip_tween, GetTickCount())
           : 255;
    for (int i = 0; i < win->chip_count; i++) {
        FrenChip *c = &win->chips[i];
        MoveWindow(c->hwnd, x, y, c->width, CHIP_HEIGHT, FALSE);
        SetLayeredWindowAttributes(c->hwnd, 0, a, LWA_ALPHA);
        ShowWindow(c->hwnd, SW_SHOWNOACTIVATE);
        InvalidateRect(c->hwnd, NULL, TRUE);
        x += c->width + CHIP_GAP;
    }
    for (int i = win->chip_count; i < CHIP_MAX; i++)
        if (win->chips[i].hwnd) ShowWindow(win->chips[i].hwnd, SW_HIDE);

    ReleaseDC(NULL, ref);
}

/* Central predicate: chips show iff the launcher is visible and not fading,
 * the feature is on, the dropdown is closed, and >=1 frequent app exists. */
static void chips_update_visibility(LauncherWindow *win)
{
    bool want = IsWindowVisible(win->hwnd) && !win->fading_out
                && win->config && win->config->show_popular
                && !win->dropdown_visible && !win->height_timer;
    if (want) chips_show(win);
    else      chips_hide(win);
}

void window_update_chips(LauncherWindow *win)
{
    chips_update_visibility(win);
}

/* -----------------------------------------------------------------------
 * Window procedure
 * --------------------------------------------------------------------- */

/* The indexer swapped in a new index: every stored entry position (results,
 * header icon) may now name a different entry. Re-run the search, keep the
 * user's highlighted row by path, and snap the header icon without animating
 * from a position that no longer means anything. */
static void on_index_swapped(LauncherWindow *win)
{
    if (!IsWindowVisible(win->hwnd) || win->query_len == 0) return;

    int  old_idx = (win->selected < win->result_count)
                   ? win->results[win->selected].index : 0;
    wchar_t old_path[MAX_PATH] = L"";
    if (old_idx >= 0 && win->selected < win->result_count)
        wcsncpy_s(old_path, MAX_PATH, win->result_targets[win->selected].path, _TRUNCATE);

    update_results(win);

    for (int i = 0; i < win->result_count; i++) {
        int idx = win->results[i].index;
        bool same = (old_idx < 0) ? (idx == old_idx)
                                  : (idx >= 0 && _wcsicmp(win->result_targets[i].path, old_path) == 0);
        if (same) { win->selected = i; break; }
    }

    if (win->icon_anim_timer) {
        KillTimer(win->hwnd, ICON_ANIM_TIMER_ID);
        win->icon_anim_timer = 0;
    }
    win->icon_anim_start_tick = 0;
    win->icon_shown = win->icon_anim_target = win->preview_entry_idx;
    InvalidateRect(win->hwnd, NULL, TRUE);
}

static LRESULT CALLBACK window_proc(HWND hwnd, UINT msg,
                                     WPARAM wParam, LPARAM lParam)
{
    LauncherWindow *win =
        (LauncherWindow *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

    switch (msg) {

    case WM_CREATE: {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lParam;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        return 0;
    }

    case WM_PAINT: {
        if (!win) break;
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        paint_window(win, hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_FREN_ICON_READY: {
        IconLoadResult *r = (IconLoadResult *)lParam;
        if (!r) return 0;
        if (win) {
            icon_cache_put(&win->icon_cache, r->path, r->icon);   /* takes the icon */
            if (IsWindowVisible(hwnd)) InvalidateRect(hwnd, NULL, FALSE);
        } else if (r->icon) {
            DestroyIcon(r->icon);
        }
        free(r);
        return 0;
    }

    case WM_FREN_FILE_RESULTS: {
        FileResultSet *set = (FileResultSet *)lParam;
        if (!set) return 0;
        if (!win || set->gen != win->file_gen || win->query_len == 0) {
            free(set);   /* answer to a superseded keystroke */
            return 0;
        }
        free(win->file_set);
        win->file_set = set;
        merge_file_results(win);
        return 0;
    }

    case WM_INDEX_SWAPPED:
        if (!win) break;
        on_index_swapped(win);
        return 0;

    case WM_ERASEBKGND:
        return 1; /* suppress default erase — we paint everything ourselves */

    case WM_CHAR: {
        if (!win) break;
        if (win->swallow_char) {         /* one-shot: drop a Shift+digit chord's symbol */
            win->swallow_char = false;
            return 0;
        }
        if (win->fading_out) return 0;   /* swallow chars synthesized during fade-out */
        wchar_t ch = (wchar_t)wParam;
        /* ignore control characters handled via WM_KEYDOWN */
        if (ch == L'\r' || ch == L'\n' || ch == L'\t' || ch == 27) break;
        /* Track when typing started (first printable char or backspace) */
        if (win->typing_start_tick == 0)
            win->typing_start_tick = GetTickCount();
        if (ch == L'\b' || ch == 0x7F) {   /* 0x7F = Ctrl+Backspace: delete a word */
            int n = win->query_len;
            if (n == 0) return 0;
            if (ch == 0x7F) {
                while (n > 0 && iswspace(win->query[n - 1])) n--;
                while (n > 0 && !iswspace(win->query[n - 1])) n--;
            } else {
                n--;
                /* Never strand half of a surrogate pair (emoji etc.). */
                if (n > 0 && IS_LOW_SURROGATE(win->query[n]) &&
                    IS_HIGH_SURROGATE(win->query[n - 1]))
                    n--;
            }
            win->query_len = n;
            win->query[n] = L'\0';
            update_results(win);
            return 0;
        }
        /* Keep surrogate pairs whole: a high surrogate needs room for its
         * partner, and a low surrogate is only valid right after one. */
        if (IS_HIGH_SURROGATE(ch) && win->query_len >= MAX_QUERY_LEN - 2) return 0;
        if (IS_LOW_SURROGATE(ch) &&
            (win->query_len == 0 || !IS_HIGH_SURROGATE(win->query[win->query_len - 1])))
            return 0;
        if (ch >= 32 && win->query_len < MAX_QUERY_LEN - 1) {
            win->query[win->query_len++] = ch;
            win->query[win->query_len]   = L'\0';
            update_results(win);
        }
        return 0;
    }

    case WM_KEYDOWN: {
        if (!win) break;
        /* Shift+1..4 launches a visible frequent chip — but only with an empty
         * box. The chips are the empty-state quick-launch row; they linger
         * (chip_count > 0) through the dropdown grace period after typing, so
         * gating on chip_count alone would hijack Shift+digit mid-query. With any
         * text present, Shift+digit must fall through to WM_CHAR and type its
         * symbol (e.g. " ) instead of launching an app. */
        if (win->query_len == 0 &&
            wParam >= '1' && wParam <= '4' &&
            (GetKeyState(VK_SHIFT) & 0x8000) && win->chip_count > 0) {
            int slot = (int)wParam - '1';
            if (slot < win->chip_count) {
                /* Drop the symbol this Shift+digit chord synthesizes. Set BEFORE
                 * launching: ShellExecuteW can pump the queued WM_CHAR before
                 * window_hide runs, so fading_out alone can't be relied on. */
                win->swallow_char = true;
                chip_launch(&win->chips[slot]);
                return 0;
            }
        }
        switch (wParam) {
        case VK_ESCAPE:
            window_hide(win);
            return 0;
        case VK_RETURN:
            execute_selected(win);
            window_hide(win);
            return 0;
        case VK_DELETE:
            /* Shift+Del hides the highlighted result (adds it to the blocklist). */
            if (GetKeyState(VK_SHIFT) & 0x8000)
                block_selected(win);
            return 0;
        case 'P':
            if (GetKeyState(VK_CONTROL) & 0x8000) {
                pin_selected(win, !(GetKeyState(VK_SHIFT) & 0x8000));
                return 0;
            }
            break;
        case VK_TAB:
            if (win->has_preview && win->preview_len > 0) {
                /* Accept autocomplete: append preview to query */
                int space = MAX_QUERY_LEN - 1 - win->query_len;
                int copy = (win->preview_len < space) ? win->preview_len : space;
                wcsncpy(win->query + win->query_len, win->preview, copy);
                win->query_len += copy;
                win->query[win->query_len] = L'\0';
                update_results(win);
                return 0;
            }
            /* fall through to cycle selection */
        case VK_DOWN:
            if (win->result_count > 0) {
                select_row(win, (win->selected + 1) % win->result_count);
            }
            return 0;
        case VK_UP:
            if (win->result_count > 0) {
                select_row(win, (win->selected - 1 + win->result_count) % win->result_count);
            }
            return 0;
        }
        break;
    }

    case WM_MOUSEMOVE: {
        if (!win || win->result_count == 0) break;
        if (!win->dropdown_visible) {
            KillTimer(hwnd, DROPDOWN_TIMER_ID);
            win->dropdown_timer = 0;
            set_dropdown_visible(win, true);
        }
        int i = result_row_at_y(win, (int)(short)HIWORD(lParam));
        if (i >= 0 && i != win->selected)
            select_row(win, i);
        return 0;
    }

    case WM_LBUTTONDOWN: {
        if (!win || win->result_count == 0 || !win->dropdown_visible) break;
        int i = result_row_at_y(win, (int)(short)HIWORD(lParam));
        if (i >= 0) {
            win->selected = i;
            execute_selected(win);
            window_hide(win);
        }
        return 0;
    }

    case WM_ACTIVATE:
        if (!win) break;
        if (LOWORD(wParam) == WA_INACTIVE)
            window_hide(win);
        return 0;

    case WM_TIMER:
        if (!win) break;
        if (wParam == 1) {
            win->cursor_visible = !win->cursor_visible;
            InvalidateRect(hwnd, NULL, TRUE);
        } else if (wParam == ICON_ANIM_TIMER_ID) {
            if (GetTickCount() - win->icon_anim_start_tick >= MOTION_ICON_SWAP_MS) {
                /* Animation complete */
                KillTimer(hwnd, ICON_ANIM_TIMER_ID);
                win->icon_anim_timer = 0;
                win->icon_anim_start_tick = 0;
                win->icon_shown = win->icon_anim_target;
            }
            /* Invalidate + paint synchronously so frame timing is driven by
             * this timer tick rather than whenever the queue drains WM_PAINT. */
            InvalidateRect(hwnd, NULL, FALSE);
            UpdateWindow(hwnd);
        } else if (wParam == DROPDOWN_TIMER_ID) {
            KillTimer(hwnd, DROPDOWN_TIMER_ID);
            win->dropdown_timer = 0;
            if (win->result_count > 0 && !win->dropdown_visible)
                set_dropdown_visible(win, true);
        } else if (wParam == HEIGHT_TIMER_ID) {
            DWORD now = GetTickCount();
            bool done = motion_done(&win->height_tween, now);
            apply_height(win, (int)(motion_value(&win->height_tween, now) + 0.5f));
            if (done) {
                stop_height_anim(win);
                chips_update_visibility(win);   /* chips wait for the panel to close */
            }
            InvalidateRect(hwnd, NULL, FALSE);
            UpdateWindow(hwnd);
        } else if (wParam == SELECT_TIMER_ID) {
            if (motion_done(&win->select_tween, GetTickCount()))
                KillTimer(hwnd, SELECT_TIMER_ID);
            InvalidateRect(hwnd, NULL, FALSE);
            UpdateWindow(hwnd);
        } else if (wParam == CHIP_FADE_TIMER_ID) {
            DWORD now = GetTickCount();
            if (!win->fade_timer)   /* a window fade owns the chips' alpha */
                chips_set_alpha(win, (BYTE)motion_value(&win->chip_tween, now));
            if (motion_done(&win->chip_tween, now)) {
                KillTimer(hwnd, CHIP_FADE_TIMER_ID);
                win->chip_timer = 0;
            }
        } else if (wParam == FADE_TIMER_ID) {
            DWORD now = GetTickCount();
            bool done = motion_done(&win->fade_tween, now);
            win->fade_alpha = (int)(motion_value(&win->fade_tween, now) + 0.5f);
            SetLayeredWindowAttributes(hwnd, 0, (BYTE)win->fade_alpha, LWA_ALPHA);
            chips_set_alpha(win, (BYTE)win->fade_alpha);
            if (done) {
                KillTimer(hwnd, FADE_TIMER_ID);
                win->fade_timer = 0;
                if (win->fading_out) {
                    ShowWindow(hwnd, SW_HIDE);
                    chips_hide(win);   /* row fades with the window, then drops */
                    win->fading_out = false;
                } else {
                    /* Drop WS_EX_LAYERED so ClearType subpixel AA works —
                     * layered windows force grayscale/color-fringed text.
                     * (Chips paint via per-pixel-alpha, so they stay layered.) */
                    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
                    if (ex & WS_EX_LAYERED)
                        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex & ~WS_EX_LAYERED);
                    InvalidateRect(hwnd, NULL, TRUE);
                }
            }
        }
        return 0;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

/* -----------------------------------------------------------------------
 * Public API
 * --------------------------------------------------------------------- */

bool window_create(LauncherWindow *win, HINSTANCE hInstance, Indexer *indexer)
{
    memset(win, 0, sizeof(LauncherWindow));
    icon_cache_init(&win->icon_cache);
    win->hInstance    = hInstance;
    win->indexer      = indexer;
    win->cursor_visible = true;

    /* GDI+ */
    if (!gdip_token) {
        GdiplusStartupInput input = { 1, NULL, FALSE, FALSE };
        GdiplusStartup(&gdip_token, &input, NULL);
    }
    load_search_icon(hInstance);

    /* fonts */
    win->hFontName = CreateFontW(
        -24, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

    win->hFontNameBold = CreateFontW(
        -24, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

    win->hFontType = CreateFontW(
        -12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

    win->hFontPlaceholder = CreateFontW(
        -24, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

    win->hFontEnter = CreateFontW(
        -10, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

    win->hFontChip = CreateFontW(
        -14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

    /* register window class */
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize        = sizeof(WNDCLASSEXW);
    wc.style         = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc   = window_proc;
    wc.hInstance     = hInstance;
    wc.hCursor       = LoadCursorW(NULL, IDC_ARROW);
    wc.lpszClassName = WINDOW_CLASS;
    RegisterClassExW(&wc);

    WNDCLASSEXW cc;
    memset(&cc, 0, sizeof(cc));
    cc.cbSize        = sizeof(WNDCLASSEXW);
    cc.lpfnWndProc   = chip_proc;
    cc.hInstance     = hInstance;
    cc.hCursor       = LoadCursorW(NULL, IDC_HAND);
    cc.lpszClassName = CHIP_CLASS;
    RegisterClassExW(&cc);

    /*
     * WS_EX_TOOLWINDOW  — no taskbar button
     * WS_EX_TOPMOST     — always on top
     * WS_EX_LAYERED is used only with SetLayeredWindowAttributes(LWA_ALPHA)
     * for fade-in/out — LWA_ALPHA is DWM-composited and preserves acrylic.
     */
    win->hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED,
        WINDOW_CLASS, L"fren",
        WS_POPUP,
        0, 0, WINDOW_WIDTH, WINDOW_HEIGHT_BASE,
        NULL, NULL, hInstance, win);

    if (!win->hwnd) return false;
    indexer_set_notify(indexer, win->hwnd, WM_INDEX_SWAPPED);

    /* Default to Glass/Default so paint paths have valid descriptors before
     * main.c applies the persisted theme via window_set_theme(). */
    win->color = theme_color(COLOR_THEME_GLASS);
    win->shape = theme_shape(SHAPE_THEME_DEFAULT);
    apply_acrylic(win);
    apply_window_shape(win);

    /* DWM drop shadow — extend frame by 1px so the compositor adds shadow */
    MARGINS margins = { 1, 1, 1, 1 };
    DwmExtendFrameIntoClientArea(win->hwnd, &margins);

    return true;
}

void window_show(LauncherWindow *win)
{
    /* Open blip only when actually coming from hidden (window_show is entered
     * from the hotkey only when not visible, but gate defensively). */
    if (!IsWindowVisible(win->hwnd))
        sound_play(SOUND_OPEN);

    /* reset state */
    win->query[0]         = L'\0';
    win->query_len        = 0;
    win->result_count     = 0;
    win->selected         = 0;
    win->app_count        = 0;
    free(win->file_set);          /* an in-flight reply carries the old file_gen: dropped */
    win->file_set         = NULL;
    win->file_gen++;
    win->cursor_visible   = true;
    win->preview[0]       = L'\0';
    win->preview_len      = 0;
    win->has_preview      = false;
    win->preview_entry_idx = -1;
    win->dropdown_visible  = false;
    win->typing_start_tick = 0;
    win->swallow_char      = false;
    win->icon_shown        = -1;
    win->icon_anim_target  = -1;
    win->icon_anim_start_tick = 0;
    if (win->dropdown_timer) {
        KillTimer(win->hwnd, DROPDOWN_TIMER_ID);
        win->dropdown_timer = 0;
    }
    if (win->icon_anim_timer) {
        KillTimer(win->hwnd, ICON_ANIM_TIMER_ID);
        win->icon_anim_timer = 0;
    }

    /* reset size */
    stop_height_anim(win);
    win->select_tween = (MotionTween){0};
    SetWindowPos(win->hwnd, NULL, 0, 0, WINDOW_WIDTH, WINDOW_HEIGHT_BASE,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    apply_window_shape(win);

    /* center horizontally, 36 % from top of primary monitor */
    int screen_w = GetSystemMetrics(SM_CXSCREEN);
    int screen_h = GetSystemMetrics(SM_CYSCREEN);
    int x        = (screen_w - WINDOW_WIDTH) / 2;
    int y        = (int)(screen_h * 0.36);

    /* Fade-in: start transparent if currently hidden, else continue from
     * the current alpha (reverses an in-progress fade-out). WS_EX_LAYERED
     * is dropped at the end of fade-in — re-enable it here if so. */
    if (win->fade_timer) {
        KillTimer(win->hwnd, FADE_TIMER_ID);
        win->fade_timer = 0;
    }
    LONG_PTR ex = GetWindowLongPtrW(win->hwnd, GWL_EXSTYLE);
    if (!(ex & WS_EX_LAYERED))
        SetWindowLongPtrW(win->hwnd, GWL_EXSTYLE, ex | WS_EX_LAYERED);
    if (!IsWindowVisible(win->hwnd)) {
        win->fade_alpha = 0;
        SetLayeredWindowAttributes(win->hwnd, 0, 0, LWA_ALPHA);
    }
    win->fading_out = false;

    SetWindowPos(win->hwnd, HWND_TOPMOST, x, y, 0, 0,
                 SWP_NOSIZE | SWP_SHOWWINDOW);
    SetForegroundWindow(win->hwnd);
    SetFocus(win->hwnd);

    win->fade_tween = (MotionTween){ (float)win->fade_alpha, 255.0f, GetTickCount(),
                                     motion_duration(MOTION_FADE_IN_MS) };
    win->fade_timer = SetTimer(win->hwnd, FADE_TIMER_ID, FADE_INTERVAL, NULL);
    win->cursor_timer = SetTimer(win->hwnd, 1, 500, NULL);
    InvalidateRect(win->hwnd, NULL, TRUE);
    chips_update_visibility(win);
}

void window_hide(LauncherWindow *win)
{
    if (!IsWindowVisible(win->hwnd)) return;

    /* The chip row fades out in lockstep with the window (driven by the
     * FADE_TIMER tick) and is hidden when the fade-out completes. */

    if (win->cursor_timer) {
        KillTimer(win->hwnd, win->cursor_timer);
        win->cursor_timer = 0;
    }
    if (win->dropdown_timer) {
        KillTimer(win->hwnd, DROPDOWN_TIMER_ID);
        win->dropdown_timer = 0;
    }
    if (win->icon_anim_timer) {
        KillTimer(win->hwnd, ICON_ANIM_TIMER_ID);
        win->icon_anim_timer = 0;
        win->icon_anim_start_tick = 0;
    }

    stop_height_anim(win);

    if (win->fading_out) return;

    /* Re-enable WS_EX_LAYERED (dropped at end of fade-in for ClearType) so
     * SetLayeredWindowAttributes works during the fade-out. */
    LONG_PTR ex = GetWindowLongPtrW(win->hwnd, GWL_EXSTYLE);
    if (!(ex & WS_EX_LAYERED)) {
        SetWindowLongPtrW(win->hwnd, GWL_EXSTYLE, ex | WS_EX_LAYERED);
        win->fade_alpha = 255;
        SetLayeredWindowAttributes(win->hwnd, 0, 255, LWA_ALPHA);
    }

    win->fading_out = true;
    win->fade_tween = (MotionTween){ (float)win->fade_alpha, 0.0f, GetTickCount(),
                                     motion_duration(MOTION_FADE_OUT_MS) };
    if (!win->fade_timer)
        win->fade_timer = SetTimer(win->hwnd, FADE_TIMER_ID, FADE_INTERVAL, NULL);
}

void window_set_theme(LauncherWindow *win, ColorThemeId color, ShapeThemeId shape)
{
    win->color = theme_color(color);
    win->shape = theme_shape(shape);
    apply_acrylic(win);
    apply_window_shape(win);
    chips_destroy(win);   /* recreate with new acrylic/corner on next show */
    InvalidateRect(win->hwnd, NULL, TRUE);
}

void window_toggle(LauncherWindow *win)
{
    if (window_is_visible(win))
        window_hide(win);
    else
        window_show(win);
}

bool window_is_visible(LauncherWindow *win)
{
    return IsWindowVisible(win->hwnd) ? true : false;
}

void window_destroy(LauncherWindow *win)
{
    window_hide(win);
    chips_destroy(win);
    icon_cache_free(&win->icon_cache);
    free(win->file_set);
    win->file_set = NULL;

    if (win->hFontName)        { DeleteObject(win->hFontName);        win->hFontName        = NULL; }
    if (win->hFontNameBold)    { DeleteObject(win->hFontNameBold);    win->hFontNameBold    = NULL; }
    if (win->hFontType)        { DeleteObject(win->hFontType);        win->hFontType        = NULL; }
    if (win->hFontPlaceholder) { DeleteObject(win->hFontPlaceholder); win->hFontPlaceholder = NULL; }
    if (win->hFontEnter)       { DeleteObject(win->hFontEnter);       win->hFontEnter       = NULL; }
    if (win->hFontChip)        { DeleteObject(win->hFontChip);        win->hFontChip        = NULL; }

    if (win->hwnd) {
        indexer_set_notify(win->indexer, NULL, 0);
        DestroyWindow(win->hwnd);
        win->hwnd = NULL;
    }

    if (gdip_token) {
        GdiplusShutdown(gdip_token);
        gdip_token = 0;
    }
}
