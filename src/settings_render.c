#include "settings_widgets.h"
#include "file_indexer.h"
#include "content_indexer.h"
#include "content_result.h"
#include "svc_client.h"
#include <wchar.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#define FONT_TITLE ((GfxFont){ SPF(24), FW_NORMAL })
#define FONT_BODY  ((GfxFont){ SPF(14), FW_NORMAL })

int g_settings_dpi = DPI_BASE;

void settings_set_dpi(SettingsState *st, int dpi)
{
    int old_row = SET_LISTROW_H, old_dpi = g_settings_dpi;
    g_settings_dpi = dpi;
    for (int p = 0; p < SET_PAGE_COUNT; p++)   /* list pages scroll by whole rows */
        st->scroll[p] = p == SET_PAGE_GENERAL ? dpi_rescale(st->scroll[p], old_dpi, dpi)
                                              : st->scroll[p] / old_row * SET_LISTROW_H;
}

/* ---- drawing helpers over gfx.h ----------------------------------------- */

static void fill_rr(GfxSurface *g, const RECT *r, float radius, DWORD argb)
{
    gfx_fill_rrect(g, (float)r->left, (float)r->top, (float)(r->right - r->left),
                   (float)(r->bottom - r->top), radius, argb);
}

/* Hairline border just inside the rect. */
static void border_rr(GfxSurface *g, const RECT *r, float radius, DWORD argb)
{
    gfx_border(g, (float)r->left, (float)r->top, (float)(r->right - r->left),
               (float)(r->bottom - r->top), radius, argb, (float)dpi_hairline(g_settings_dpi));
}

static void divider(GfxSurface *g, int x0, int x1, int y)
{
    int pen = dpi_hairline(g_settings_dpi);
    gfx_fill_rrect(g, (float)x0, (float)y, (float)(x1 - x0), (float)pen, 0.0f, SET_ARGB_DIVIDER);
}

/* Text over the acrylic panel: "ink" (alpha 0, see gfx.h), which brightens with it. */
static void text(GfxSurface *g, GfxFont f, const wchar_t *s, RECT r, int flags, COLORREF c)
{
    gfx_text(g, f, s, (int)wcslen(s), r, flags,
             (DWORD)GetRValue(c) << 16 | (DWORD)GetGValue(c) << 8 | GetBValue(c));
}

/* Nav labels in page order (settings-local strings). */
static const wchar_t *SET_NAV_LABELS[SET_PAGE_COUNT] = {
    L"General", L"Theme", L"Indexed Directories", L"File Search", L"File Locations",
    L"Excluded Folders", L"Text Search", L"Text Folders", L"Aliases", L"Blacklist"
};

static int body_w(const wchar_t *s) { return gfx_text_width(FONT_BODY, s, (int)wcslen(s)); }

#define GEN_ROW_H        SP(44)
#define GEN_ROW_GAP      SP(16)               /* vertical gap between General rows */
#define GEN_TITLE_H      SP(20)
#define GEN_DESC_LH      SP(18)               /* description line height */
#define GEN_ROWS          9
#define GEN_RESULTS_ROW   4               /* the "Results shown" row */
#define GEN_FREQ_ROW      1               /* the "Index frequency" row */
#define GEN_FREQ_PILL_GAP SP(6)               /* gap from description to pill line */
/* The frequency row is taller than a normal row: its 5 option pills are too
 * wide to sit beside the description, so they get their own line below a
 * two-line description (title + 2 desc lines + gap + pill line). */
#define GEN_FREQ_ROW_H   (GEN_TITLE_H + 2 * GEN_DESC_LH + GEN_FREQ_PILL_GAP \
                          + SET_PILL_H)

/* Description line count per row at the 539px desc width (Segoe UI 14px);
 * two-line rows get an extra GEN_DESC_LH of height so the following row keeps
 * the normal GEN_ROW_GAP instead of crowding the wrapped text. Keep in sync
 * with GEN_DESCS (the freq row's entry is informational; GEN_FREQ_ROW_H
 * already budgets its two lines). */
static const unsigned char GEN_DESC_LINES[GEN_ROWS] = { 2, 2, 1, 1, 1, 1, 2, 1, 2 };

static int gen_row_h(int i)
{
    if (i == GEN_FREQ_ROW) return GEN_FREQ_ROW_H;
    return GEN_ROW_H + (GEN_DESC_LINES[i] - 1) * GEN_DESC_LH;
}

/* Top Y of General row i, shared by build (hit rects) and paint (text) so they
 * never drift. Rows below the frequency row are pushed down by its pill line. */
static int gen_row_top(int i, int sc)
{
    int y = SET_CONTENT_Y - sc;
    for (int r = 0; r < i; r++)
        y += gen_row_h(r) + GEN_ROW_GAP;
    return y;
}

static const wchar_t *GEN_TITLES[GEN_ROWS] = {
    L"Open on start-up", L"Index frequency", L"Block on fullscreen",
    L"Show Popular Shortcuts", L"Results shown", L"Index Steam", L"Index Program Files",
    L"Sound effects", L"Index Windows shortcuts"
};
static const wchar_t *GEN_DESCS[GEN_ROWS] = {
    L"Opens when you login to Windows. This should have very low impact to start-up time.",
    L"Change search indexation frequency. Once on start-up should cover most use-cases for most users.",
    L"App cannot be opened while a fullscreen application is detected to be open.",
    L"Show most popular and frequently used apps and files under search bar.",
    L"Most results listed at the same time.",
    L"Custom Steam indexation to search for Steam games.",
    L"Custom Program Files indexation to search for stray or poorly installed applications. Can include potentially unwanted applications to search.",
    L"Play subtle blips on open, selection, and launch.",
    L"Search Windows settings pages, Control Panel applets, and system tools like Task Manager and Device Manager."
};

static const wchar_t *FREQ_PILL_LABELS[5] = {
    L"On start-up", L"Every 4 hours", L"Every hour",
    L"Every 30 minutes", L"Every 15 minutes"
};
/* External linkage: shared with settings.c's dispatch (declared in
 * settings_widgets.h) so the pill encode/decode pair has one source. */
const IndexFrequency FREQ_PILL_ORDER[5] = {
    FREQ_ON_STARTUP, FREQ_EVERY_4_HOURS, FREQ_EVERY_HOUR,
    FREQ_EVERY_30_MIN, FREQ_EVERY_15_MIN
};

#define RESULTS_PILLS (SHOWN_RESULTS_MAX - SHOWN_RESULTS_MIN + 1)
static const wchar_t *RESULTS_PILL_LABELS[RESULTS_PILLS] = {
    L"3", L"4", L"5", L"6", L"7", L"8", L"9", L"10"
};
static int results_pills_w(void)
{
    int w = (RESULTS_PILLS - 1) * SET_PILL_GAP;
    for (int i = 0; i < RESULTS_PILLS; i++) w += body_w(RESULTS_PILL_LABELS[i]) + SET_PILL_PX * 2;
    return w;
}

static const wchar_t *COLOR_PILL_LABELS[3] = {
    L"Default Glass", L"Charcoal Dark", L"Cream Light"
};
const ColorThemeId COLOR_PILL_ORDER[3] = {
    COLOR_THEME_GLASS, COLOR_THEME_CHARCOAL, COLOR_THEME_CREAM
};
static const wchar_t *SHAPE_PILL_LABELS[2] = {
    L"Default Round", L"Rock Sharp"
};
const ShapeThemeId SHAPE_PILL_ORDER[2] = {
    SHAPE_THEME_DEFAULT, SHAPE_THEME_SHARP
};

#define THEME_COLOR_LABEL_Y  SP(78)
#define THEME_COLOR_PILLS_Y SP(102)
#define THEME_SHAPE_LABEL_Y SP(147)
#define THEME_SHAPE_PILLS_Y SP(171)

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
static void build_theme(SettingsItem *o, int *n, int max);
static void build_dirs(SettingsState *st, SettingsItem *o, int *n, int max);
static void build_files(SettingsItem *o, int *n, int max);
static void build_content(SettingsState *st, SettingsItem *o, int *n, int max);
static void build_aliases(SettingsState *st, SettingsItem *o, int *n, int max);
static void build_blacklist(SettingsState *st, SettingsItem *o, int *n, int max);

/* Defined further down; the list-page builders call it before its definition. */
static int set_viewport_h(int page);

/* Scroll-thumb sizing shared by the list-page builders and the drag handler so
 * they never disagree. The thumb rides a track that stops SET_SCROLL_BOTTOM_GAP
 * short of the action-bar divider (draw_scroll shortens the painted track to
 * match) so the bar never butts against the bottom breaker. */
static int set_scroll_track_len(int vh) { return vh - SET_SCROLL_BOTTOM_GAP; }
static int set_scroll_thumb_h(int vh, int ch)
{
    int t = set_scroll_track_len(vh) * vh / ch;
    return t < SP(20) ? SP(20) : t;
}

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
        int bh = SET_BTN_H;
        int by = SET_PANEL_H - SET_PAD - bh;
        push_item(out, &n, max, SI_REVERT, 0, false,
                  SET_PAD, by, SET_PAD + SP(130), by + bh);
    }

    /* Page content (appended last = topmost for hit-test). */
    switch (st->page) {
    case SET_PAGE_GENERAL:   build_general(st, out, &n, max);   break;
    case SET_PAGE_THEME:     build_theme(out, &n, max);     break;
    case SET_PAGE_DIRS:      build_dirs(st, out, &n, max);      break;
    case SET_PAGE_FILES:     build_files(out, &n, max);     break;
    case SET_PAGE_CONTENT:   build_content(st, out, &n, max);   break;
    case SET_PAGE_FILE_ROOTS:
    case SET_PAGE_CONTENT_ROOTS:
    case SET_PAGE_FILE_EXCL: build_dirs(st, out, &n, max);      break;
    case SET_PAGE_ALIASES:   build_aliases(st, out, &n, max);   break;
    case SET_PAGE_BLACKLIST: build_blacklist(st, out, &n, max); break;
    }
    return n;
}

/* Stubs for Tasks 4-8. */
static void build_general(SettingsState *st, SettingsItem *o, int *n, int max)
{
    int sc = st->scroll[SET_PAGE_GENERAL];
    int th = SET_TOGGLE_H;
    int pill_h = SET_PILL_H;

    /* helper to drop a right-aligned toggle for row i; a control scrolled
     * (partly) out of the content viewport is skipped so it can neither paint
     * over the chrome nor be clicked while invisible — the same windowing the
     * list pages apply to their rows */
    #define GEN_TOGGLE(i, id, dis) do {                                   \
        int ry = gen_row_top(i, sc);                                      \
        int ty = ry + (GEN_ROW_H - th) / 2;                               \
        if (ty >= SET_CONTENT_Y && ty + th <= SET_CONTENT_BOTTOM)         \
            push_item(o, n, max, SI_TOGGLE, (id), (dis),                  \
                      SET_ROW_RIGHT - SET_TOGGLE_W, ty,                   \
                      SET_ROW_RIGHT, ty + th);                            \
    } while (0)

    GEN_TOGGLE(0, SET_TOG_STARTUP, false);

    /* row 1: frequency pills on their own line, left-aligned below the
     * (two-line) description — the 5 labels are far too wide to sit beside it. */
    {
        int ry = gen_row_top(GEN_FREQ_ROW, sc);
        int py = ry + GEN_TITLE_H + 2 * GEN_DESC_LH + GEN_FREQ_PILL_GAP;
        int px = SET_CONTENT_X;
        if (py >= SET_CONTENT_Y && py + pill_h <= SET_CONTENT_BOTTOM) {
            for (int i = 0; i < 5; i++) {
                int w = body_w(FREQ_PILL_LABELS[i]) + SET_PILL_PX * 2;
                push_item(o, n, max, SI_PILL, SET_PILL_ENCODE(SET_PG_FREQ, i), false,
                          px, py, px + w, py + pill_h);
                px += w + SET_PILL_GAP;
            }
        }
    }

    GEN_TOGGLE(2, SET_TOG_FULLSCREEN, false);
    GEN_TOGGLE(3, SET_TOG_POPULAR, false);
    {   /* results row: short pills, right-aligned like the toggles */
        int py = gen_row_top(GEN_RESULTS_ROW, sc) + (GEN_ROW_H - pill_h) / 2;
        int px = SET_ROW_RIGHT - results_pills_w();
        if (py >= SET_CONTENT_Y && py + pill_h <= SET_CONTENT_BOTTOM) {
            for (int i = 0; i < RESULTS_PILLS; i++) {
                int w = body_w(RESULTS_PILL_LABELS[i]) + SET_PILL_PX * 2;
                push_item(o, n, max, SI_PILL, SET_PILL_ENCODE(SET_PG_RESULTS, i), false,
                          px, py, px + w, py + pill_h);
                px += w + SET_PILL_GAP;
            }
        }
    }
    GEN_TOGGLE(5, SET_TOG_STEAM, false);
    GEN_TOGGLE(6, SET_TOG_PF, false);
    GEN_TOGGLE(7, SET_TOG_SOUND, false);
    GEN_TOGGLE(8, SET_TOG_SYSSHORTCUTS, false);
    #undef GEN_TOGGLE

    /* scroll thumb, same construction as the list pages but riding the
     * General content viewport (top SET_CONTENT_Y, no action bar) */
    int vh = set_viewport_h(SET_PAGE_GENERAL);
    int ch = settings_content_height(st);
    if (ch > vh) {
        int thumb_h = set_scroll_thumb_h(vh, ch);
        int maxs = ch - vh;
        int ty = SET_CONTENT_Y
                 + (maxs > 0 ? sc * (set_scroll_track_len(vh) - thumb_h) / maxs : 0);
        push_item(o, n, max, SI_SCROLL_THUMB, 0, false,
                  SET_SCROLL_X - SP(2), ty, SET_SCROLL_X - SP(2) + SET_SCROLL_THUMB_W, ty + thumb_h);
    }
}
static void build_theme(SettingsItem *o, int *n, int max)
{
    int pill_h = SET_PILL_H;
    int px = SET_CONTENT_X;
    for (int i = 0; i < 3; i++) {
        int w = body_w(COLOR_PILL_LABELS[i]) + SET_PILL_PX * 2;
        push_item(o, n, max, SI_PILL, SET_PILL_ENCODE(SET_PG_COLOR, i), false,
                  px, THEME_COLOR_PILLS_Y, px + w, THEME_COLOR_PILLS_Y + pill_h);
        px += w + SET_PILL_GAP;
    }
    px = SET_CONTENT_X;
    for (int i = 0; i < 2; i++) {
        int w = body_w(SHAPE_PILL_LABELS[i]) + SET_PILL_PX * 2;
        push_item(o, n, max, SI_PILL, SET_PILL_ENCODE(SET_PG_SHAPE, i), false,
                  px, THEME_SHAPE_PILLS_Y, px + w, THEME_SHAPE_PILLS_Y + pill_h);
        px += w + SET_PILL_GAP;
    }
}
/* Path-list page (indexed dirs / file locations / excluded folders / text folders): they
 * share one layout; only the backing array and the button ids differ. */
static int path_list_count(const SettingsState *st, int page)
{
    switch (page) {
    case SET_PAGE_DIRS:       return st->cfg->indexed_dir_count;
    case SET_PAGE_FILE_ROOTS: return st->cfg->file_root_count;
    case SET_PAGE_FILE_EXCL:  return st->cfg->file_exclude_count;
    case SET_PAGE_CONTENT_ROOTS: return st->cfg->content_root_count;
    default:                  return 0;
    }
}

static void build_dirs(SettingsState *st, SettingsItem *o, int *n, int max)
{
    int page = st->page;
    int count = path_list_count(st, page);
    int add_id = page == SET_PAGE_FILE_ROOTS ? SET_BTN_ADD_ROOT
               : page == SET_PAGE_CONTENT_ROOTS ? SET_BTN_ADD_CROOT
               : page == SET_PAGE_FILE_EXCL  ? SET_BTN_ADD_EXCL : SET_BTN_ADD_DIR;
    int rem_id = page == SET_PAGE_FILE_ROOTS ? SET_BTN_REMOVE_ROOT
               : page == SET_PAGE_CONTENT_ROOTS ? SET_BTN_REMOVE_CROOT
               : page == SET_PAGE_FILE_EXCL  ? SET_BTN_REMOVE_EXCL : SET_BTN_REMOVE_DIR;
    int sc  = st->scroll[page];
    int top = SET_LIST_TOP;
    int vb  = top + set_viewport_h(page);

    for (int i = 0; i < count; i++) {
        int ry = top - sc + i * SET_LISTROW_H;
        if (ry < top || ry + SET_LISTROW_H > vb) continue;   /* row-snapped window */
        push_item(o, n, max, SI_LIST_ROW, i, false,
                  SET_CONTENT_X, ry, SET_ROW_RIGHT, ry + SET_LISTROW_H);
    }

    int vh = set_viewport_h(page);
    int ch = count * SET_LISTROW_H;
    if (ch > vh) {
        int thumb_h = set_scroll_thumb_h(vh, ch);
        int maxs = ch - vh;
        int ty = top + (maxs > 0 ? sc * (set_scroll_track_len(vh) - thumb_h) / maxs : 0);
        push_item(o, n, max, SI_SCROLL_THUMB, 0, false,
                  SET_SCROLL_X - SP(2), ty, SET_SCROLL_X - SP(2) + SET_SCROLL_THUMB_W, ty + thumb_h);
    }

    int bh = SET_BTN_H;
    int aw = body_w(L"Add New") + SET_BTN_PX * 2 + SET_BTN_ICON + SET_BTN_ICON_GAP;
    int rw = body_w(L"Remove")  + SET_BTN_PX * 2 + SET_BTN_ICON + SET_BTN_ICON_GAP;
    push_item(o, n, max, SI_BUTTON, add_id, false,
              SET_BAR_X0, SET_BAR_Y, SET_BAR_X0 + aw, SET_BAR_Y + bh);
    push_item(o, n, max, SI_BUTTON, rem_id, st->list_sel < 0,
              SET_BAR_X1, SET_BAR_Y, SET_BAR_X1 + rw, SET_BAR_Y + bh);
}

/* "File Search" page: fixed layout (two toggle rows + a status line), no scroll. */
#define FILES_ROW_H   SP(44)
#define FILES_ROW_GAP SP(16)
#define FILES_ROWS     3
static int files_row_top(int i) { return SET_CONTENT_Y + i * (FILES_ROW_H + FILES_ROW_GAP); }
/* On the File Search page the first description wraps, so the rows below move down a line. */
static int file_search_row_top(int i) { return files_row_top(i) + (i > 0 ? GEN_DESC_LH : 0); }

/* Optional indexing service block below the status line: title, status text, buttons. */
#define SVC_TITLE_Y  (file_search_row_top(FILES_ROWS) + SP(36))
#define SVC_STATUS_Y (SVC_TITLE_Y + SP(24))
#define SVC_BTN_Y    (SVC_STATUS_Y + SP(66))

/* First volume whose USN journal is absent, or 0. */
static wchar_t svc_absent_volume(const SvcStatusInfo *s)
{
    for (int i = 0; s->reachable && i < s->n; i++)
        if (s->vol[i].state == SVC_VOL_JOURNAL_ABSENT) return s->vol[i].letter;
    return 0;
}

static void build_files(SettingsItem *o, int *n, int max)
{
    static const int ids[FILES_ROWS] = { SET_TOG_FILES, SET_TOG_HIDDEN, SET_TOG_EVERYTHING };
    for (int i = 0; i < FILES_ROWS; i++) {
        int ty = file_search_row_top(i) + (FILES_ROW_H - SET_TOGGLE_H) / 2;
        push_item(o, n, max, SI_TOGGLE, ids[i], false,
                  SET_ROW_RIGHT - SET_TOGGLE_W, ty, SET_ROW_RIGHT, ty + SET_TOGGLE_H);
    }

    SvcStatusInfo s;
    svc_client_status_get(&s);
    int bh = SET_BTN_H;
    const wchar_t *lbl = s.installed ? L"Remove service" : L"Install service";
    int w = body_w(lbl) + SET_BTN_PX * 2;
    push_item(o, n, max, SI_BUTTON, s.installed ? SET_BTN_SVC_UNINSTALL : SET_BTN_SVC_INSTALL, false,
              SET_CONTENT_X, SVC_BTN_Y, SET_CONTENT_X + w, SVC_BTN_Y + bh);
    if (svc_absent_volume(&s)) {
        int jw = body_w(L"Create USN journal...") + SET_BTN_PX * 2;
        int jx = SET_CONTENT_X + w + SP(12);
        push_item(o, n, max, SI_BUTTON, SET_BTN_SVC_JOURNAL, false, jx, SVC_BTN_Y, jx + jw, SVC_BTN_Y + bh);
    }
}

/* "Text Search" page: two toggles, a status line and two buttons. */
#define CONTENT_ROWS     2
#define CONTENT_STATUS_Y (files_row_top(CONTENT_ROWS) + SP(4))
#define CONTENT_BTN_Y    (CONTENT_STATUS_Y + SP(58))

static bool content_index_exists(void)
{
    wchar_t path[MAX_PATH];
    return content_indexer_db_path(path, MAX_PATH) && GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

static void build_content(SettingsState *st, SettingsItem *o, int *n, int max)
{
    static const int ids[CONTENT_ROWS] = { SET_TOG_CONTENT, SET_TOG_MIXED };
    for (int i = 0; i < CONTENT_ROWS; i++) {
        int ty = files_row_top(i) + (FILES_ROW_H - SET_TOGGLE_H) / 2;
        push_item(o, n, max, SI_TOGGLE, ids[i], i == 1 && !st->cfg->content_search,
                  SET_ROW_RIGHT - SET_TOGGLE_W, ty, SET_ROW_RIGHT, ty + SET_TOGGLE_H);
    }
    int rw = body_w(L"Rebuild index") + SET_BTN_PX * 2, dw = body_w(L"Delete index") + SET_BTN_PX * 2;
    int dx = SET_CONTENT_X + rw + SP(12);
    push_item(o, n, max, SI_BUTTON, SET_BTN_INDEX_REBUILD, !st->cfg->content_search || st->actions.rebuild_index,
              SET_CONTENT_X, CONTENT_BTN_Y, SET_CONTENT_X + rw, CONTENT_BTN_Y + SET_BTN_H);
    push_item(o, n, max, SI_BUTTON, SET_BTN_INDEX_DELETE, st->actions.delete_index || !content_index_exists(),
              dx, CONTENT_BTN_Y, dx + dw, CONTENT_BTN_Y + SET_BTN_H);
}

/* Row text per page (Tasks 7-8 extend for aliases / blacklist). */
static const wchar_t *list_row_text(SettingsState *st, int idx)
{
    if (st->page == SET_PAGE_DIRS) return st->cfg->indexed_directories[idx];
    if (st->page == SET_PAGE_FILE_ROOTS) return st->cfg->file_roots[idx];
    if (st->page == SET_PAGE_FILE_EXCL) return st->cfg->file_excludes[idx];
    if (st->page == SET_PAGE_CONTENT_ROOTS) return st->cfg->content_roots[idx];
    if (st->page == SET_PAGE_ALIASES && st->aliases) {
        static wchar_t buf[ALIAS_KEY_MAX + ALIAS_TARGET_MAX + 8];
        const Alias *a = &st->aliases->entries[idx];
        _snwprintf(buf, ARRAYSIZE(buf), L"%s - %s", a->key, a->target);
        buf[ARRAYSIZE(buf) - 1] = L'\0';
        return buf;
    }
    if (st->page == SET_PAGE_BLACKLIST && st->blocklist) {
        const BlockEntry *e = &st->blocklist->entries[idx];
        return e->name[0] ? e->name : e->path;
    }
    return L"";
}

static int alias_active_count(const AliasData *ad)
{
    int c = 0;
    if (!ad) return 0;
    for (int i = 0; i < ad->count; i++) if (!ad->entries[i].tombstoned) c++;
    return c;
}

static void emit_alias_editor(SettingsItem *o, int *n, int max, int ry)
{
    int sh = SET_BODY_H + SET_SLOT_PY * 2;
    int sy = ry + (SET_LISTROW_H - sh) / 2;
    int short_w = SP(160);
    int sx = SET_CONTENT_X;
    push_item(o, n, max, SI_TEXT_SLOT, 0, false, sx, sy, sx + short_w, sy + sh);
    int nx = sx + short_w + SP(20);   /* the gap holds the " - " separator */
    push_item(o, n, max, SI_TEXT_SLOT, 1, false, nx, sy, SET_ROW_RIGHT, sy + sh);
}

static void build_aliases(SettingsState *st, SettingsItem *o, int *n, int max)
{
    AliasData *ad = st->aliases;
    int sc  = st->scroll[SET_PAGE_ALIASES];
    int top = SET_LIST_TOP;
    int vb  = top + set_viewport_h(SET_PAGE_ALIASES);
    int vis = 0;

    if (ad) {
        for (int i = 0; i < ad->count; i++) {
            if (ad->entries[i].tombstoned) continue;
            int ry = top - sc + vis * SET_LISTROW_H;
            if (ry >= top && ry + SET_LISTROW_H <= vb) {
                if (st->editing && st->edit_index == i)
                    emit_alias_editor(o, n, max, ry);
                else
                    push_item(o, n, max, SI_LIST_ROW, i, false,
                              SET_CONTENT_X, ry, SET_ROW_RIGHT, ry + SET_LISTROW_H);
            }
            vis++;
        }
        if (st->editing && st->edit_index < 0) {   /* add-new trailing editor */
            int ry = top - sc + vis * SET_LISTROW_H;
            if (ry >= top && ry + SET_LISTROW_H <= vb)
                emit_alias_editor(o, n, max, ry);
            vis++;
        }
    }

    int vh = set_viewport_h(SET_PAGE_ALIASES);
    int ch = vis * SET_LISTROW_H;
    if (ch > vh) {
        int thumb_h = set_scroll_thumb_h(vh, ch);
        int maxs = ch - vh;
        int ty = top + (maxs > 0 ? sc * (set_scroll_track_len(vh) - thumb_h) / maxs : 0);
        push_item(o, n, max, SI_SCROLL_THUMB, 0, false,
                  SET_SCROLL_X - SP(2), ty, SET_SCROLL_X - SP(2) + SET_SCROLL_THUMB_W, ty + thumb_h);
    }

    int bh = SET_BTN_H;
    if (st->editing) {
        int cw = body_w(L"Cancel") + SET_BTN_PX * 2;
        push_item(o, n, max, SI_BUTTON, SET_BTN_CANCEL, false,
                  SET_BAR_X0, SET_BAR_Y, SET_BAR_X0 + cw, SET_BAR_Y + bh);
    } else {
        int aw = body_w(L"Add New")  + SET_BTN_PX*2 + SET_BTN_ICON + SET_BTN_ICON_GAP;
        int rw = body_w(L"Remove")   + SET_BTN_PX*2 + SET_BTN_ICON + SET_BTN_ICON_GAP;
        int ew = body_w(L"Edit")     + SET_BTN_PX*2;
        push_item(o, n, max, SI_BUTTON, SET_BTN_ALIAS_ADD, false,
                  SET_BAR_X0, SET_BAR_Y, SET_BAR_X0 + aw, SET_BAR_Y + bh);
        push_item(o, n, max, SI_BUTTON, SET_BTN_ALIAS_REMOVE, st->list_sel < 0,
                  SET_BAR_X1, SET_BAR_Y, SET_BAR_X1 + rw, SET_BAR_Y + bh);
        push_item(o, n, max, SI_BUTTON, SET_BTN_ALIAS_EDIT, st->list_sel < 0,
                  SET_BAR_X2, SET_BAR_Y, SET_BAR_X2 + ew, SET_BAR_Y + bh);
    }
}
static void build_blacklist(SettingsState *st, SettingsItem *o, int *n, int max)
{
    BlockList *bl = st->blocklist;
    int sc  = st->scroll[SET_PAGE_BLACKLIST];
    int top = SET_LIST_TOP;
    int vb  = top + set_viewport_h(SET_PAGE_BLACKLIST);
    int count = bl ? bl->count : 0;

    for (int i = 0; i < count; i++) {
        int ry = top - sc + i * SET_LISTROW_H;
        if (ry < top || ry + SET_LISTROW_H > vb) continue;
        push_item(o, n, max, SI_LIST_ROW, i, false,
                  SET_CONTENT_X, ry, SET_ROW_RIGHT, ry + SET_LISTROW_H);
    }

    int vh = set_viewport_h(SET_PAGE_BLACKLIST);
    int ch = count * SET_LISTROW_H;
    if (ch > vh) {
        int thumb_h = set_scroll_thumb_h(vh, ch);
        int maxs = ch - vh;
        int ty = top + (maxs > 0 ? sc * (set_scroll_track_len(vh) - thumb_h) / maxs : 0);
        push_item(o, n, max, SI_SCROLL_THUMB, 0, false,
                  SET_SCROLL_X - SP(2), ty, SET_SCROLL_X - SP(2) + SET_SCROLL_THUMB_W, ty + thumb_h);
    }

    int bh = SET_BTN_H;
    int rw = body_w(L"Remove") + SET_BTN_PX*2 + SET_BTN_ICON + SET_BTN_ICON_GAP;
    push_item(o, n, max, SI_BUTTON, SET_BTN_BLOCK_REMOVE, st->list_sel < 0,
              SET_BAR_X0, SET_BAR_Y, SET_BAR_X0 + rw, SET_BAR_Y + bh);
}

static int set_rows_per_page(void)
{
    return (SET_LIST_DIV_Y - SET_LIST_TOP) / SET_LISTROW_H;   /* 12 */
}
static int set_viewport_h(int page)
{
    if (page == SET_PAGE_GENERAL) return SET_CONTENT_BOTTOM - SET_CONTENT_Y;
    if (page == SET_PAGE_THEME || page == SET_PAGE_FILES || page == SET_PAGE_CONTENT) return 0;   /* fits, no scroll */
    return set_rows_per_page() * SET_LISTROW_H;               /* whole rows */
}

int settings_content_height(SettingsState *st)
{
    switch (st->page) {
    case SET_PAGE_GENERAL:
        /* full row stack; the trailing row gap doubles as bottom padding */
        return gen_row_top(GEN_ROWS, 0) - SET_CONTENT_Y;
    case SET_PAGE_DIRS:
    case SET_PAGE_FILE_ROOTS:
    case SET_PAGE_CONTENT_ROOTS:
    case SET_PAGE_FILE_EXCL: return path_list_count(st, st->page) * SET_LISTROW_H;
    case SET_PAGE_ALIASES: {
        int c = alias_active_count(st->aliases);
        if (st->editing && st->edit_index < 0) c += 1;
        return c * SET_LISTROW_H;
    }
    case SET_PAGE_BLACKLIST:
        return st->blocklist ? st->blocklist->count * SET_LISTROW_H : 0;
    default: return 0;
    }
}

void settings_clamp_scroll(SettingsState *st)
{
    int vh = set_viewport_h(st->page);
    int ch = settings_content_height(st);
    int maxs = (vh > 0 && ch > vh) ? ch - vh : 0;   /* row-multiples on list pages */
    int *s = &st->scroll[st->page];
    if (*s > maxs) *s = maxs;
    if (*s < 0) *s = 0;
}

void settings_scroll_drag(SettingsState *st, int cursor_y)
{
    int vh = set_viewport_h(st->page);
    int ch = settings_content_height(st);
    if (vh <= 0 || ch <= vh) return;
    int thumb_h = set_scroll_thumb_h(vh, ch);
    int maxs  = ch - vh;
    int track = set_scroll_track_len(vh) - thumb_h;
    if (track <= 0) { st->scroll[st->page] = 0; return; }
    int top = (st->page == SET_PAGE_GENERAL) ? SET_CONTENT_Y : SET_LIST_TOP;
    int rel = (cursor_y - st->drag_offset) - top;
    int s = rel * maxs / track;
    if (st->page != SET_PAGE_GENERAL) {   /* list pages snap to whole rows */
        int H = SET_LISTROW_H;
        s = ((s + H / 2) / H) * H;
    }
    st->scroll[st->page] = s;
    settings_clamp_scroll(st);
}

/* Hover amount (0..1) of item (kind,index). */
static float hover_amount(SettingsState *st, SettingsItemKind k, int idx)
{
    if (st->has_hover && st->hover_kind == k && st->hover_index == idx)
        return motion_value(&st->hover_in, GetTickCount());
    if (st->prev_kind == k && st->prev_index == idx)
        return motion_value(&st->hover_out, GetTickCount());
    return 0.0f;
}

void settings_hover_set(SettingsState *st, bool has, SettingsItemKind kind, int index)
{
    DWORD now = GetTickCount();
    /* Returning to the item still fading out resumes from its current amount. */
    float resume = has ? hover_amount(st, kind, index) : 0.0f;
    if (st->has_hover) {
        st->prev_kind  = st->hover_kind;
        st->prev_index = st->hover_index;
        st->hover_out  = (MotionTween){ motion_value(&st->hover_in, now), 0.0f, now,
                                        motion_duration(MOTION_HOVER_OUT_MS) };
    }
    st->has_hover = has; st->hover_kind = kind; st->hover_index = index;
    st->hover_in = (MotionTween){ resume, 1.0f, now,
                                  motion_duration(MOTION_HOVER_IN_MS) };
}

/* Channel-wise lerp of two straight-ARGB colors (t in [0,1]). */
static DWORD lerp_argb(DWORD a, DWORD b, float t)
{
    if (t <= 0.0f) return a;
    if (t >= 1.0f) return b;
    DWORD out = 0;
    for (int s = 0; s < 32; s += 8) {
        int ca = (int)((a >> s) & 0xFF), cb = (int)((b >> s) & 0xFF);
        int c = (int)(ca + (cb - ca) * t + 0.5f);
        out |= (DWORD)c << s;
    }
    return out;
}

/* Same color with its alpha scaled by t. */
static DWORD fade_argb(DWORD c, float t)
{
    return lerp_argb(c & 0x00FFFFFFu, c, t);
}

/* Between two greys. */
static COLORREF lerp_txt(COLORREF a, COLORREF b, float t)
{
    int v = (int)(GetRValue(a) + (GetRValue(b) - GetRValue(a)) * t + 0.5f);
    return RGB(v, v, v);
}

/* Ease-in-out cubic: accelerate from rest, settle into the new state. */
static float ease_io_cubic(float t)
{
    if (t < 0.5f) return 4.0f * t * t * t;
    float u = -2.0f * t + 2.0f;
    return 1.0f - (u * u * u) * 0.5f;
}

/* t is the eased slide position: 0 = off (knob left), 1 = on (knob right). */
static void draw_toggle(GfxSurface *g, const RECT *r, float t, float enabled, float hover)
{
    bool disabled = enabled <= 0.0f;
    DWORD track = lerp_argb(0x14000000u, lerp_argb(SET_ARGB_TOG_OFF_TRACK, SET_ARGB_TOG_ON_TRACK, t), enabled);
    DWORD knob  = lerp_argb(0x66DFDFDFu, lerp_argb(SET_ARGB_TOG_OFF_KNOB,  SET_ARGB_TOG_ON_KNOB,  t), enabled);
    fill_rr(g, r, SET_TOGGLE_R, track);
    /* Hover over the track only (before the knob). Off toggles preview the
     * accent with a slight orange tint; on toggles keep the unified dark
     * hover. Lerp by t so the hue tracks the knob through the on/off slide. */
    if (hover > 0.0f && !disabled)
        fill_rr(g, r, SET_TOGGLE_R,
                fade_argb(lerp_argb(SET_ARGB_TOG_OFF_HOVER, SET_ARGB_HOVER_DARK, t), hover));
    float ks = (float)SET_TOGGLE_KNOB;
    float travel = (float)(r->right - r->left - 2 * SET_TOGGLE_INSET) - ks;
    float kx = (float)r->left + SET_TOGGLE_INSET + t * travel;
    gfx_fill_rrect(g, kx, (float)(r->top + SET_TOGGLE_INSET), ks, ks, SET_TOGGLE_KNOB_R, knob);
}

static void draw_pill(GfxSurface *g, const RECT *r, const wchar_t *label, bool selected, float hover)
{
    fill_rr(g, r, SET_PILL_R, selected ? SET_ARGB_PILL_SEL_BG
                              : lerp_argb(SET_ARGB_PILL_UNSEL_BG, SET_ARGB_HOVER_DARK, hover));
    border_rr(g, r, SET_PILL_R, SET_ARGB_PILL_BORDER);
    if (selected)   /* dark on accent: must stay solid, not ink */
        gfx_text(g, FONT_BODY, label, (int)wcslen(label), *r, GFX_CENTER | GFX_VCENTER,
                 SET_ARGB_PILL_SEL_TXT);
    else
        text(g, FONT_BODY, label, *r, GFX_CENTER | GFX_VCENTER, SET_TXT_80);
}

static bool toggle_on(SettingsState *st, int id)
{
    switch (id) {
    case SET_TOG_STARTUP:    return st->cfg->open_on_startup;
    case SET_TOG_FULLSCREEN: return st->cfg->block_on_fullscreen;
    case SET_TOG_STEAM:      return st->cfg->index_steam;
    case SET_TOG_PF:         return st->cfg->index_program_files;
    case SET_TOG_POPULAR:    return st->cfg->show_popular;
    case SET_TOG_SOUND:      return st->cfg->sound_effects;
    case SET_TOG_SYSSHORTCUTS: return st->cfg->index_system_shortcuts;
    case SET_TOG_FILES:      return st->cfg->index_files;
    case SET_TOG_HIDDEN:     return st->cfg->file_include_hidden;
    case SET_TOG_EVERYTHING: return st->cfg->use_everything;
    case SET_TOG_CONTENT:    return st->cfg->content_search;
    case SET_TOG_MIXED:      return st->cfg->content_search && st->cfg->content_mixed;
    default:                 return false;
    }
}

void settings_anim_init(SettingsState *st)
{
    for (int id = 0; id < SET_TOG_COUNT; id++) {
        st->tog_pos[id] = toggle_on(st, id) ? 1.0f : 0.0f;
        st->tog_anim[id] = false;
        st->tog_t0[id] = 0;
    }
}

void settings_anim_kick(SettingsState *st, int id)
{
    if (id < 0 || id >= SET_TOG_COUNT) return;
    st->tog_from[id] = st->tog_pos[id];   /* ease from wherever it sits now */
    st->tog_t0[id] = GetTickCount();
    st->tog_anim[id] = true;
}

bool settings_anim_tick(SettingsState *st)
{
    DWORD now = GetTickCount();
    bool active = false;
    for (int id = 0; id < SET_TOG_COUNT; id++) {
        if (!st->tog_anim[id]) continue;
        float target = toggle_on(st, id) ? 1.0f : 0.0f;
        float lin = motion_progress(st->tog_t0[id], motion_duration(SET_TOG_ANIM_MS), now);
        if (lin >= 1.0f) {
            st->tog_pos[id] = target;
            st->tog_anim[id] = false;
        } else {
            float e = ease_io_cubic(lin);
            st->tog_pos[id] = st->tog_from[id] + (target - st->tog_from[id]) * e;
            active = true;
        }
    }
    return active || !motion_done(&st->hover_in, now)
                  || !motion_done(&st->hover_out, now);
}

/* pill_label / pill_selected: one case per pill group. */
static const wchar_t *pill_label(int idx)
{
    int g = SET_PILL_GROUP(idx), o = SET_PILL_OPTION(idx);
    if (g == SET_PG_FREQ)  return FREQ_PILL_LABELS[o];
    if (g == SET_PG_COLOR) return COLOR_PILL_LABELS[o];
    if (g == SET_PG_SHAPE) return SHAPE_PILL_LABELS[o];
    if (g == SET_PG_RESULTS) return RESULTS_PILL_LABELS[o];
    return L"";
}
static bool pill_selected(SettingsState *st, int idx)
{
    int g = SET_PILL_GROUP(idx), o = SET_PILL_OPTION(idx);
    if (g == SET_PG_FREQ)  return st->cfg->index_frequency == FREQ_PILL_ORDER[o];
    if (g == SET_PG_COLOR) return st->cfg->color_theme == COLOR_PILL_ORDER[o];
    if (g == SET_PG_SHAPE) return st->cfg->shape_theme == SHAPE_PILL_ORDER[o];
    if (g == SET_PG_RESULTS) return st->cfg->max_results == SHOWN_RESULTS_MIN + o;
    return false;
}

static void paint_theme_text(GfxSurface *g)
{
    RECT c = { SET_CONTENT_X, THEME_COLOR_LABEL_Y, SET_CONTENT_RIGHT, THEME_COLOR_LABEL_Y + SP(20) };
    text(g, FONT_BODY, L"Colour", c, 0, SET_TXT_60);
    RECT s = { SET_CONTENT_X, THEME_SHAPE_LABEL_Y, SET_CONTENT_RIGHT, THEME_SHAPE_LABEL_Y + SP(20) };
    text(g, FONT_BODY, L"Shape", s, 0, SET_TXT_60);
}

static void paint_files_text(SettingsState *st, GfxSurface *g)
{
    static const wchar_t *titles[FILES_ROWS] = { L"Search all files", L"Include hidden files",
        L"Use Everything when it's running" };
    static const wchar_t *descs[FILES_ROWS] = {
        L"Find any file or folder by name on your drives. The index is kept up to date as files change.",
        L"Also show hidden and system files in file results (they rank lower).",
        L"If voidtools Everything is running, ask it for file results and pause fren's own crawl."
    };
    for (int i = 0; i < FILES_ROWS; i++) {
        int ry = file_search_row_top(i);
        int desc_r = SET_ROW_RIGHT - SET_TOGGLE_W - SP(12);
        RECT t = { SET_CONTENT_X, ry, desc_r, ry + GEN_TITLE_H };
        text(g, FONT_BODY, titles[i], t, 0, SET_TXT_WHITE);
        RECT d = { SET_CONTENT_X, ry + GEN_TITLE_H, desc_r, ry + GEN_TITLE_H + 2 * GEN_DESC_LH };
        text(g, FONT_BODY, descs[i], d, GFX_WRAP, SET_TXT_60);
    }

    wchar_t status[96];
    if (!st->cfg->index_files)
        wcscpy(status, L"File search is off.");
    else if (file_indexer_is_crawling() && file_indexer_file_count() == 0)
        wcscpy(status, L"Scanning your drives...");
    else
        _snwprintf(status, ARRAYSIZE(status), L"Indexed %lu files%ls",
                   (unsigned long)file_indexer_file_count(),
                   file_indexer_is_crawling() ? L" (updating...)" : L"");
    status[ARRAYSIZE(status) - 1] = L'\0';
    RECT s = { SET_CONTENT_X, file_search_row_top(FILES_ROWS) + SP(4), SET_ROW_RIGHT,
               file_search_row_top(FILES_ROWS) + SP(4) + GEN_TITLE_H };
    text(g, FONT_BODY, status, s, 0, SET_TXT_80);

    /* optional indexing service */
    SvcStatusInfo si;
    svc_client_status_get(&si);
    wchar_t txt[512];
    if (!si.installed) {
        wcscpy(txt, L"Not installed. It adds a Windows service (runs as LocalSystem, starts with "
                    L"Windows) that indexes NTFS drives from the file-change journal, for instant "
                    L"results without fren's own crawl. Windows asks for administrator permission.");
    } else if (!si.reachable) {
        wcscpy(txt, L"Installed, but not answering yet (it may still be starting).");
    } else {
        wchar_t part[64];
        txt[0] = L'\0';
        for (int i = 0; i < si.n; i++) {
            const SvcVolume *v = &si.vol[i];
            if (v->state == SVC_VOL_READY)
                _snwprintf(part, 63, L"%c: ready (%llu files)   ", v->letter, (unsigned long long)v->files);
            else if (v->state == SVC_VOL_JOURNAL_ABSENT)
                _snwprintf(part, 63, L"%c: no change journal   ", v->letter);
            else if (v->state == SVC_VOL_ENUMERATING)
                _snwprintf(part, 63, L"%c: scanning...   ", v->letter);
            else
                _snwprintf(part, 63, L"%c: error   ", v->letter);
            part[63] = L'\0';
            if (wcslen(txt) + wcslen(part) < ARRAYSIZE(txt) - 1) wcscat(txt, part);
        }
        if (si.n == 0) wcscpy(txt, L"Running, but it found no NTFS drives.");
        if (si.last_create == SVC_CREATE_ACCEPTED)
            wcscat(txt, L"Journal requested.");
        else if (si.last_create == SVC_CREATE_NOT_ALLOWED)
            wcscat(txt, L"Journal request refused: fren must be running as administrator.");
        else if (si.last_create >= 0)
            wcscat(txt, L"Journal request not applied.");
    }
    RECT tt = { SET_CONTENT_X, SVC_TITLE_Y, SET_ROW_RIGHT, SVC_TITLE_Y + GEN_TITLE_H };
    text(g, FONT_BODY, L"Indexing service (optional)", tt, 0, SET_TXT_WHITE);
    RECT td = { SET_CONTENT_X, SVC_STATUS_Y, SET_ROW_RIGHT, SVC_STATUS_Y + SP(54) };
    text(g, FONT_BODY, txt, td, GFX_WRAP, SET_TXT_60);
}

static void content_status_line(const SettingsState *st, wchar_t *out, size_t cch)
{
    ContentStatus cs;
    wchar_t part[64];
    content_indexer_status(&cs);
    if (st->actions.delete_index && !st->cfg->content_search)
        wcscpy_s(out, cch, L"Text search is off. The index is deleted when you close Settings.");
    else if (!st->cfg->content_search)
        wcscpy_s(out, cch, L"Text search is off.");
    else if (st->cfg->content_root_count == 0)
        wcscpy_s(out, cch, L"No folders are chosen. Add some under Text Folders.");
    else if (cs.state == CI_OFF)
        wcscpy_s(out, cch, L"Indexing starts when you close Settings.");
    else if (st->actions.rebuild_index)
        wcscpy_s(out, cch, L"The index is rebuilt when you close Settings.");
    else {
        content_stats_text(cs.stats.indexed, cs.stats.skipped, cs.stats.bytes, out, cch);
        if (cs.state == CI_SCANNING || cs.state == CI_INDEXING) {
            content_progress_text(cs.done, cs.total, part, ARRAYSIZE(part));
            wcscat_s(out, cch, L" ");
            wcscat_s(out, cch, part);
        } else if (cs.state == CI_PAUSED) {
            wcscat_s(out, cch, L" \x00B7 paused");
        }
    }
    if (st->cfg->content_search && cs.pdf_missing)
        wcscat_s(out, cch, L"\nPDF files are skipped: Windows' PDF filter is missing");
}

static void paint_content_text(SettingsState *st, GfxSurface *g)
{
    static const wchar_t *titles[CONTENT_ROWS] = { L"Search inside files", L"Show text matches in normal results" };
    static const wchar_t *descs[CONTENT_ROWS] = {
        L"Type ? and some words to find documents, code and PDFs by their text.",
        L"Also list them below apps and files, without typing ?."
    };
    int right = SET_ROW_RIGHT - SET_TOGGLE_W - SP(12);
    for (int i = 0; i < CONTENT_ROWS; i++) {
        int y = files_row_top(i);
        float on = i == 1 ? st->tog_pos[SET_TOG_CONTENT] : 1.0f;   /* fades with the toggle it depends on */
        RECT t = { SET_CONTENT_X, y, right, y + GEN_TITLE_H };
        text(g, FONT_BODY, titles[i], t, 0, lerp_txt(SET_TXT_40, SET_TXT_WHITE, on));
        RECT d = { SET_CONTENT_X, y + GEN_TITLE_H, right, y + GEN_TITLE_H + 2 * GEN_DESC_LH };
        text(g, FONT_BODY, descs[i], d, GFX_WRAP, lerp_txt(SET_TXT_40, SET_TXT_60, on));
    }
    wchar_t status[256];
    content_status_line(st, status, ARRAYSIZE(status));
    RECT r = { SET_CONTENT_X, CONTENT_STATUS_Y, SET_ROW_RIGHT, CONTENT_STATUS_Y + SP(50) };
    text(g, FONT_BODY, status, r, GFX_WRAP, SET_TXT_80);
}

static void paint_general_text(SettingsState *st, GfxSurface *g)
{
    int sc = st->scroll[SET_PAGE_GENERAL];
    /* Scrolled rows can straddle the viewport edges; clip so partial rows
     * never paint over the header divider or the bottom padding. */
    gfx_push_clip(g, (RECT){ SET_CONTENT_X, SET_CONTENT_Y,
                             SET_CONTENT_RIGHT, SET_CONTENT_BOTTOM });
    for (int i = 0; i < GEN_ROWS; i++) {
        int ry = gen_row_top(i, sc);
        bool dim = false;      /* all General rows are live */
        bool freq = (i == GEN_FREQ_ROW);
        /* Descriptions wrap and stop short of the right-edge control: full
         * width on the frequency row (pills sit below it), else clear the
         * toggle so long text never runs under it. */
        int ctrl_w = i == GEN_RESULTS_ROW ? results_pills_w() : SET_TOGGLE_W;
        int desc_r = freq ? SET_ROW_RIGHT : SET_ROW_RIGHT - ctrl_w - SP(12);
        RECT t = { SET_CONTENT_X, ry, desc_r, ry + GEN_TITLE_H };
        text(g, FONT_BODY, GEN_TITLES[i], t, 0, dim ? SET_TXT_40 : SET_TXT_WHITE);
        RECT d = { SET_CONTENT_X, ry + GEN_TITLE_H, desc_r,
                   ry + GEN_TITLE_H + 2 * GEN_DESC_LH + SP(2) };
        text(g, FONT_BODY, GEN_DESCS[i], d, GFX_WRAP, dim ? SET_TXT_40 : SET_TXT_60);
    }
    gfx_pop_clip(g);
}

static void draw_list_row(GfxSurface *g, const RECT *r, const wchar_t *label,
                          bool selected, float hover, bool hug)
{
    if (selected || hover > 0.0f) {
        /* Default fills the whole row; `hug` (Aliases) shrinks the highlight to
         * the text width + symmetric SET_LISTROW_PX padding so short entries
         * like "ff - Firefox" don't get a row-spanning bar. */
        RECT hl = *r;
        if (hug) {
            int right = r->left + 2 * SET_LISTROW_PX + body_w(label);
            if (right < hl.right) hl.right = right;
        }
        fill_rr(g, &hl, SET_LISTROW_R,
                selected ? SET_ARGB_LISTROW_SEL : fade_argb(SET_ARGB_HOVER, hover));
    }
    RECT t = { r->left + SET_LISTROW_PX, r->top, r->right - SET_LISTROW_PX, r->bottom };
    text(g, FONT_BODY, label, t, GFX_VCENTER | GFX_ELLIPSIS, selected ? SET_TXT_WHITE : SET_TXT_80);
}

/* Shared surface of the action buttons and Revert. */
static void draw_button_bg(GfxSurface *g, const RECT *r, float hover, float enabled)
{
    fill_rr(g, r, SET_BTN_R, lerp_argb(0x14000000u, lerp_argb(SET_ARGB_REVERT_BG, SET_ARGB_HOVER_DARK, hover), enabled));
    border_rr(g, r, SET_BTN_R, SET_ARGB_REVERT_BORDER);
}

static void draw_button(GfxSurface *g, const RECT *r, const wchar_t *label, int icon,
                        float hover, float enabled)
{
    bool disabled = enabled <= 0.0f;
    /* icon: 0 none, 1 plus, 2 minus */
    draw_button_bg(g, r, hover, enabled);
    int text_x = r->left + SET_BTN_PX;
    if (icon) {
        float cx = (float)(text_x + SET_BTN_ICON / 2) + 0.5f;   /* a pixel's centre */
        float cy = (float)(r->top + (r->bottom - r->top) / 2) + 0.5f;
        float k = SPF(6.0f), pen = SPF(1.5f);
        DWORD c = disabled ? 0x66FFFFFFu : 0xCCFFFFFFu;
        gfx_line(g, cx - k, cy, cx + k, cy, c, pen);
        if (icon == 1) gfx_line(g, cx, cy - k, cx, cy + k, c, pen);
        text_x += SET_BTN_ICON + SET_BTN_ICON_GAP;
    }
    RECT t = { text_x, r->top, r->right, r->bottom };
    text(g, FONT_BODY, label, t, GFX_VCENTER, lerp_txt(SET_TXT_40, SET_TXT_80, enabled));
}

static void draw_scroll(GfxSurface *g, int page, const RECT *thumb)
{
    /* General's track rides its content viewport; list pages keep the track
     * between the description and the action-bar divider. */
    int top = (page == SET_PAGE_GENERAL) ? SET_CONTENT_Y : SET_LIST_TOP;
    int len = (page == SET_PAGE_GENERAL)
              ? set_scroll_track_len(SET_CONTENT_BOTTOM - SET_CONTENT_Y)
              : (SET_LIST_DIV_Y - SET_LIST_TOP - SET_SCROLL_BOTTOM_GAP);
    RECT track = { SET_SCROLL_X, top, SET_SCROLL_X + dpi_hairline(g_settings_dpi), top + len };
    fill_rr(g, &track, 0.0f, SET_ARGB_SCROLL_TRACK);
    fill_rr(g, thumb, SET_SCROLL_THUMB_R, SET_ARGB_SCROLL_THUMB);
}

static void paint_dirs_text(SettingsState *st, GfxSurface *g)
{
    const wchar_t *desc = L"Additional folders to keep indexed.";
    if (st->page == SET_PAGE_FILE_ROOTS)
        desc = L"Folders and drives searched for files. Empty = every fixed drive.";
    else if (st->page == SET_PAGE_FILE_EXCL)
        desc = L"Folders that file and text search never index (everything below them is skipped).";
    else if (st->page == SET_PAGE_CONTENT_ROOTS)
        desc = L"Text from these folders is stored unencrypted in your Windows profile.";
    RECT d = { SET_CONTENT_X, SET_CONTENT_Y, SET_CONTENT_RIGHT, SET_CONTENT_Y + SP(20) };
    text(g, FONT_BODY, desc, d, 0, SET_TXT_60);
    divider(g, SET_BAR_X0, SET_CONTENT_RIGHT, SET_LIST_DIV_Y);
}

static void draw_text_slot(GfxSurface *g, const RECT *r, const wchar_t *value,
                           const wchar_t *placeholder, bool caret)
{
    fill_rr(g, r, SET_SLOT_R, SET_ARGB_SLOT_BG);
    bool empty = value[0] == L'\0';
    RECT t = { r->left + SET_SLOT_PX, r->top, r->right - SET_SLOT_PX, r->bottom };
    text(g, FONT_BODY, empty ? placeholder : value, t, GFX_VCENTER, empty ? SET_TXT_40 : SET_TXT_80);
    if (caret)
        gfx_fill_rect(g, t.left + (empty ? 0 : body_w(value)), r->top + SP(6),
                      dpi_hairline(g_settings_dpi), r->bottom - r->top - 2 * SP(6), 0x00FFFFFFu);
}

static void paint_aliases_text(GfxSurface *g)
{
    RECT d = { SET_CONTENT_X, SET_CONTENT_Y, SET_CONTENT_RIGHT, SET_CONTENT_Y + SP(20) };
    text(g, FONT_BODY, L"Shorthands that jump straight to an app, e.g. \"ff\" - Firefox.", d, 0, SET_TXT_60);
    divider(g, SET_BAR_X0, SET_CONTENT_RIGHT, SET_LIST_DIV_Y);
}

static void paint_blacklist_text(GfxSurface *g)
{
    RECT d = { SET_CONTENT_X, SET_CONTENT_Y, SET_CONTENT_RIGHT, SET_CONTENT_Y + SP(20) };
    text(g, FONT_BODY, L"Entries blacklisted with Shift + Del shortcut appear here.", d, 0, SET_TXT_60);
    divider(g, SET_BAR_X0, SET_CONTENT_RIGHT, SET_LIST_DIV_Y);
}

static void draw_close(GfxSurface *g, SettingsState *st, const RECT *r);
static void draw_nav(GfxSurface *g, SettingsState *st, const SettingsItem *it);
static void draw_revert(GfxSurface *g, SettingsState *st, const RECT *r);

void settings_draw(SettingsState *st, GfxSurface *g)
{
    RECT tr = { SET_PAD, SET_PAD, SP(400), SET_PAD + SP(36) };
    text(g, FONT_TITLE, L"Settings", tr, 0, SET_TXT_40);
    divider(g, SET_PAD, SET_CONTENT_RIGHT, SET_HEADER_DIV_Y);

    SettingsItem items[SET_MAX_ITEMS];
    int n = settings_build_items(st, items, SET_MAX_ITEMS);
    for (int i = 0; i < n; i++) {
        const SettingsItem *it = &items[i];
        switch (it->kind) {
        case SI_CLOSE:  draw_close(g, st, &it->rect); break;
        case SI_NAV:    draw_nav(g, st, it); break;
        case SI_REVERT: draw_revert(g, st, &it->rect); break;
        case SI_TOGGLE:
            draw_toggle(g, &it->rect, st->tog_pos[it->index],
                        it->index == SET_TOG_MIXED ? st->tog_pos[SET_TOG_CONTENT] : 1.0f,
                        hover_amount(st, SI_TOGGLE, it->index));
            break;
        case SI_PILL:
            draw_pill(g, &it->rect, pill_label(it->index),
                      pill_selected(st, it->index), hover_amount(st, SI_PILL, it->index));
            break;
        case SI_LIST_ROW:
            draw_list_row(g, &it->rect, list_row_text(st, it->index),
                          st->list_sel == it->index, hover_amount(st, SI_LIST_ROW, it->index),
                          st->page == SET_PAGE_ALIASES);
            break;
        case SI_SCROLL_THUMB:
            draw_scroll(g, st->page, &it->rect);
            break;
        case SI_BUTTON: {
            const wchar_t *lbl; int icon;
            switch (it->index) {
            case SET_BTN_ADD_DIR: case SET_BTN_ALIAS_ADD:
            case SET_BTN_ADD_CROOT: case SET_BTN_ADD_ROOT: case SET_BTN_ADD_EXCL: lbl = L"Add New"; icon = 1; break;
            case SET_BTN_REMOVE_DIR: case SET_BTN_ALIAS_REMOVE:
            case SET_BTN_REMOVE_CROOT: case SET_BTN_REMOVE_ROOT: case SET_BTN_REMOVE_EXCL:
            case SET_BTN_BLOCK_REMOVE: lbl = L"Remove"; icon = 2; break;
            case SET_BTN_ALIAS_EDIT: lbl = L"Edit"; icon = 0; break;
            case SET_BTN_CANCEL: lbl = L"Cancel"; icon = 0; break;
            case SET_BTN_SVC_INSTALL: lbl = L"Install service"; icon = 0; break;
            case SET_BTN_SVC_UNINSTALL: lbl = L"Remove service"; icon = 0; break;
            case SET_BTN_SVC_JOURNAL: lbl = L"Create USN journal..."; icon = 0; break;
            case SET_BTN_INDEX_REBUILD: lbl = L"Rebuild index"; icon = 0; break;
            case SET_BTN_INDEX_DELETE: lbl = L"Delete index"; icon = 0; break;
            default: lbl = L""; icon = 0; break;
            }
            draw_button(g, &it->rect, lbl, icon,
                        hover_amount(st, SI_BUTTON, it->index),
                        it->index == SET_BTN_INDEX_REBUILD && !st->actions.rebuild_index ? st->tog_pos[SET_TOG_CONTENT]
                                                                                         : it->disabled ? 0.0f : 1.0f);
            break;
        }
        case SI_TEXT_SLOT: {
            const wchar_t *txt = (it->index == 0) ? st->edit_key : st->edit_target;
            const wchar_t *ph  = (it->index == 0) ? L"Shortcut (max. 4 characters)"
                                                  : L"Application name";
            if (it->index == 1) {   /* " - " separator left of the name slot */
                RECT s = { it->rect.left - SP(20), it->rect.top, it->rect.left, it->rect.bottom };
                text(g, FONT_BODY, L"-", s, GFX_CENTER | GFX_VCENTER, SET_TXT_60);
            }
            draw_text_slot(g, &it->rect, txt, ph,
                           st->edit_slot == it->index && st->caret_on);
            break;
        }
        default: break;
        }
    }

    switch (st->page) {
    case SET_PAGE_GENERAL: paint_general_text(st, g); break;
    case SET_PAGE_THEME:   paint_theme_text(g);   break;
    case SET_PAGE_DIRS:
    case SET_PAGE_FILE_ROOTS:
    case SET_PAGE_CONTENT_ROOTS:
    case SET_PAGE_FILE_EXCL: paint_dirs_text(st, g);       break;
    case SET_PAGE_CONTENT:   paint_content_text(st, g);       break;
    case SET_PAGE_FILES:     paint_files_text(st, g);         break;
    case SET_PAGE_ALIASES:   paint_aliases_text(g);   break;
    case SET_PAGE_BLACKLIST: paint_blacklist_text(g); break;
    default: break;
    }
}

void settings_paint(SettingsState *st)
{
    for (int attempt = 0; attempt < 2; attempt++) {
        if (!gfx_begin(st->surface, SET_PANEL_W, SET_PANEL_H, 0)) return;
        settings_draw(st, st->surface);
        if (gfx_end(st->surface)) return;
    }
}

static void draw_close(GfxSurface *g, SettingsState *st, const RECT *r)
{
    fill_rr(g, r, SET_CLOSE_R, lerp_argb(SET_ARGB_CLOSE_BG, SET_ARGB_HOVER_DARK,
                                         hover_amount(st, SI_CLOSE, 0)));
    /* 14px X centered. */
    float cx = (float)(r->left + r->right) / 2 + 0.5f, cy = (float)(r->top + r->bottom) / 2 + 0.5f;
    float k = SPF(7.0f), pen = SPF(1.5f);
    gfx_line(g, cx - k, cy - k, cx + k, cy + k, 0xCCFFFFFFu, pen);
    gfx_line(g, cx - k, cy + k, cx + k, cy - k, 0xCCFFFFFFu, pen);
}

static void draw_nav(GfxSurface *g, SettingsState *st, const SettingsItem *it)
{
    const RECT *r = &it->rect;
    bool selected = (st->page == it->index);
    float hover = hover_amount(st, SI_NAV, it->index);
    if (selected)          fill_rr(g, r, SET_NAV_R, SET_ARGB_NAV_SEL);
    else if (hover > 0.0f) fill_rr(g, r, SET_NAV_R, fade_argb(SET_ARGB_HOVER, hover));
    RECT t = { r->left + SET_LISTROW_PX, r->top, r->right, r->bottom };
    text(g, FONT_BODY, SET_NAV_LABELS[it->index], t, GFX_VCENTER, selected ? SET_TXT_WHITE : SET_TXT_80);
}

static void draw_revert(GfxSurface *g, SettingsState *st, const RECT *r)
{
    draw_button_bg(g, r, hover_amount(st, SI_REVERT, 0), 1.0f);
    text(g, FONT_BODY, L"Revert to Default", *r, GFX_CENTER | GFX_VCENTER, SET_TXT_80);
}
