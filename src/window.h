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
#include "list_layout.h"
#include "result_merge.h"
#include "gfx.h"

typedef struct AliasData AliasData;
typedef struct BlockList BlockList;

#define MAX_QUERY_LEN       256
#define CHIP_MAX              4

typedef struct LauncherWindow LauncherWindow;

#include "motion.h"

/* The highlight's top, height and how much it looks like a file row's (0..1). */
typedef struct { float y, h, file; } Highlight;

/* A section header at some moment. */
#define HEAD_TEXT_CAP 32
typedef struct {
    HeadKind kind;
    wchar_t  detail[HEAD_TEXT_CAP];    /* after the name */
    wchar_t  action[HEAD_TEXT_CAP];    /* at the right */
    float    alpha, up, offer;         /* of it all; chevron 0 down .. 1 up; of the action */
} HeadLook;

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
    bool    named;                /* ...and the file name matches too */
} ResultTarget;

/* What the dropdown says in '?' mode while there are no rows. */
typedef enum { CONTENT_LINE_BLANK, CONTENT_LINE_OFF, CONTENT_LINE_SHORT, CONTENT_LINE_INDEXING, CONTENT_LINE_NONE } ContentLine;

/* One frequent-results chip = one owned WS_POPUP child window. The snapshot
 * (name/path) is copied under the indexer read lock at show time; the icon is
 * looked up in the launcher's icon cache at paint. */
typedef struct {
    HWND     hwnd;
    GfxSurface *surface;
    LauncherWindow *win;     /* back-pointer (GWLP_USERDATA points here) */
    int      slot;           /* 0..3 */
    wchar_t  name[260];
    wchar_t  path[MAX_PATH];
    wchar_t  icon_src[MAX_PATH];   /* IndexEntry.icon_src (empty = use path) */
    bool     hot;           /* hover state: pointer currently inside */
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
    SearchResult results[MERGE_ROWS_MAX];       /* the apps, then the files */
    ResultTarget result_targets[MERGE_ROWS_MAX];   /* parallel to results[] */
    int        result_count, app_rows;
    int        selected;

    wchar_t    preview[MAX_QUERY_LEN];
    int        preview_len;
    bool       has_preview;
    int        preview_entry_idx;

    wchar_t    calc_text[64];   /* formatted math result for the calc row + clipboard */

    /* File tier: update_results snapshots the app rows here; when the file worker's
     * FileResultSet for file_gen arrives, rebuild_rows makes results[] from these plus the
     * file rows (result_merge.h). Until then the previous query's files stay, so the list
     * doesn't collapse at every keystroke. */
    SearchResult  app_results[MAX_RESULTS];
    ResultTarget  app_targets[MAX_RESULTS];
    int           app_count;
    FileResultSet *file_set;         /* owned; stale while its gen isn't file_gen */
    uint32_t      file_gen;          /* bumped per keystroke; stale replies are dropped */
    bool          selection_touched; /* the user moved the highlight since the keystroke */

    /* Text search. The rows of the previous answer stay until the next one arrives. */
    bool          content_mode;      /* the query starts with '?' */
    ContentLine   content_status;
    int           content_done, content_total;   /* indexing progress */
    uint32_t      content_gen;       /* bumped per question; other answers are dropped */
    ContentResultSet *content;       /* owned */
    int           browse_doc;        /* its match count turns into a position: */
    wchar_t       browse_prev[HEAD_TEXT_CAP];
    MotionTween   browse_tween;      /* 0 (browse_prev) .. 1 */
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
    float      icon_out_from;      /* weight of icon_shown when the swap began */
    float      icon_in_from;       /* weight of icon_anim_target when it began */

    MotionTween height_tween;      /* dropdown grow/shrink, px */
    bool        height_anim;       /* height_tween is being applied */
    UINT_PTR    frame_timer;       /* the one animation tick (window.c frame_tick) */

    /* The list (list_layout.h, drawn by list_view.c). */
    ListLayout  list;              /* where it is, or is going */
    ListSection open_section;      /* the one to show whole, if it has more rows */
    int         list_max_h;        /* window height the monitor has room for (0 = not placed yet) */
    bool        capped[SECTION_COUNT];         /* there may be more than was looked up */
    MotionTween view_tween;        /* 0 (view_from, head_from) .. 1 (list) */
    SectionBox  view_from[SECTION_COUNT];
    HeadLook    head_from[SECTION_COUNT];
    MotionTween head_hover[SECTION_COUNT];     /* mouse on the header, 0..1 */
    ListSection head_hot;
    bool        mouse_inside;
    Highlight   select_from;       /* what the highlight is still off its row by... */
    MotionTween select_tween;      /* ...times this, 1 .. 0 */
    MotionTween scroll_tween;      /* px, of the section that scrolls */
    MotionTween bar_tween;         /* scroll thumb, 0..1 */
    ListSection thumb_section;
    POINT       mouse_at;          /* screen; moves without a new position are ignored */
    MotionTween chip_tween;        /* chip row fade-in, 0..255 */
    UINT_PTR    chip_timer;

    bool       cursor_visible;
    UINT_PTR   cursor_timer;

    int        fade_alpha;
    bool       opening;             /* inside window_show */
    UINT_PTR   fade_timer;
    MotionTween fade_tween;
    bool       fading_out;
    bool       fine_timer;          /* holds timeBeginPeriod(1) while on screen */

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
     * the query. */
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
