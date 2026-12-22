#ifndef FREN_DPI_H
#define FREN_DPI_H

#include <windows.h>
#include <stdbool.h>

/* Layout constants are written in logical px (96 DPI) and scaled where they are used.
 * At 96 DPI every function here is the identity. */
#define DPI_BASE 96

/* Logical -> device px, rounded to nearest (halves away from zero). */
static inline int dpi_px(int v, int dpi)
{
    int n = v * dpi;
    return (n >= 0 ? n + DPI_BASE / 2 : n - DPI_BASE / 2) / DPI_BASE;
}

/* Unrounded, for corner radii and other antialiased shapes. */
static inline float dpi_pxf(float v, int dpi) { return v * (float)dpi / DPI_BASE; }

/* Width of a 1px rule: whole device px (halves down), so it stays crisp. */
static inline int dpi_hairline(int dpi)
{
    int w = (dpi + DPI_BASE / 2 - 1) / DPI_BASE;
    return w < 1 ? 1 : w;
}

/* Re-scales a device px length measured at `from` DPI. */
static inline int dpi_rescale(int v, int from, int to) { return MulDiv(v, to, from); }

/* ---- launcher layout (logical constants, device px results) ------------- */
#define WINDOW_WIDTH        600
#define WINDOW_HEIGHT_BASE   70
#define RESULT_HEIGHT        62
#define RESULT_ROW_TOP_PAD    9   /* gap above the first row and below the last */
#define RESULT_ROW_VOFFSET    3   /* rows draw this far above their slot */
#define VISIBLE_RESULTS       4   /* rows on screen at once; longer lists scroll */

static inline int layout_window_height(int rows, int dpi)
{
    int h = dpi_px(WINDOW_HEIGHT_BASE, dpi);
    if (rows <= 0) return h;
    return h + 2 * dpi_px(RESULT_ROW_TOP_PAD, dpi) + rows * dpi_px(RESULT_HEIGHT, dpi);
}

/* Height with one status line below the bar instead of rows. */
#define STATUS_LINE_HEIGHT   40
static inline int layout_status_height(int dpi)
{
    return dpi_px(WINDOW_HEIGHT_BASE + STATUS_LINE_HEIGHT, dpi);
}

/* Drawn top of result row i of an unscrolled list. Shared by the painter and hit-testing, so hover/click
 * bands line up exactly with the drawn rows. */
static inline int layout_row_top(int i, int dpi)
{
    return dpi_px(WINDOW_HEIGHT_BASE, dpi) + dpi_px(RESULT_ROW_TOP_PAD, dpi)
           - dpi_px(RESULT_ROW_VOFFSET, dpi) + i * dpi_px(RESULT_HEIGHT, dpi);
}

/* Row under client y, or -1, with `visible` of `rows` showing and scrolled by scroll_y px. */
static inline int layout_row_at(int y, int rows, int visible, int scroll_y, int dpi)
{
    int rel = y - layout_row_top(0, dpi), h = dpi_px(RESULT_HEIGHT, dpi);
    if (rel < 0 || rel >= visible * h) return -1;
    int i = (rel + scroll_y) / h;
    return i < rows ? i : -1;
}

/* First visible row after scrolling from `top` just enough to show row `selected`. */
static inline int layout_scroll_to(int top, int selected, int rows, int visible)
{
    if (selected >= top + visible) top = selected - visible + 1;
    if (selected < top) top = selected;
    if (top > rows - visible) top = rows - visible;
    return top < 0 ? 0 : top;
}

/* Launcher position on a monitor: centred, 36 % from the top. */
static inline POINT layout_launcher_pos(const RECT *mon, int dpi)
{
    POINT p = { mon->left + (mon->right - mon->left - dpi_px(WINDOW_WIDTH, dpi)) / 2,
                mon->top + (int)((mon->bottom - mon->top) * 0.36) };
    return p;
}

/* Most rows (<= want, at least 1) whose window fits in avail_h device px. */
static inline int layout_fit_rows(int want, int avail_h, int dpi)
{
    while (want > 1 && layout_window_height(want, dpi) > avail_h) want--;
    return want;
}

/* Raises y just enough that a window of `height` ends inside the work area. */
static inline int layout_lift_y(int y, int height, const RECT *work)
{
    if (y + height > work->bottom) y = work->bottom - height;
    return y < work->top ? work->top : y;
}

/* ---- document preview beside the launcher -------------------------------- */
#define OVERLAY_WIDTH       300
#define OVERLAY_GAP          10
#define OVERLAY_HEIGHT_MIN  274

/* Right of the launcher, else left; false if neither fits. `height` is the launcher's. */
static inline bool layout_overlay_rect(const RECT *launcher, int height, const RECT *work, int dpi, RECT *out)
{
    int w = dpi_px(OVERLAY_WIDTH, dpi), gap = dpi_px(OVERLAY_GAP, dpi), h = dpi_px(OVERLAY_HEIGHT_MIN, dpi);
    if (height > h) h = height;
    if (h > work->bottom - work->top) h = work->bottom - work->top;
    int x = launcher->right + gap;
    if (x + w > work->right) x = launcher->left - gap - w;
    if (x < work->left) return false;
    int y = layout_lift_y(launcher->top, h, work);
    *out = (RECT){ x, y, x + w, y + h };
    return true;
}

UINT dpi_for_monitor(HMONITOR mon);

#endif /* FREN_DPI_H */
