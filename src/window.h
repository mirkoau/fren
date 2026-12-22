#ifndef WINDOW_H
#define WINDOW_H

#include <windows.h>
#include <stdbool.h>
#include "search.h"
#include "indexer.h"
#include "usage.h"
#include "query_memory.h"
#include "theme.h"
#include "icon_util.h"
#include "file_result.h"
#include "content_result.h"
#include "dpi.h"
#include "gfx.h"

typedef struct AliasData AliasData;
typedef struct BlockList BlockList;

#define MAX_QUERY_LEN       256
#define CHIP_MAX              4

typedef struct LauncherWindow LauncherWindow;

#include "motion.h"

/* What a result row launches/blocks, copied at search time. results[].index is
 * a position in the live index, which a background swap can reassign to a
 * different entry — acting on this snapshot keeps Enter/Shift+Del on exactly
 * the entry the search found. */
typedef struct {
    wchar_t path[MAX_PATH];
    wchar_t name[260];
    wchar_t icon_src[MAX_PATH];   /* IndexEntry.icon_src (empty = use path) */
    int     type;
    int     doc;                  /* CONTENT_SENTINEL rows: index in LauncherWindow.content */
} ResultTarget;

/* What the dropdown says in '?' mode while there are no rows. */
typedef enum { CONTENT_LINE_BLANK, CONTENT_LINE_OFF, CONTENT_LINE_SHORT, CONTENT_LINE_INDEXING, CONTENT_LINE_NONE } ContentLine;

/* One frequent-results chip = one owned WS_POPUP child window. The snapshot
 * (name/path/icon) is copied under the indexer read lock at show time; `icon`
 * is an owned CopyIcon, DestroyIcon'd on hide/rebuild. */
typedef struct {
    HWND     hwnd;
    GfxSurface *surface;
    LauncherWindow *win;     /* back-pointer (GWLP_USERDATA points here) */
    int      slot;           /* 0..3 */
    wchar_t  name[260];
    wchar_t  path[MAX_PATH];
    wchar_t  icon_src[MAX_PATH];   /* IndexEntry.icon_src (empty = use path) */
    HICON    icon;
    bool     hot;            /* hover state: pointer currently inside */
    MotionTween hover;       /* 0 (rest) .. 1 (hot) */
    MotionTween press;       /* 0 (up) .. 1 (held down) */
    UINT_PTR anim_timer;     /* per-chip hover/press timer (0 = none) */
    int      name_area;      /* px of the name box (<= CHIP_NAME_MAX) */
    bool     truncated;      /* name overflowed name_area */
    int      width;          /* full chip width in px */
} FrenChip;

struct LauncherWindow {
    HWND       hwnd;
    GfxSurface *surface;
    HINSTANCE  hInstance;
    int        dpi;           /* everything drawn or sized scales from 96 to this */

    wchar_t    query[MAX_QUERY_LEN];
    int        query_len;
    SearchResult results[MAX_RESULTS];
    ResultTarget result_targets[MAX_RESULTS];   /* parallel to results[] */
    int        result_count;
    int        fit_rows;      /* rows that fit on the current monitor (0 = not placed yet) */
    int        selected;

    wchar_t    preview[MAX_QUERY_LEN];
    int        preview_len;
    bool       has_preview;
    int        preview_entry_idx;

    wchar_t    calc_text[64];   /* formatted math result for the calc row + clipboard */

    /* File tier: update_results snapshots the app rows here; when the file worker's
     * FileResultSet for file_gen arrives, merge_result_tiers rebuilds results[] from
     * these plus the file rows (result_merge.h). */
    SearchResult  app_results[MAX_RESULTS];
    ResultTarget  app_targets[MAX_RESULTS];
    int           app_count;
    FileResultSet *file_set;         /* owned; NULL until the worker answers file_gen */
    uint32_t      file_gen;          /* bumped per keystroke; stale replies are dropped */
    bool          selection_touched; /* the user moved the highlight since the keystroke */

    /* Text search. The rows of the previous answer stay until the next one arrives. */
    bool          content_mode;      /* the query starts with '?' */
    ContentLine   content_status;
    int           content_done, content_total;   /* indexing progress */
    uint32_t      content_gen;       /* bumped per question; other answers are dropped */
    ContentResultSet *content;       /* owned */
    ContentRow    content_rows[MAX_RESULTS];     /* per document of content */
    ContentRow    content_prev;      /* what browse_doc showed before the last step */
    int           browse_doc;
    MotionTween   browse_tween;      /* 0 (content_prev) .. 1 */
    int           wheel_accum;
    ContentLine   line_prev;         /* what the status line said before */
    MotionTween   line_tween;        /* 0 (line_prev) .. 1 */
    MotionTween   progress_tween;    /* the indexing line, 0..1 */
    MotionTween   tag_tween;         /* "In documents", 0..1 */

    bool       dropdown_visible;
    UINT_PTR   dropdown_timer;
    DWORD      typing_start_tick;

    int        icon_shown;         /* entry idx currently displayed (-1 = fren logo) */
    int        icon_anim_target;   /* entry idx animating toward (-1 = fren logo) */
    DWORD      icon_anim_start_tick; /* GetTickCount() at animation start, 0 = not animating */
    UINT_PTR   icon_anim_timer;
    float      icon_out_from;      /* weight of icon_shown when the swap began */
    float      icon_in_from;       /* weight of icon_anim_target when it began */

    MotionTween height_tween;      /* dropdown grow/shrink, px */
    UINT_PTR    height_timer;
    MotionTween select_tween;      /* highlight position, in rows */
    MotionTween scroll_tween;      /* first visible row; .to is always a whole row */
    MotionTween bar_tween;         /* scroll thumb fade-in, 0..1 */
    int         scroll_y;          /* px scrolled in the frame being drawn (or last drawn) */
    POINT       mouse_at;          /* screen; moves without a new position are ignored */
    MotionTween chip_tween;        /* chip row fade-in, 0..255 */
    UINT_PTR    chip_timer;

    bool       cursor_visible;
    UINT_PTR   cursor_timer;

    int        fade_alpha;
    UINT_PTR   fade_timer;
    MotionTween fade_tween;
    bool       fading_out;

    Indexer     *indexer;
    UsageData   *usage;
    QueryMemory *query_memory;
    const AliasData *aliases;
    BlockList   *blocklist;

    const ColorTheme *color;
    const ShapeTheme *shape;

    const FrenConfig *config;   /* for show_popular; set by main.c after create */
    FrenChip  chips[CHIP_MAX];
    int       chip_count;       /* chips currently shown (0 = none) */
    bool      chips_created;    /* the window pool exists */

    /* Lazily rehydrates icons for entries loaded from the on-disk index
     * snapshot (icon == NULL) until the first background build swaps in real
     * icons. UI-thread only. Zero-init by window_create's memset; freed in
     * window_destroy. */
    IconCache icon_cache;

    /* One-shot: drop the very next WM_CHAR. Set when a Shift+digit chord fires a
     * chip launch, so the symbol that chord synthesizes (! " # $) never reaches
     * the query — even if ShellExecuteW pumps the WM_CHAR mid-launch. */
    bool      swallow_char;
};

bool window_create(LauncherWindow *win, HINSTANCE hInstance, Indexer *indexer);
void window_show(LauncherWindow *win);
void window_hide(LauncherWindow *win);
void window_toggle(LauncherWindow *win);
bool window_is_visible(LauncherWindow *win);
void window_destroy(LauncherWindow *win);
void window_set_theme(LauncherWindow *win, ColorThemeId color, ShapeThemeId shape);
void window_update_chips(LauncherWindow *win);

#endif /* WINDOW_H */
