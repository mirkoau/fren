/*
 * window.c — fren main launcher window
 *
 * Drawn with Direct2D through gfx.h over an acrylic blur (undocumented
 * SetWindowCompositionAttribute). Painting happens only in WM_PAINT.
 */

#include "window.h"
#include "resource.h"
#include "calc.h"
#include "blocklist.h"
#include "frequent.h"
#include "sound.h"
#include "icon_loader.h"
#include "result_merge.h"
#include "gfx.h"
#include "file_search.h"
#include "file_search_worker.h"
#include "content_indexer.h"
#include "content_query.h"
#include "content_search.h"
#include "content_view.h"
#include "preview_window.h"
#include "window_draw.h"

#include <objbase.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wchar.h>
#include <string.h>
#include <stdio.h>
#include <time.h>

/* Cache key (and extraction source) for an entry's icon. */
static const wchar_t *entry_icon_key(const IndexEntry *e)
{
    return e->icon_src[0] ? e->icon_src : e->path;
}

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
 * glass).
 */
static bool window_is_opaque(const LauncherWindow *win)
{
    return win->color->opaque;
}

/* What the window is cleared to: the solid prime surface, or nothing at all (Glass) so
 * the acrylic shows. */
static DWORD window_bg(const LauncherWindow *win)
{
    return window_is_opaque(win) ? argb_from(win->color->prime, 0xFF) : 0;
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

/* Chip visibility helpers — forward-declared here so set_dropdown_visible (the
 * dropdown chokepoint, just below) can refresh the row. Defined far later. */
static void chips_update_visibility(LauncherWindow *win);
static void chips_hide(LauncherWindow *win);
static void sync_preview(LauncherWindow *win);
static void open_dropdown_now(LauncherWindow *win);

/* -----------------------------------------------------------------------
 * Results / search
 * --------------------------------------------------------------------- */

#define ICON_X              15    /* header icon slot */
#define ICON_Y              11
#define ICON_SIZE           48    /* also the size icons are extracted at */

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
    SetWindowPos(win->hwnd, NULL, 0, 0, PX(WINDOW_WIDTH), height,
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

/* Rows on screen at once; the rest of the list scrolls. */
static int visible_rows(const LauncherWindow *win)
{
    int most = win->fit_rows > 0 ? win->fit_rows : VISIBLE_RESULTS;
    return win->result_count < most ? win->result_count : most;
}

/* First visible row, once any scrolling in progress has ended. */
static int scroll_target(const LauncherWindow *win) { return (int)win->scroll_tween.to; }

static void start_list_motion(LauncherWindow *win)
{
    SetCoalescableTimer(win->hwnd, SELECT_TIMER_ID, MOTION_TICK, NULL, TIMERV_NO_COALESCING);
}

static void scroll_to(LauncherWindow *win, int top)
{
    if (top == scroll_target(win)) return;
    motion_to(&win->scroll_tween, (float)top, GetTickCount(), motion_duration(MOTION_SELECT_MS));
    start_list_motion(win);
    InvalidateRect(win->hwnd, NULL, FALSE);
}

/* The list changed: jumps to where the highlighted row shows. The thumb fades in once per
 * opening, not again for every keystroke. */
static void settle_scroll(LauncherWindow *win)
{
    int top = layout_scroll_to(scroll_target(win), win->selected, win->result_count, visible_rows(win));
    if (top != scroll_target(win)) win->scroll_tween = (MotionTween){ (float)top, (float)top, 0, 0 };
    if (!win->dropdown_visible) {
        win->bar_tween = (MotionTween){0};
    } else if (win->result_count > visible_rows(win) && win->bar_tween.to == 0.0f) {
        motion_to(&win->bar_tween, 1.0f, GetTickCount(), motion_duration(MOTION_FADE_IN_MS));
        start_list_motion(win);
    }
}

/* A user-driven selection move: the highlight slides there. */
static void highlight_row(LauncherWindow *win, int row)
{
    float from = highlight_pos(win);
    win->selected = row;
    win->selection_touched = true;
    win->select_tween = (MotionTween){ from, (float)row, GetTickCount(),
                                       motion_duration(MOTION_SELECT_MS) };
    start_list_motion(win);
    sound_play(SOUND_TICK);
    InvalidateRect(win->hwnd, NULL, TRUE);
    sync_preview(win);
}

static int dropdown_height(const LauncherWindow *win)
{
    if (win->dropdown_visible && win->content_mode && win->result_count == 0)
        return layout_status_height(win->dpi);
    return layout_window_height(win->dropdown_visible ? visible_rows(win) : 0, win->dpi);
}

static void set_dropdown_visible(LauncherWindow *win, bool visible)
{
    win->dropdown_visible = visible;
    settle_scroll(win);
    set_window_height(win, dropdown_height(win));
    InvalidateRect(win->hwnd, NULL, TRUE);
    sync_preview(win);
    chips_update_visibility(win);   /* dropdown open -> hide chips; close -> show */
}

/* Keyboard moves: wrap around, scroll along, and open a list that is still waiting to show. */
static void move_selection(LauncherWindow *win, int step)
{
    if (win->result_count == 0) return;
    if (!win->dropdown_visible) open_dropdown_now(win);
    int row = (win->selected + step + win->result_count) % win->result_count;
    scroll_to(win, layout_scroll_to(scroll_target(win), row, win->result_count, visible_rows(win)));
    highlight_row(win, row);
}

/* The wheel: the list moves and the highlight stays with the mouse, or at least on screen. */
static void scroll_list(LauncherWindow *win, int rows, int mouse_y)
{
    int visible = visible_rows(win), top = scroll_target(win) + rows;
    if (!win->dropdown_visible || !rows) return;
    if (top > win->result_count - visible) top = win->result_count - visible;
    if (top < 0) top = 0;
    scroll_to(win, top);
    int row = layout_row_at(mouse_y, win->result_count, visible, top * PX(RESULT_HEIGHT), win->dpi);
    if (row < 0) row = win->selected < top ? top : win->selected >= top + visible ? top + visible - 1 : win->selected;
    if (row != win->selected) highlight_row(win, row);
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

static void open_dropdown_now(LauncherWindow *win)
{
    KillTimer(win->hwnd, DROPDOWN_TIMER_ID);
    win->dropdown_timer = 0;
    set_dropdown_visible(win, true);
}

/* Decides whether/when the dropdown shows for the current result_count. */
static void settle_dropdown(LauncherWindow *win)
{
    KillTimer(win->hwnd, DROPDOWN_TIMER_ID);
    win->dropdown_timer = 0;

    if (win->result_count == 0 && !win->content_mode) {
        set_dropdown_visible(win, false);
    } else if (win->content_mode && !win->dropdown_visible) {
        set_dropdown_visible(win, true);
    } else if (win->dropdown_visible) {
        /* Already open — keep it open, just resize + repaint */
        settle_scroll(win);
        set_window_height(win, dropdown_height(win));
        InvalidateRect(win->hwnd, NULL, TRUE);
        sync_preview(win);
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

/* Rows whose icons are loaded ahead of the scroll. Requested last to first: the loader
 * serves the newest request first, so what is on screen comes before what isn't. */
#define ICON_AHEAD_ROWS     (2 * VISIBLE_RESULTS)

/* Makes room for a row at `at`, dropping the last one if the list is full. */
static void open_row(LauncherWindow *win, int at)
{
    if (win->result_count == MAX_RESULTS) win->result_count--;
    for (int i = win->result_count++; i > at; i--) {
        win->results[i] = win->results[i - 1];
        win->result_targets[i] = win->result_targets[i - 1];
    }
}

#define CONTENT_TIMER_ID    8     /* follows indexing while there are no matches yet */
#define CONTENT_POLL_MS     500
#define BROWSE_TIMER_ID     9
#define CONTENT_MIN_ALNUM   2
#define CONTENT_MIXED_ALNUM 3     /* without the '?' */

static void start_content_motion(LauncherWindow *win)
{
    SetCoalescableTimer(win->hwnd, BROWSE_TIMER_ID, MOTION_TICK, NULL, TIMERV_NO_COALESCING);
}

static bool content_motion_done(const LauncherWindow *win, DWORD now)
{
    return motion_done(&win->browse_tween, now) && motion_done(&win->line_tween, now) &&
           motion_done(&win->progress_tween, now) && motion_done(&win->tag_tween, now);
}

/* A different message replaces the old one: that leaves, then the new one arrives. */
static void set_content_line(LauncherWindow *win, ContentLine line)
{
    if (line == win->content_status) return;
    bool visible = win->dropdown_visible && win->result_count == 0;
    win->line_prev = win->content_status;
    win->content_status = line;
    win->line_tween = (MotionTween){ 0.0f, 1.0f, GetTickCount(),
        visible && win->line_prev != CONTENT_LINE_BLANK ? motion_duration(MOTION_TEXT_SWAP_MS) : 0 };
    win->progress_tween = (MotionTween){0};
    start_content_motion(win);
}

static void show_content_tag(LauncherWindow *win, bool show)
{
    motion_to(&win->tag_tween, show ? 1.0f : 0.0f, GetTickCount(),
              motion_duration(show ? MOTION_FADE_IN_MS : MOTION_FADE_OUT_MS));
    start_content_motion(win);
}

static void content_clear(LauncherWindow *win)
{
    KillTimer(win->hwnd, CONTENT_TIMER_ID);
    win->browse_tween = (MotionTween){0};
    content_result_free(win->content);
    win->content = NULL;
    win->content_gen++;
    win->browse_doc = -1;
    win->wheel_accum = 0;
}

static void drop_file_rows(LauncherWindow *win)
{
    free(win->file_set);
    win->file_set = NULL;
    win->file_gen++;
}

/* The header icon follows the confident match (-1 = fren logo). */
static void settle_icon(LauncherWindow *win)
{
    int heading = win->icon_anim_start_tick ? win->icon_anim_target : win->icon_shown;
    if (win->preview_entry_idx != heading) start_icon_anim(win, win->preview_entry_idx);
}

/* '?' mode: only documents, by their text. `rest` is the query after the '?'. */
static void update_content(LauncherWindow *win, const wchar_t *rest)
{
    static ContentQuery q;
    bool on = win->config && win->config->content_search;
    if (!win->content_mode) {
        win->content_mode = true;
        win->content_status = CONTENT_LINE_BLANK;
        show_content_tag(win, true);
        win->result_count = win->app_count = 0;
        win->selected = 0;
        drop_file_rows(win);
    }
    win->selection_touched = false;
    KillTimer(win->hwnd, CONTENT_TIMER_ID);
    if (!on || !content_query_parse(rest, CONTENT_MIN_ALNUM, &q)) {
        content_clear(win);
        set_content_line(win, on ? CONTENT_LINE_SHORT : CONTENT_LINE_OFF);
        win->result_count = 0;
        win->selected = 0;
    } else {
        content_search_submit(rest, ++win->content_gen, MAX_RESULTS, CONTENT_MIN_ALNUM);
    }
    settle_icon(win);
    settle_dropdown(win);
}

/* Nothing found: because there is nothing, or because the index isn't finished? */
static void content_show_empty(LauncherWindow *win)
{
    ContentStatus st;
    content_indexer_status(&st);
    bool busy = (st.state == CI_SCANNING || st.state == CI_INDEXING) && (st.first_run || st.total - st.done > 20);
    set_content_line(win, busy ? CONTENT_LINE_INDEXING : CONTENT_LINE_NONE);
    win->content_done = st.done;
    win->content_total = st.total;
    if (busy && st.total > 0) {
        motion_to(&win->progress_tween, (float)st.done / (float)st.total, GetTickCount(), motion_duration(MOTION_PROGRESS_MS));
        start_content_motion(win);
    }
    if (busy) SetTimer(win->hwnd, CONTENT_TIMER_ID, CONTENT_POLL_MS, NULL);
}

static void set_content_target(ResultTarget *t, const ContentDoc *d, int doc)
{
    wcscpy_s(t->path, MAX_PATH, d->path);
    wcscpy_s(t->name, 260, d->name);
    t->icon_src[0] = L'\0';
    t->type = INDEX_TYPE_FILE;
    t->doc = doc;
}

static void merge_result_tiers(LauncherWindow *win);

/* Takes the set. */
static void on_content_results(LauncherWindow *win, ContentResultSet *set)
{
    if (set->gen != win->content_gen) {
        content_result_free(set);
        return;
    }
    if (!win->content_mode) {
        content_result_free(win->content);
        win->content = set;
        for (int i = 0; i < set->count; i++) content_view_build_row(win, i);
        if (set->count > 0) merge_result_tiers(win);
        return;
    }
    wchar_t old_path[MAX_PATH] = L"";
    if (win->selection_touched && win->selected < win->result_count)
        wcscpy_s(old_path, MAX_PATH, win->result_targets[win->selected].path);
    uint32_t gen = win->content_gen;
    content_clear(win);
    win->content_gen = gen;
    win->content = set;
    win->result_count = set->count;
    win->selected = 0;
    for (int i = 0; i < win->result_count; i++) {
        ResultTarget *t = &win->result_targets[i];
        win->results[i] = (SearchResult){ .index = CONTENT_SENTINEL };
        set_content_target(t, &set->docs[i], i);
        content_view_build_row(win, i);
        if (old_path[0] && !_wcsicmp(old_path, t->path)) win->selected = i;
    }
    if (win->result_count == 0) content_show_empty(win);
    settle_dropdown(win);
}

/* The selected row's document, or NULL if the row isn't a text match. */
static ContentDoc *selected_doc(LauncherWindow *win)
{
    if (!win->content || win->selected >= win->result_count ||
        win->results[win->selected].index != CONTENT_SENTINEL) return NULL;
    return &win->content->docs[win->result_targets[win->selected].doc];
}

/* The preview shows exactly while the highlighted row is a visible text match. */
static void sync_preview(LauncherWindow *win)
{
    ContentDoc *d = win->dropdown_visible && !win->fading_out && IsWindowVisible(win->hwnd) ? selected_doc(win) : NULL;
    if (d) preview_window_show(win, d, dropdown_height(win));
    else if (!win->fading_out) preview_window_hide(false);   /* else it fades with the launcher */
}

static void browse_matches(LauncherWindow *win, int steps)
{
    ContentDoc *d = selected_doc(win);
    if (!d || d->match_count < 2 || !steps || !win->dropdown_visible) return;
    int doc = win->result_targets[win->selected].doc;
    win->content_prev = win->content_rows[doc];
    win->browse_doc = doc;
    d->current = content_browse(d->current, d->match_count, steps);
    content_view_build_row(win, doc);
    win->browse_tween = (MotionTween){ 0.0f, 1.0f, GetTickCount(), motion_duration(MOTION_BROWSE_MS) };
    start_content_motion(win);
    sound_play(SOUND_TICK);
    InvalidateRect(win->hwnd, NULL, FALSE);
    sync_preview(win);
}

static void update_results(LauncherWindow *win)
{
    const wchar_t *rest;

    win->scroll_tween = (MotionTween){0};

    /* Clear preview */
    win->has_preview      = false;
    win->preview[0]       = L'\0';
    win->preview_len      = 0;
    win->preview_entry_idx = -1;

    if (content_query_prefixed(win->query, &rest)) {
        update_content(win, rest);
        return;
    }
    if (win->content_mode) show_content_tag(win, false);
    win->content_mode = false;
    content_clear(win);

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
        int ahead = win->result_count < ICON_AHEAD_ROWS ? win->result_count : ICON_AHEAD_ROWS;
        for (int i = ahead - 1; i >= 0; i--)
            if (needs_icon[i]) {
                const ResultTarget *t = &win->result_targets[i];
                icon_loader_request(t->icon_src[0] ? t->icon_src : t->path, PX(ICON_SIZE));
            }

        /* Inject built-in "fren Settings" result where it ranks. It never goes above the
         * app that the autocomplete text and the header icon stand for. */
        int settings_score = search_score(win->query, L"fren Settings");
        if (settings_score > 0) {
            int at = win->preview_entry_idx >= 0 ? 1 : 0;
            while (at < win->result_count &&
                   (win->results[at].pinned || win->results[at].base_score >= settings_score ||
                    win->results[at].score >= settings_score)) at++;
            if (at < MAX_RESULTS) {
                open_row(win, at);
                win->results[at] = (SearchResult){ .index = SETTINGS_SENTINEL, .score = settings_score,
                                                   .base_score = settings_score };
            }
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

            open_row(win, 0);
            win->results[0] = (SearchResult){ .index = CALC_SENTINEL };
            win->selected   = 0;
        }
    }

    /* File tier: remember the app rows, drop the previous query's file rows and ask
     * the worker for this query. The merge happens when the answer arrives. */
    win->app_count = win->result_count;
    for (int i = 0; i < win->app_count; i++) {
        win->app_results[i] = win->results[i];
        win->app_targets[i] = win->result_targets[i];
    }
    drop_file_rows(win);
    win->selection_touched = false;
    if (win->query_len >= FILE_SEARCH_MIN_QUERY && win->config && win->config->index_files)
        file_search_submit(win->query, win->file_gen);
    static ContentQuery q;
    if (win->config && win->config->content_search && win->config->content_mixed &&
        content_query_parse(win->query, CONTENT_MIXED_ALNUM, &q))
        content_search_submit(win->query, win->content_gen, MAX_RESULTS, CONTENT_MIXED_ALNUM);

    settle_icon(win);
    settle_dropdown(win);
}

/* The merged row opens this, or NULL. */
static const wchar_t *merged_path(const LauncherWindow *win, const MergedRow *r)
{
    if (r->kind == MERGED_FILE) return win->file_set->rows[r->src].path;
    return win->app_results[r->src].index >= 0 ? win->app_targets[r->src].path : NULL;
}

/* Merges the file worker's rows and text matches into the snapshotted app rows (rules in
 * result_merge.h) and rebuilds results[]/result_targets[] from them. */
static void merge_result_tiers(LauncherWindow *win)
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
                          fs ? fs->rows : NULL, fs ? fs->count : 0,
                          MAX_RESULTS, rows);

    /* Identity of the highlighted row: a sentinel index, or a path. */
    int old_idx = 0;
    wchar_t old_path[MAX_PATH] = L"";
    if (win->selected >= 0 && win->selected < win->result_count) {
        old_idx = win->results[win->selected].index;
        if (old_idx >= 0 || old_idx == FILE_SENTINEL || old_idx == CONTENT_SENTINEL)
            wcsncpy_s(old_path, MAX_PATH, win->result_targets[win->selected].path, _TRUNCATE);
    }
    int old_selected = win->selected;

    if (win->content && win->content->count > 0) {
        const wchar_t *paths[MAX_RESULTS], *docs[MAX_RESULTS];
        bool keep[MAX_RESULTS];
        int n_docs = win->content->count < MAX_RESULTS ? win->content->count : MAX_RESULTS;
        for (int i = 0; i < n_docs; i++) docs[i] = win->content->docs[i].path;
        for (int i = 0; i < n; i++) {
            const SearchResult *a = rows[i].kind == MERGED_APP ? &win->app_results[rows[i].src] : NULL;
            paths[i] = merged_path(win, &rows[i]);
            keep[i] = i == 0 || (a && (a->pinned || a->index == CALC_SENTINEL)) ||
                      (win->selection_touched && (paths[i] ? !_wcsicmp(paths[i], old_path) : a && a->index == old_idx));
        }
        n = merge_content(rows, n, keep, paths, docs, n_docs, MAX_RESULTS);
    }

    int found = -1;
    for (int i = 0; i < n; i++) {
        SearchResult *r = &win->results[i];
        ResultTarget *t = &win->result_targets[i];
        if (rows[i].kind == MERGED_APP) {
            *r = win->app_results[rows[i].src];
            *t = win->app_targets[rows[i].src];
        } else if (rows[i].kind == MERGED_CONTENT) {
            *r = (SearchResult){ .index = CONTENT_SENTINEL };
            set_content_target(t, &win->content->docs[rows[i].src], rows[i].src);
        } else {
            const FileResult *f = &fs->rows[rows[i].src];
            r->index = FILE_SENTINEL;
            r->score = r->base_score = f->score;
            r->pinned = false;
            wcsncpy_s(t->path, MAX_PATH, f->path, _TRUNCATE);
            wcsncpy_s(t->name, 260, f->name, _TRUNCATE);
            t->icon_src[0] = L'\0';
            t->type = INDEX_TYPE_FILE;
        }
        bool same = (r->index == old_idx) &&
                    (r->index >= 0 || r->index == FILE_SENTINEL || r->index == CONTENT_SENTINEL
                         ? _wcsicmp(t->path, old_path) == 0 : true);
        if (same && found < 0 && win->result_count > 0) found = i;
    }
    for (int i = (n < ICON_AHEAD_ROWS ? n : ICON_AHEAD_ROWS) - 1; i >= 0; i--)
        if (rows[i].kind == MERGED_FILE && !icon_cache_contains(&win->icon_cache, win->result_targets[i].path))
            icon_loader_request(win->result_targets[i].path, PX(ICON_SIZE));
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

static void open_settings(void)
{
    /* The hidden message window owns the dialog. */
    HWND hMsg = FindWindowW(L"FrenMsg", NULL);
    if (hMsg) PostMessageW(hMsg, WM_COMMAND, IDM_SETTINGS, 0);
}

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
        open_settings();
        return;
    }

    if (entry_idx < 0 && entry_idx != FILE_SENTINEL && entry_idx != CONTENT_SENTINEL) return;
    /* Local copy: ShellExecuteW can pump messages, and an index-swap refresh
     * would rewrite result_targets mid-launch. */
    wchar_t path_copy[MAX_PATH];
    wcsncpy_s(path_copy, MAX_PATH, win->result_targets[win->selected].path, _TRUNCATE);
    int type = win->result_targets[win->selected].type;

    if (entry_idx == FILE_SENTINEL || entry_idx == CONTENT_SENTINEL) {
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
        _snwprintf(cmd, ARRAYSIZE(cmd),
                   L"/select,\"%s\"", path_copy);
        cmd[ARRAYSIZE(cmd) - 1] = L'\0';
        ShellExecuteW(NULL, L"open", L"explorer.exe", cmd, NULL, SW_SHOWNORMAL);
    }

    if (win->usage)
        usage_record_launch(win->usage, path_copy);

    /* Record (query, path) for absolute-pin memory. Skip built-in "fren Settings"
     * — that branch already returned above when entry_idx == -1. Text matches stay out:
     * their query describes the text, not the file. */
    if (win->query_memory && win->query[0] != L'\0' && entry_idx != CONTENT_SENTINEL)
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
 * Icon swap animation helpers
 * --------------------------------------------------------------------- */

#define ICON_ANIM_TIMER_ID  3
#define ICON_ANIM_INTERVAL  8     /* ms — target ~120 fps, halves vsync beat */

#define FADE_TIMER_ID       4
#define FADE_INTERVAL       8     /* ms per frame */

/* Layout — used by paint_window() */
#define TEXT_RIGHT_MARGIN   10
#define CURSOR_HEIGHT       28
#define RESULT_ICON_X       15
#define RESULT_ICON_SIZE    48
#define TYPE_LABEL_GAP      10    /* between name end and type label */
#define PILL_WIDTH_PAD      10    /* horizontal padding around Enter text */
#define PILL_HEIGHT         21
#define PILL_RIGHT_MARGIN   15
#define GROUP_DIVIDER_R    580    /* above the first text match below other rows */
#define SELECTION_INSET      7    /* left and right inset of the selection pill */
#define THUMB_WIDTH          3.0f /* scroll thumb, in the gap right of the selection pill */
#define THUMB_RIGHT          2.0f

/* --- Frequent-results chips --------------------------------------------- */
#define CHIP_ROW_GAP        18    /* px of wallpaper between bar bottom and row */
#define CHIP_GAP            10    /* px between adjacent chips */
#define CHIP_PAD_X          10
#define CHIP_PAD_Y           5
#define CHIP_ICON_SIZE      16
#define CHIP_ICON_NAME_GAP   5
#define CHIP_NAME_KEY_GAP   10
#define CHIP_KEY_PAD_X       5
#define CHIP_KEY_HEIGHT     16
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

/* Cached icon for an index entry, or NULL while the loader thread fetches it. */
static HICON window_entry_icon(LauncherWindow *win, const IndexEntry *e)
{
    const wchar_t *key = entry_icon_key(e);
    HICON icon = NULL;
    if (icon_cache_lookup(&win->icon_cache, key, &icon)) return icon;
    icon_loader_request(key, PX(ICON_SIZE));   /* row paints without an icon until WM_FREN_ICON_READY */
    return NULL;
}

/* The fren logo (embedded PNG), drawn at `size` inside the header icon slot. */
static void draw_logo(const LauncherWindow *win, GfxSurface *g, int x, int y, int size, float alpha)
{
    static const void *data;
    static DWORD len;
    if (!data) {
        HRSRC res = FindResourceW(win->hInstance, MAKEINTRESOURCEW(IDR_SEARCH_PNG), RT_RCDATA);
        HGLOBAL mem = res ? LoadResource(win->hInstance, res) : NULL;
        len = res ? SizeofResource(win->hInstance, res) : 0;
        data = mem ? LockResource(mem) : NULL;
    }
    gfx_png(g, data, len, PX(ICON_SIZE), x, y, size, alpha);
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

/* Vertical center of the (possibly sliding) selection highlight. */
static int highlight_y(const LauncherWindow *win)
{
    return row_top(win, 0) + PX(RESULT_HEIGHT) / 2
           + (int)(highlight_pos(win) * (float)PX(RESULT_HEIGHT) + 0.5f);
}

/* One icon of the header swap at weight w: fades and scales 0.25 -> 1 about the
 * slot centre. entry_idx -1 is the logo, also shown until an app's icon has loaded. */
static void draw_slot_icon(LauncherWindow *win, GfxSurface *g, int entry_idx, float w)
{
    int full = PX(ICON_SIZE);
    int size = (int)((float)full * (0.25f + 0.75f * w) + 0.5f);
    int x = PX(ICON_X) + (full - size) / 2;
    int y = PX(ICON_Y) + (full - size) / 2;
    HICON icon = NULL;
    if (entry_idx >= 0) {
        const Index *idx = indexer_lock_read(win->indexer);
        if (entry_idx < idx->count) icon = window_entry_icon(win, &idx->entries[entry_idx]);
        indexer_unlock_read(win->indexer);
    }
    if (icon) gfx_icon(g, icon, x, y, size, w);
    else if (entry_idx < 0 || !win->icon_anim_start_tick) draw_logo(win, g, x, y, size, w);
}

static void draw_icon_slot(LauncherWindow *win, GfxSurface *g)
{
    if (win->icon_anim_start_tick) {
        float out, in;
        icon_weights(win, &out, &in);
        draw_slot_icon(win, g, win->icon_shown, out);
        draw_slot_icon(win, g, win->icon_anim_target, in);
    } else {
        draw_slot_icon(win, g, win->icon_shown, 1.0f);
    }
}

/* Query (or placeholder), ghost autocomplete, and the blinking caret. */
static void draw_query(LauncherWindow *win, GfxSurface *g, int w)
{
    RECT r = { PX(TEXT_LEFT_MARGIN), 0, w - PX(TEXT_RIGHT_MARGIN), PX(WINDOW_HEIGHT_BASE) };
    bool show_ghost = win->query_len > 0 && win->has_preview && win->preview_len > 0;
    int query_px = (win->query_len > 0 && (show_ghost || win->cursor_visible || win->content_mode))
        ? gfx_text_width(FONT_NAME, win->query, win->query_len) : 0;

    if (win->query_len == 0) {
        gfx_text(g, FONT_NAME, L"Search anything...", 18, r, GFX_VCENTER,
                 ink(win, win->color->placeholder));
    } else {
        const wchar_t *rest = win->query;
        RECT q = r;
        if (win->content_mode && content_query_prefixed(win->query, &rest)) {
            int mark = (int)(rest - win->query);
            gfx_text(g, FONT_NAME, win->query, mark, r, GFX_VCENTER, ink(win, win->color->placeholder));
            q.left += gfx_text_width(FONT_NAME, win->query, mark);
        }
        gfx_text(g, FONT_NAME, rest, (int)wcslen(rest), q, GFX_VCENTER,
                 ink(win, win->color->query));
        if (show_ghost) {
            RECT ghost = r;
            ghost.left += query_px;
            gfx_text(g, FONT_NAME, win->preview, (int)wcslen(win->preview), ghost, GFX_VCENTER,
                     ink(win, win->color->ghost));
        }
    }

    if (motion_value(&win->tag_tween, GetTickCount()) > 0.0f)
        content_view_draw_tag(win, g, r.left + gfx_text_width(FONT_NAME, win->query, win->query_len));

    if (win->cursor_visible)
        gfx_fill_rect(g, r.left + query_px, (PX(WINDOW_HEIGHT_BASE) - PX(CURSOR_HEIGHT)) / 2,
                      dpi_hairline(win->dpi), PX(CURSOR_HEIGHT), ink(win, win->color->cursor));
}

#define FILE_LABEL_MIN      40   /* no folder text when there is less room than this */
#define FILE_ENTER_RESERVE  80   /* keeps a file row's folder text off the Enter pill */

void folder_label(GfxFont font, const wchar_t *path, int max_px, int min_px,
                         wchar_t *out, int cap)
{
    const wchar_t *sl = wcsrchr(path, L'\\');
    int len = sl ? (int)(sl - path) : 0;
    out[0] = L'\0';
    if (len == 2 && path[1] == L':') len = 3;
    if (len <= 0 || len >= cap - 2 || max_px < min_px) return;
    wmemcpy(out, path, (size_t)len);
    out[len] = L'\0';
    if (gfx_text_width(font, out, len) <= max_px) return;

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
        if (gfx_text_width(font, cut, head + 1 + tail) <= max_px) lo = keep;
        else hi = keep - 1;
    }
    int head = (lo + 1) / 2, tail = lo / 2;
    wmemcpy(out, path, (size_t)head);
    out[head] = L'\x2026';
    wmemcpy(out + head + 1, path + len - tail, (size_t)tail);
    out[head + 1 + tail] = L'\0';
}

/* Draws result row i. Caller holds the index read lock (idx). */
static void draw_result_row(LauncherWindow *win, GfxSurface *g, int w, const Index *idx, int i)
{
    int entry_idx = win->results[i].index;
    const wchar_t *display_name;
    const wchar_t *type_label;
    HICON display_icon = NULL;
    wchar_t file_label[MAX_PATH];
    bool is_file = false;

    if (entry_idx == CONTENT_SENTINEL) {
        content_view_draw_row(win, g, i);
        return;
    }
    if (entry_idx == FILE_SENTINEL) {
        const ResultTarget *t = &win->result_targets[i];
        display_name = t->name;
        type_label = L"";
        is_file = true;
        if (!icon_cache_lookup(&win->icon_cache, t->path, &display_icon)) {
            icon_loader_request(t->path, PX(ICON_SIZE));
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

    int row_y   = row_top(win, i);
    int row_mid = row_y + PX(RESULT_HEIGHT) / 2;
    int text_x  = PX(TEXT_LEFT_MARGIN), text_r = w - PX(TEXT_RIGHT_MARGIN);

    int icon_x = PX(RESULT_ICON_X), icon_size = PX(RESULT_ICON_SIZE);
    int icon_y = row_y + (PX(RESULT_HEIGHT) - icon_size) / 2;
    if (display_icon) {
        gfx_icon(g, display_icon, icon_x, icon_y, icon_size, 1.0f);
    } else if (entry_idx == CALC_SENTINEL) {
        /* No app icon — draw a muted '=' glyph as the calculator affordance. */
        RECT r = { icon_x, icon_y, icon_x + icon_size, icon_y + icon_size };
        gfx_text(g, FONT_NAME_BOLD, L"=", 1, r, GFX_CENTER | GFX_VCENTER,
                 ink(win, win->color->calc_glyph));
    }

    /* Selection only changes the color; weight stays constant to avoid layout shift. */
    int name_len = (int)wcslen(display_name);
    int ascent, descent;
    gfx_font_metrics(FONT_NAME, &ascent, &descent);
    int name_top = row_mid - ascent / 2 - descent / 2;
    int baseline = name_top + ascent;
    RECT name_r = { text_x, name_top, text_r, name_top + ascent + descent };
    gfx_text(g, FONT_NAME, display_name, name_len, name_r, 0,
             ink(win, i == win->selected ? win->color->name_active : win->color->name_inactive));

    /* type label — baseline-aligned with name */
    int type_x = text_x + gfx_text_width(FONT_NAME, display_name, name_len) + PX(TYPE_LABEL_GAP);
    if (is_file) {
        /* Secondary text = parent folder, middle-ellipsized; clear of the Enter pill. */
        folder_label(FONT_TYPE, win->result_targets[i].path,
                     text_r - PX(FILE_ENTER_RESERVE) - type_x, PX(FILE_LABEL_MIN),
                     file_label, MAX_PATH);
        type_label = file_label;
    }
    gfx_font_metrics(FONT_TYPE, &ascent, &descent);
    RECT type_r = { type_x, baseline - ascent, text_r, baseline + descent };
    gfx_text(g, FONT_TYPE, type_label, (int)wcslen(type_label), type_r, 0,
             ink(win, i == win->selected ? win->color->folder_active : win->color->type_label));
}

/* Enter-key hint pill: centered on the search bar when the dropdown is
 * hidden, otherwise on the selected row so the hint follows the selection. */
static void draw_enter_pill(LauncherWindow *win, GfxSurface *g, int w)
{
    int pill_w = gfx_text_width(FONT_ENTER, L"Enter", 5) + PX(PILL_WIDTH_PAD);
    int pill_h = PX(PILL_HEIGHT);
    int mid    = win->dropdown_visible ? highlight_y(win) : PX(WINDOW_HEIGHT_BASE) / 2;
    int x = w - PX(PILL_RIGHT_MARGIN) - pill_w, y = mid - pill_h / 2;
    float radius = PXF(win->shape->pill_radius);

    /* On the selection highlight the pill is a solid key in the window's own color
     * (Glass: its black prime). */
    if (win->dropdown_visible)
        gfx_fill_rrect(g, (float)x, (float)y, (float)pill_w, (float)pill_h, radius,
                       argb_from(win->color->prime, 0xFF));
    gfx_border(g, (float)x, (float)y, (float)pill_w, (float)pill_h, radius,
               win->color->pill_border, (float)dpi_hairline(win->dpi));

    RECT r = { x, y, x + pill_w, y + pill_h };
    gfx_text(g, FONT_ENTER, L"Enter", 5, r, GFX_CENTER | GFX_VCENTER,
             ink(win, win->color->pill_text));
}

/* Where in the list the visible rows are; only for lists that scroll. */
static void draw_scroll_thumb(const LauncherWindow *win, GfxSurface *g, int w)
{
    int visible = visible_rows(win), hidden = win->result_count - visible;
    if (hidden <= 0) return;
    DWORD c = win->color->scroll_thumb;
    DWORD alpha = (DWORD)((float)(c >> 24) * motion_value(&win->bar_tween, GetTickCount()) + 0.5f);
    float track = (float)(visible * PX(RESULT_HEIGHT)), h = track * (float)visible / (float)win->result_count;
    float at = (float)win->scroll_y / (float)(hidden * PX(RESULT_HEIGHT)), tw = PXF(THUMB_WIDTH);
    gfx_fill_rrect(g, (float)w - PXF(THUMB_RIGHT) - tw, (float)layout_row_top(0, win->dpi) + at * (track - h),
                   tw, h, tw / 2, alpha << 24 | (c & 0xFFFFFF));
}

static void draw_launcher(LauncherWindow *win, GfxSurface *g)
{
    int w = PX(WINDOW_WIDTH), row_h = PX(RESULT_HEIGHT);
    int visible = visible_rows(win), list_top = layout_row_top(0, win->dpi);
    RECT list = { 0, list_top, w, list_top + visible * row_h };
    /* Read once, so every part of the frame agrees on it. */
    win->scroll_y = (int)(motion_value(&win->scroll_tween, GetTickCount()) * (float)row_h + 0.5f);

    draw_icon_slot(win, g);
    draw_query(win, g, w);

    bool status = win->content_mode && win->result_count == 0;
    if (win->dropdown_visible && (win->result_count > 0 || status))
        gfx_fill_rect(g, PX(SEPARATOR_INSET), PX(WINDOW_HEIGHT_BASE),
                      w - 2 * PX(SEPARATOR_INSET), dpi_hairline(win->dpi),
                      ink(win, win->color->separator));
    if (win->dropdown_visible && status) content_view_draw_status(win, g);
    if (win->dropdown_visible && win->result_count > 0) {
        gfx_push_clip(g, list);
        gfx_fill_rrect(g, (float)PX(SELECTION_INSET),
                       (float)(highlight_y(win) - PX(RESULT_HEIGHT) / 2),
                       (float)(w - 2 * PX(SELECTION_INSET)), (float)PX(RESULT_HEIGHT),
                       PXF(win->shape->selection_radius), win->color->selection_fill);

        const Index *idx = indexer_lock_read(win->indexer);
        int last = (win->scroll_y + visible * row_h - 1) / row_h;
        for (int i = win->scroll_y / row_h; i <= last && i < win->result_count; i++) {
            draw_result_row(win, g, w, idx, i);
            if (i > 0 && win->results[i].index == CONTENT_SENTINEL && win->results[i - 1].index != CONTENT_SENTINEL)
                gfx_fill_rect(g, PX(TEXT_LEFT_MARGIN), row_top(win, i), PX(GROUP_DIVIDER_R - TEXT_LEFT_MARGIN),
                              dpi_hairline(win->dpi), win->color->group_divider);
        }
        indexer_unlock_read(win->indexer);
        draw_enter_pill(win, g, w);
        gfx_pop_clip(g);
        draw_scroll_thumb(win, g, w);
    }

    /* No window outline on any theme — the fill (or DWM-rounded edge) defines
     * the panel. */

    if (!win->dropdown_visible && win->result_count > 0)
        draw_enter_pill(win, g, w);
}

/* The surface always has the full dropdown height and the window clips it, so growing
 * and shrinking the window never reallocates it. */
static void paint_window(LauncherWindow *win)
{
    for (int attempt = 0; attempt < 2; attempt++) {
        if (!gfx_begin(win->surface, PX(WINDOW_WIDTH),
                       layout_window_height(VISIBLE_RESULTS, win->dpi), window_bg(win))) return;
        draw_launcher(win, win->surface);
        if (gfx_end(win->surface)) return;
    }
}

/* -----------------------------------------------------------------------
 * Frequent-results chips
 * --------------------------------------------------------------------- */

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

void window_apply_visual(const LauncherWindow *win, HWND h)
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

static void draw_chip(const FrenChip *chip, GfxSurface *g)
{
    const LauncherWindow *win = chip->win;
    int w = chip->width, h = PX(CHIP_HEIGHT);
    float radius = (win->shape->dwm_pref == THEME_DWMWCP_ROUND) ? PXF(8.0f) : 0.0f;

    /* Background, eased between rest and hot. No outline — the fill defines the chip,
     * matching the search bar. */
    DWORD now = GetTickCount();
    float hot = motion_value(&chip->hover, now);
    float down = motion_value(&chip->press, now);
    /* Press dips the pill to ~97%; the content stays put so it stays sharp. */
    float dx = down * 0.015f * (float)w, dy = PXF(down);
    gfx_fill_rrect(g, dx, dy, (float)w - 2 * dx, (float)h - 2 * dy, radius,
                   argb_lerp(win->color->chip_bg, win->color->chip_bg_hot, hot));

    int icon = PX(CHIP_ICON_SIZE);
    gfx_icon(g, chip->icon, PX(CHIP_PAD_X), (h - icon) / 2, icon, 1.0f);

    int name_x = PX(CHIP_PAD_X) + icon + PX(CHIP_ICON_NAME_GAP);
    RECT name_r = { name_x, 0, name_x + chip->name_area, h };
    gfx_text(g, FONT_CHIP, chip->name, (int)wcslen(chip->name), name_r,
             GFX_VCENTER | (chip->truncated ? GFX_FADE : 0),
             argb_lerp(win->color->chip_name, win->color->chip_name_hot, hot));

    /* key-hint: bordered rounded box + the slot number (Shift+N) */
    int key_w = gfx_text_width(FONT_ENTER, L"4", 1) + PX(CHIP_KEY_PAD_X) * 2;
    int key_h = PX(CHIP_KEY_HEIGHT);
    int key_x = name_r.right + PX(CHIP_NAME_KEY_GAP), key_y = (h - key_h) / 2;
    gfx_border(g, (float)key_x, (float)key_y, (float)key_w, (float)key_h,
               PXF(CHIP_KEY_RADIUS), win->color->chip_key_border, (float)dpi_hairline(win->dpi));
    wchar_t digit = (wchar_t)(L'1' + chip->slot);
    RECT key_r = { key_x, key_y, key_x + key_w, key_y + key_h };
    gfx_text(g, FONT_ENTER, &digit, 1, key_r, GFX_CENTER | GFX_VCENTER, win->color->chip_key_text);
}

static void paint_chip(FrenChip *chip)
{
    LauncherWindow *win = chip->win;
    for (int attempt = 0; attempt < 2; attempt++) {
        if (!gfx_begin(chip->surface, chip->width, PX(CHIP_HEIGHT), window_bg(win))) return;
        draw_chip(chip, chip->surface);
        if (gfx_end(chip->surface)) return;
    }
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
    case WM_DPICHANGED:
        return 0;                    /* the launcher re-lays out the row */
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;        /* a click never steals the launcher's focus */
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);   /* validate first: a lost device re-invalidates */
        if (chip) paint_chip(chip);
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

static void chip_drop_icon(FrenChip *c)
{
    if (!c->icon) return;
    gfx_icon_forget(c->icon);
    DestroyIcon(c->icon);
    c->icon = NULL;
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
            WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_LAYERED |
                WS_EX_NOREDIRECTIONBITMAP,
            CHIP_CLASS, L"", WS_POPUP,
            0, 0, 10, PX(CHIP_HEIGHT),
            win->hwnd, NULL, win->hInstance, c);
        if (!c->hwnd) continue;
        window_apply_visual(win, c->hwnd);
        c->surface = gfx_surface_create(c->hwnd);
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
        chip_drop_icon(c);
    }
    win->chip_count = 0;
}

static void chips_destroy(LauncherWindow *win)
{
    if (!win->chips_created) return;
    for (int i = 0; i < CHIP_MAX; i++) {
        chip_drop_icon(&win->chips[i]);
        gfx_surface_destroy(win->chips[i].surface);
        win->chips[i].surface = NULL;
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
    for (int i = 0; i < CHIP_MAX; i++) chip_drop_icon(&win->chips[i]);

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
        HICON src = icon_cache_get(&win->icon_cache, key, PX(ICON_SIZE));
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

    int digit_w = gfx_text_width(FONT_ENTER, L"4", 1);
    int key_w   = digit_w + PX(CHIP_KEY_PAD_X) * 2;

    RECT lr; GetWindowRect(win->hwnd, &lr);
    int y = lr.bottom + PX(CHIP_ROW_GAP);

    /* Measure every chip first so the row can be centered under the launcher. */
    int total = 0;
    for (int i = 0; i < win->chip_count; i++) {
        FrenChip *c = &win->chips[i];
        int npx = gfx_text_width(FONT_CHIP, c->name, (int)wcslen(c->name));
        c->truncated = npx > PX(CHIP_NAME_MAX);
        c->name_area = c->truncated ? PX(CHIP_NAME_MAX) : npx;
        c->width = PX(CHIP_PAD_X) * 2 + PX(CHIP_ICON_SIZE) + PX(CHIP_ICON_NAME_GAP)
                   + c->name_area + PX(CHIP_NAME_KEY_GAP) + key_w;
        total += c->width + (i ? PX(CHIP_GAP) : 0);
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
        MoveWindow(c->hwnd, x, y, c->width, PX(CHIP_HEIGHT), FALSE);
        SetLayeredWindowAttributes(c->hwnd, 0, a, LWA_ALPHA);
        ShowWindow(c->hwnd, SW_SHOWNOACTIVATE);
        InvalidateRect(c->hwnd, NULL, TRUE);
        x += c->width + PX(CHIP_GAP);
    }
    for (int i = win->chip_count; i < CHIP_MAX; i++)
        if (win->chips[i].hwnd) ShowWindow(win->chips[i].hwnd, SW_HIDE);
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

/* Icons are extracted at their drawn size, so a DPI change drops them. The caller
 * resizes and repaints. */
static void launcher_set_dpi(LauncherWindow *win, int dpi)
{
    if (win->dpi == dpi) return;
    win->dpi = dpi;
    icon_cache_free(&win->icon_cache);
}

static void launcher_place(LauncherWindow *win, HMONITOR mon, int height)
{
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(mon, &mi);
    POINT p = layout_launcher_pos(&mi.rcMonitor, win->dpi);
    /* Leave room for the full dropdown up front, so the bar never moves while typing. */
    win->fit_rows = layout_fit_rows(VISIBLE_RESULTS, mi.rcWork.bottom - mi.rcWork.top, win->dpi);
    p.y = layout_lift_y(p.y, layout_window_height(win->fit_rows, win->dpi), &mi.rcWork);
    SetWindowPos(win->hwnd, NULL, p.x, p.y, PX(WINDOW_WIDTH), height,
                 SWP_NOZORDER | SWP_NOACTIVATE);
}

/* The indexer swapped in a new index: every stored entry position (results,
 * header icon) may now name a different entry. Re-run the search, keep the
 * user's highlighted row by path, and snap the header icon without animating
 * from a position that no longer means anything. */
static void on_index_swapped(LauncherWindow *win)
{
    if (!IsWindowVisible(win->hwnd) || win->query_len == 0 || win->content_mode) return;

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
    settle_scroll(win);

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
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);   /* validate first: a lost device re-invalidates */
        paint_window(win);
        return 0;
    }

    case WM_FREN_ICON_READY: {
        IconLoadResult *r = (IconLoadResult *)lParam;
        if (!r) return 0;
        if (win && r->px == PX(ICON_SIZE)) {   /* else: requested before a DPI change */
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
        merge_result_tiers(win);
        return 0;
    }

    case WM_FREN_CONTENT_RESULTS:
        if (win && lParam) on_content_results(win, (ContentResultSet *)lParam);
        else content_result_free((ContentResultSet *)lParam);
        return 0;

    case WM_MOUSEWHEEL: {
        if (!win) break;
        win->wheel_accum += GET_WHEEL_DELTA_WPARAM(wParam);
        int steps = win->wheel_accum / WHEEL_DELTA;
        win->wheel_accum -= steps * WHEEL_DELTA;
        /* Down = further down the list. Shift, or a list with nothing to scroll: next match. */
        if (win->result_count > visible_rows(win) && !(GET_KEYSTATE_WPARAM(wParam) & MK_SHIFT)) {
            POINT p = { (int)(short)LOWORD(lParam), (int)(short)HIWORD(lParam) };
            ScreenToClient(hwnd, &p);
            scroll_list(win, -steps, p.y);
        } else {
            browse_matches(win, -steps);
        }
        return 0;
    }

    case WM_DPICHANGED: {
        if (!win || HIWORD(wParam) == win->dpi) return 0;   /* window_show already moved to it */
        launcher_set_dpi(win, HIWORD(wParam));
        stop_height_anim(win);
        launcher_place(win, MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST),
                       dropdown_height(win));
        InvalidateRect(hwnd, NULL, TRUE);
        sync_preview(win);
        chips_update_visibility(win);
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
            if (win->content_mode && win->result_count == 0) {
                if (win->content_status != CONTENT_LINE_OFF) return 0;   /* nothing to open yet */
                open_settings();
                window_hide(win);
                return 0;
            }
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
        case VK_LEFT:
        case VK_RIGHT:
            browse_matches(win, wParam == VK_LEFT ? -1 : 1);
            return 0;
        case VK_TAB:
            if (win->has_preview && win->preview_len > 0 && !win->selection_touched &&
                !(GetKeyState(VK_SHIFT) & 0x8000)) {
                /* Accept autocomplete: append preview to query */
                int space = MAX_QUERY_LEN - 1 - win->query_len;
                int copy = (win->preview_len < space) ? win->preview_len : space;
                wcsncpy(win->query + win->query_len, win->preview, copy);
                win->query_len += copy;
                win->query[win->query_len] = L'\0';
                update_results(win);
                return 0;
            }
            move_selection(win, GetKeyState(VK_SHIFT) & 0x8000 ? -1 : 1);
            return 0;
        case VK_DOWN:
            move_selection(win, 1);
            return 0;
        case VK_UP:
            move_selection(win, -1);
            return 0;
        }
        break;
    }

    case WM_MOUSEMOVE: {
        if (!win) break;
        /* Windows also sends this when a window opens or moves under a resting mouse; that
         * must not take the highlight from the keyboard. */
        POINT p = { (int)(short)LOWORD(lParam), (int)(short)HIWORD(lParam) }, at = p;
        ClientToScreen(hwnd, &at);
        if (at.x == win->mouse_at.x && at.y == win->mouse_at.y) return 0;
        win->mouse_at = at;
        if (win->result_count == 0) break;
        if (!win->dropdown_visible) open_dropdown_now(win);
        int i = layout_row_at(p.y, win->result_count, visible_rows(win),
                              scroll_target(win) * PX(RESULT_HEIGHT), win->dpi);
        if (i >= 0 && i != win->selected)
            highlight_row(win, i);
        return 0;
    }

    case WM_LBUTTONDOWN: {
        if (!win || win->result_count == 0 || !win->dropdown_visible) break;
        int i = layout_row_at((int)(short)HIWORD(lParam), win->result_count, visible_rows(win),
                              win->scroll_y, win->dpi);   /* the row seen under the mouse */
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
            DWORD now = GetTickCount();
            if (motion_done(&win->select_tween, now) && motion_done(&win->scroll_tween, now) &&
                motion_done(&win->bar_tween, now))
                KillTimer(hwnd, SELECT_TIMER_ID);
            InvalidateRect(hwnd, NULL, FALSE);
            UpdateWindow(hwnd);
        } else if (wParam == BROWSE_TIMER_ID) {
            if (content_motion_done(win, GetTickCount()))
                KillTimer(hwnd, BROWSE_TIMER_ID);
            InvalidateRect(hwnd, NULL, FALSE);
            UpdateWindow(hwnd);
        } else if (wParam == CONTENT_TIMER_ID) {
            const wchar_t *rest;
            if (win->content_mode && content_query_prefixed(win->query, &rest))
                content_search_submit(rest, ++win->content_gen, MAX_RESULTS, CONTENT_MIN_ALNUM);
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
            preview_window_set_alpha((BYTE)win->fade_alpha);
            if (done) {
                KillTimer(hwnd, FADE_TIMER_ID);
                win->fade_timer = 0;
                if (win->fading_out) {
                    ShowWindow(hwnd, SW_HIDE);
                    preview_window_hide(true);
                    content_clear(win);   /* up to 4 MB per document */
                    win->content_mode = false;
                    win->result_count = 0;
                    chips_hide(win);   /* row fades with the window, then drops */
                    win->fading_out = false;
                    gfx_trim();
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
    win->icon_cache.on_destroy = gfx_icon_forget;
    win->hInstance    = hInstance;
    win->indexer      = indexer;
    win->cursor_visible = true;
    win->browse_doc   = -1;

    /* The launcher opens on the primary monitor; window_show re-checks its DPI. */
    HMONITOR primary = MonitorFromPoint((POINT){ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
    launcher_set_dpi(win, (int)dpi_for_monitor(primary));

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
     * WS_EX_LAYERED     — only for SetLayeredWindowAttributes(LWA_ALPHA) fades, which
     *                     DWM composites along with the acrylic
     * WS_EX_NOREDIRECTIONBITMAP — all content comes from the gfx swap chain
     */
    win->hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_NOREDIRECTIONBITMAP,
        WINDOW_CLASS, L"fren",
        WS_POPUP,
        0, 0, PX(WINDOW_WIDTH), PX(WINDOW_HEIGHT_BASE),
        NULL, NULL, hInstance, win);

    if (!win->hwnd) return false;
    win->surface = gfx_surface_create(win->hwnd);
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
    preview_window_hide(true);
    drop_file_rows(win);          /* an in-flight reply carries the old file_gen: dropped */
    content_clear(win);
    win->content_mode     = false;
    win->line_tween = win->progress_tween = win->tag_tween = (MotionTween){0};
    KillTimer(win->hwnd, BROWSE_TIMER_ID);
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

    stop_height_anim(win);
    win->select_tween = win->scroll_tween = win->bar_tween = (MotionTween){0};
    GetCursorPos(&win->mouse_at);

    /* Set the DPI before moving, so the WM_DPICHANGED a cross-monitor move sends is a no-op. */
    HMONITOR mon = MonitorFromPoint((POINT){ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
    launcher_set_dpi(win, (int)dpi_for_monitor(mon));
    launcher_place(win, mon, PX(WINDOW_HEIGHT_BASE));
    apply_window_shape(win);

    /* Fade-in: start transparent if currently hidden, else continue from
     * the current alpha (reverses an in-progress fade-out). */
    if (win->fade_timer) {
        KillTimer(win->hwnd, FADE_TIMER_ID);
        win->fade_timer = 0;
    }
    if (!IsWindowVisible(win->hwnd)) {
        win->fade_alpha = 0;
        SetLayeredWindowAttributes(win->hwnd, 0, 0, LWA_ALPHA);
    }
    win->fading_out = false;

    SetWindowPos(win->hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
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
    KillTimer(win->hwnd, CONTENT_TIMER_ID);
    win->content_gen++;   /* what still arrives is dropped */

    if (win->fading_out) return;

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
    preview_window_destroy();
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
    preview_window_destroy();
    icon_cache_free(&win->icon_cache);
    drop_file_rows(win);
    content_clear(win);

    gfx_surface_destroy(win->surface);
    win->surface = NULL;

    if (win->hwnd) {
        indexer_set_notify(win->indexer, NULL, 0);
        DestroyWindow(win->hwnd);
        win->hwnd = NULL;
    }
}
