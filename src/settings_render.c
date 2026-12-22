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
        st->scroll[p] = settings_is_list_page(p) ? st->scroll[p] / old_row * SET_LISTROW_H
                                                 : dpi_rescale(st->scroll[p], old_dpi, dpi);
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

static const wchar_t *SET_NAV_LABELS[SET_NAV_COUNT] = {
    L"General", L"Appearance", L"Apps", L"Files", L"Documents", L"Aliases", L"Hidden results"
};

static int body_w(const wchar_t *s) { return gfx_text_width(FONT_BODY, s, (int)wcslen(s)); }

/* ---- the row pages: what they say and which control each row has -------- */

typedef enum { RC_TOGGLE, RC_PILLS, RC_SLIDER, RC_FOLDERS, RC_SERVICE, RC_INDEX } RowControl;

typedef struct {
    RowControl control;
    int id;                  /* toggle id, pill group or folder page */
    const wchar_t *title;
    const wchar_t *desc;     /* NULL: none, or live text from row_desc */
} SettingsRow;

/* Most used first. */
static const SettingsRow ROWS_GENERAL[] = {
    { RC_TOGGLE, SET_TOG_STARTUP, L"Start with Windows", L"Opens fren when you sign in." },
    { RC_TOGGLE, SET_TOG_FULLSCREEN, L"Don't open over fullscreen apps",
      L"Alt+Space does nothing while a game or video is fullscreen." },
    { RC_TOGGLE, SET_TOG_SOUND, L"Sound effects",
      L"Plays quiet sounds as you open fren, browse and launch." },
};
static const SettingsRow ROWS_LOOK[] = {
    { RC_PILLS, SET_PG_COLOR, L"Color", NULL },
    { RC_PILLS, SET_PG_SHAPE, L"Corners", NULL },
    { RC_SLIDER, 0, L"Results shown", L"The most results the list can show at once." },
    { RC_TOGGLE, SET_TOG_POPULAR, L"Show most used apps", L"Shows the apps you open most under the search bar." },
};
static const SettingsRow ROWS_APPS[] = {
    { RC_TOGGLE, SET_TOG_SYSSHORTCUTS, L"Windows settings and tools",
      L"Finds settings pages, Control Panel and tools like Task Manager." },
    { RC_TOGGLE, SET_TOG_STEAM, L"Steam games", L"Finds your installed Steam games." },
    { RC_TOGGLE, SET_TOG_PF, L"Apps missing from the Start menu",
      L"Looks in Program Files. May also find apps you don't need." },
    { RC_FOLDERS, SET_PAGE_DIRS, L"Extra folders", L"Also finds everything in these folders, even with file search off." },
    { RC_PILLS, SET_PG_FREQ, L"Full rescan", L"fren notices most changes by itself. This catches the rest." },
};
static const SettingsRow ROWS_FILES[] = {
    { RC_TOGGLE, SET_TOG_FILES, L"Search files", NULL },
    { RC_FOLDERS, SET_PAGE_FILE_ROOTS, L"Folders to search", L"All drives, unless you choose folders." },
    { RC_FOLDERS, SET_PAGE_FILE_EXCL, L"Folders to skip", L"Left out of fren's own search, by name and by text." },
    { RC_TOGGLE, SET_TOG_HIDDEN, L"Include hidden files", L"Also finds hidden and system files." },
    { RC_TOGGLE, SET_TOG_EVERYTHING, L"Use Everything",
      L"Gets file results from the Everything app while it's running." },
    { RC_SERVICE, 0, L"Faster file search", NULL },
};
static const SettingsRow ROWS_DOCS[] = {
    { RC_TOGGLE, SET_TOG_CONTENT, L"Search inside documents",
      L"Type ? and some words to search the text of your files." },
    { RC_TOGGLE, SET_TOG_MIXED, L"Show in normal results", L"Lists documents below apps and files, without typing ?." },
    { RC_FOLDERS, SET_PAGE_CONTENT_ROOTS, L"Folders to search",
      L"The text is stored unencrypted in your Windows profile." },
    { RC_INDEX, 0, L"Search index", NULL },
};
#define MAX_ROWS 6
static const struct { const SettingsRow *rows; int n; } PAGE_ROWS[SET_NAV_COUNT] = {
    [SET_PAGE_GENERAL] = { ROWS_GENERAL, ARRAYSIZE(ROWS_GENERAL) },
    [SET_PAGE_LOOK]    = { ROWS_LOOK,    ARRAYSIZE(ROWS_LOOK) },
    [SET_PAGE_APPS]    = { ROWS_APPS,    ARRAYSIZE(ROWS_APPS) },
    [SET_PAGE_FILES]   = { ROWS_FILES,   ARRAYSIZE(ROWS_FILES) },
    [SET_PAGE_DOCS]    = { ROWS_DOCS,    ARRAYSIZE(ROWS_DOCS) },
};

bool settings_is_list_page(int page) { return page >= SET_NAV_COUNT || PAGE_ROWS[page].n == 0; }

int settings_parent_page(int page)
{
    switch (page) {
    case SET_PAGE_DIRS:          return SET_PAGE_APPS;
    case SET_PAGE_FILE_ROOTS:
    case SET_PAGE_FILE_EXCL:     return SET_PAGE_FILES;
    case SET_PAGE_CONTENT_ROOTS: return SET_PAGE_DOCS;
    default:                     return -1;
    }
}

int settings_list_top(int page) { return settings_parent_page(page) >= 0 ? SET_SUB_LIST_TOP : SET_LIST_TOP; }

/* The toggle that has to be on for this one to matter, or -1. */
static int toggle_parent(int id)
{
    if (id == SET_TOG_HIDDEN || id == SET_TOG_EVERYTHING) return SET_TOG_FILES;
    return id == SET_TOG_MIXED ? SET_TOG_CONTENT : -1;
}

/* Same for a whole row. */
static int row_parent(const SettingsRow *row)
{
    if (row->control == RC_TOGGLE) return toggle_parent(row->id);
    return row->control == RC_FOLDERS && row->id == SET_PAGE_FILE_ROOTS ? SET_TOG_FILES : -1;
}

/* Shared with settings.c's dispatch, so what is clicked is what is drawn. */
const IndexFrequency FREQ_PILL_ORDER[3] = { FREQ_ON_STARTUP, FREQ_EVERY_4_HOURS, FREQ_EVERY_HOUR };
const ColorThemeId COLOR_PILL_ORDER[3] = { COLOR_THEME_GLASS, COLOR_THEME_CHARCOAL, COLOR_THEME_CREAM };
const ShapeThemeId SHAPE_PILL_ORDER[2] = { SHAPE_THEME_DEFAULT, SHAPE_THEME_SHARP };
static const struct { int n; const wchar_t *label[3]; } PILLS[] = {
    [SET_PG_FREQ]  = { 3, { L"At startup", L"Every 4 hours", L"Every hour" } },
    [SET_PG_COLOR] = { 3, { L"Glass", L"Charcoal", L"Cream" } },
    [SET_PG_SHAPE] = { 2, { L"Round", L"Sharp" } },
};

static SettingsItem *push_item(SettingsItem *out, int *n, int max,
                               SettingsItemKind k, int idx, bool dis,
                               int l, int t, int r, int b)
{
    if (*n >= max) return NULL;
    SettingsItem *it = &out[*n];
    it->kind = k; it->index = idx; it->disabled = dis; it->clipped = false;
    it->rect.left = l; it->rect.top = t; it->rect.right = r; it->rect.bottom = b;
    (*n)++;
    return it;
}

/* Per-page content builders: append the items after the chrome. */
static void build_rows(SettingsState *st, SettingsItem *o, int *n, int max);
static void build_dirs(SettingsState *st, SettingsItem *o, int *n, int max);
static void build_aliases(SettingsState *st, SettingsItem *o, int *n, int max);
static void build_hidden(SettingsState *st, SettingsItem *o, int *n, int max);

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

static const wchar_t RESET_LABEL[] = L"Reset all settings";

/* The scrollbar thumb of the open page, when its content is taller than the viewport. */
static void push_scroll_thumb(SettingsState *st, SettingsItem *o, int *n, int max, int content_h)
{
    int vh = set_viewport_h(st->page);
    if (content_h <= vh) return;
    int thumb_h = set_scroll_thumb_h(vh, content_h);
    int top = settings_is_list_page(st->page) ? settings_list_top(st->page) : SET_CONTENT_Y;
    int y = top + st->scroll[st->page] * (set_scroll_track_len(vh) - thumb_h) / (content_h - vh);
    push_item(o, n, max, SI_SCROLL_THUMB, 0, false,
              SET_SCROLL_X - SP(2), y, SET_SCROLL_X - SP(2) + SET_SCROLL_THUMB_W, y + thumb_h);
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
    for (int i = 0; i < SET_NAV_COUNT; i++) {
        push_item(out, &n, max, SI_NAV, i, false,
                  SET_SIDEBAR_X, ny, SET_SIDEBAR_X + SET_SIDEBAR_W, ny + SET_NAV_H);
        ny += SET_NAV_H + SET_NAV_GAP;
    }

    /* Reset button (bottom-left, in the sidebar column). */
    {
        int bh = SET_BTN_H;
        int by = SET_PANEL_H - SET_PAD - bh;
        push_item(out, &n, max, SI_REVERT, 0, false,
                  SET_PAD, by, SET_PAD + body_w(RESET_LABEL) + SET_BTN_PX * 2, by + bh);
    }

    /* Page content (appended last = topmost for hit-test). */
    if (!settings_is_list_page(st->page))      build_rows(st, out, &n, max);
    else if (st->page == SET_PAGE_ALIASES)     build_aliases(st, out, &n, max);
    else if (st->page == SET_PAGE_HIDDEN)      build_hidden(st, out, &n, max);
    else                                       build_dirs(st, out, &n, max);
    return n;
}

/* First volume whose USN journal is absent, or 0. */
static wchar_t svc_absent_volume(const SvcStatusInfo *s)
{
    for (int i = 0; s->reachable && i < s->n; i++)
        if (s->vol[i].state == SVC_VOL_JOURNAL_ABSENT) return s->vol[i].letter;
    return 0;
}

static bool content_index_exists(void)
{
    wchar_t path[MAX_PATH];
    return content_indexer_db_path(path, MAX_PATH) && GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

static int path_list_count(const SettingsState *st, int page);
static void content_status_line(const SettingsState *st, wchar_t *out, size_t cch);

/* Button labels; icon: 0 none, 1 plus, 2 minus. */
static const wchar_t *button_label(int id, int *icon)
{
    *icon = 0;
    switch (id) {
    case SET_BTN_ADD_FOLDER:    *icon = 1; return L"Add folder";
    case SET_BTN_ALIAS_ADD:     *icon = 1; return L"Add alias";
    case SET_BTN_REMOVE_FOLDER:
    case SET_BTN_ALIAS_REMOVE:  *icon = 2; return L"Remove";
    case SET_BTN_BLOCK_REMOVE:  return L"Show again";
    case SET_BTN_ALIAS_EDIT:    return L"Edit";
    case SET_BTN_CANCEL:        return L"Cancel";
    case SET_BTN_SVC_INSTALL:   return L"Install";
    case SET_BTN_SVC_UNINSTALL: return L"Remove";
    case SET_BTN_SVC_JOURNAL:   return L"Set up drive...";
    case SET_BTN_INDEX_REBUILD: return L"Rebuild";
    case SET_BTN_INDEX_DELETE:  return L"Delete";
    default:                    return L"Change";   /* SET_BTN_OPEN_PAGE + page */
    }
}

static int button_w(int id)
{
    int icon;
    const wchar_t *label = button_label(id, &icon);
    return body_w(label) + SET_BTN_PX * 2 + (icon ? SET_BTN_ICON + SET_BTN_ICON_GAP : 0);
}

/* Adds an action-bar button and moves *x past it. */
static void push_bar_button(SettingsItem *o, int *n, int max, int id, bool disabled, int *x)
{
    int w = button_w(id);
    push_item(o, n, max, SI_BUTTON, id, disabled, *x, SET_BAR_Y, *x + w, SET_BAR_Y + SET_BTN_H);
    *x += w + SET_BTN_GAP;
}

/* The buttons of a row, left to right. */
static int row_buttons(const SettingsRow *row, int ids[2])
{
    if (row->control == RC_FOLDERS) { ids[0] = SET_BTN_OPEN_PAGE + row->id; return 1; }
    if (row->control == RC_INDEX) { ids[0] = SET_BTN_INDEX_REBUILD; ids[1] = SET_BTN_INDEX_DELETE; return 2; }
    if (row->control != RC_SERVICE) return 0;
    SvcStatusInfo s;
    int n = 0;
    svc_client_status_get(&s);
    if (svc_absent_volume(&s)) ids[n++] = SET_BTN_SVC_JOURNAL;
    ids[n++] = s.installed ? SET_BTN_SVC_UNINSTALL : SET_BTN_SVC_INSTALL;
    return n;
}

static bool row_button_disabled(const SettingsState *st, int id)
{
    if (id == SET_BTN_INDEX_REBUILD) return !st->cfg->content_search || st->actions.rebuild_index;
    if (id == SET_BTN_INDEX_DELETE)  return st->actions.delete_index || !content_index_exists();
    return id == SET_BTN_OPEN_PAGE + SET_PAGE_FILE_ROOTS && !st->cfg->index_files;
}

/* What a folder row shows left of its button. */
static void folder_summary(const SettingsState *st, int page, wchar_t *out, size_t cch)
{
    int n = path_list_count(st, page);
    if (n > 0) _snwprintf_s(out, cch, _TRUNCATE, L"%d folder%ls", n, n == 1 ? L"" : L"s");
    else wcscpy_s(out, cch, page == SET_PAGE_FILE_ROOTS ? L"All drives" : L"None");
}

static void service_status(wchar_t *out, size_t cch)
{
    SvcStatusInfo s;
    svc_client_status_get(&s);
    if (!s.installed)
        wcscpy_s(out, cch, L"Installs a Windows service that keeps a list of your files. Needs administrator permission.");
    else if (!s.reachable)
        wcscpy_s(out, cch, L"Installed, but not answering yet. It may still be starting.");
    else if (s.n == 0)
        wcscpy_s(out, cch, L"Installed, but it found no drives it can use.");
    else {
        wchar_t part[64], count[16];
        wcscpy_s(out, cch, L"Installed.");
        for (int i = 0; i < s.n; i++) {
            const SvcVolume *v = &s.vol[i];
            content_number_text((int)v->files, count);
            if (v->state == SVC_VOL_READY)
                _snwprintf_s(part, 64, _TRUNCATE, L" %c: %ls files.", v->letter, count);
            else
                _snwprintf_s(part, 64, _TRUNCATE, L" %c: %ls.", v->letter,
                             v->state == SVC_VOL_JOURNAL_ABSENT ? L"needs setup"
                             : v->state == SVC_VOL_ENUMERATING ? L"scanning" : L"error");
            wcsncat_s(out, cch, part, _TRUNCATE);
        }
        if (s.last_create == SVC_CREATE_ACCEPTED)
            wcsncat_s(out, cch, L" Setting up the drive.", _TRUNCATE);
        else if (s.last_create == SVC_CREATE_NOT_ALLOWED)
            wcsncat_s(out, cch, L" Setup refused: run fren as administrator.", _TRUNCATE);
        else if (s.last_create >= 0)
            wcsncat_s(out, cch, L" Drive setup failed.", _TRUNCATE);
    }
}

static void row_desc(const SettingsState *st, const SettingsRow *row, wchar_t *out, size_t cch)
{
    out[0] = L'\0';
    if (row->desc) wcscpy_s(out, cch, row->desc);
    else if (row->control == RC_SERVICE) service_status(out, cch);
    else if (row->control == RC_INDEX) content_status_line(st, out, cch);
    else if (row->control == RC_TOGGLE) {   /* Search files, with its live count */
        int n = (int)file_indexer_file_count();
        wchar_t count[16];
        bool busy = file_indexer_is_crawling();
        wcscpy_s(out, cch, L"Finds files and folders by name.");
        size_t len = wcslen(out);
        content_number_text(n, count);
        if (st->cfg->index_files && n)
            _snwprintf_s(out + len, cch - len, _TRUNCATE, L" %ls files listed%ls.", count, busy ? L", updating" : L"");
        else if (st->cfg->index_files && busy)
            wcscat_s(out, cch, L" Scanning your drives...");
    }
}

/* Lines `s` takes when wrapped at `w`. */
static int wrap_lines(const wchar_t *s, int w)
{
    int lines = 0;
    while (*s) {
        const wchar_t *end = wcschr(s, L'\n');
        if (!end) end = s + wcslen(s);
        lines++;
        if (gfx_text_width(FONT_BODY, s, (int)(end - s)) > w) {
            const wchar_t *line = s, *word = s;
            while (word < end) {
                const wchar_t *e = word;
                while (e < end && *e != L' ') e++;
                if (word > line && gfx_text_width(FONT_BODY, line, (int)(e - line)) > w) { lines++; line = word; }
                word = e < end ? e + 1 : end;
            }
        }
        s = *end ? end + 1 : end;
    }
    return lines;
}

#define ROW_TITLE_H  SP(20)
#define ROW_GAP      SP(20)
#define ROW_TEXT_GAP SP(20)   /* between a row's text and its control */

typedef struct {
    int  top, h;            /* unscrolled, from the top of the page */
    int  text_right;
    wchar_t desc[512];
} RowBox;

static int pills_w(int group)
{
    int w = (PILLS[group].n - 1) * SET_PILL_GAP;
    for (int i = 0; i < PILLS[group].n; i++) w += body_w(PILLS[group].label[i]) + SET_PILL_PX * 2;
    return w;
}

static int row_control_w(const SettingsState *st, const SettingsRow *row)
{
    int ids[2], w = 0, n = row_buttons(row, ids);
    if (row->control == RC_TOGGLE) return SET_TOGGLE_W;
    if (row->control == RC_PILLS)  return pills_w(row->id);
    if (row->control == RC_SLIDER) return SET_SLIDER_W + SET_SLIDER_VALUE_W;
    for (int i = 0; i < n; i++) w += button_w(ids[i]) + (i ? SET_BTN_GAP : 0);
    if (row->control == RC_FOLDERS) {
        wchar_t sum[32];
        folder_summary(st, row->id, sum, 32);
        w += body_w(sum) + SET_BTN_GAP;
    }
    return w;
}

/* Lays out the open row page; returns its height. Everything that needs a row's place
 * (hit rects, text, scrolling) gets it from here. */
static int layout_rows(const SettingsState *st, RowBox *box)
{
    int y = 0, n = PAGE_ROWS[st->page].n;
    for (int i = 0; i < n; i++) {
        const SettingsRow *row = &PAGE_ROWS[st->page].rows[i];
        RowBox *b = &box[i];
        row_desc(st, row, b->desc, ARRAYSIZE(b->desc));
        b->text_right = SET_ROW_RIGHT - row_control_w(st, row) - ROW_TEXT_GAP;
        b->top = y;
        b->h = b->desc[0] ? ROW_TITLE_H + wrap_lines(b->desc, b->text_right - SET_CONTENT_X) * SET_BODY_H
                          : SET_BTN_H;
        y += b->h + ROW_GAP;
    }
    return y;   /* the last gap is the bottom padding */
}

static void build_rows(SettingsState *st, SettingsItem *o, int *n, int max)
{
    RowBox box[MAX_ROWS];
    int first = *n, height = layout_rows(st, box);
    for (int i = 0; i < PAGE_ROWS[st->page].n; i++) {
        const SettingsRow *row = &PAGE_ROWS[st->page].rows[i];
        int top = SET_CONTENT_Y + box[i].top - st->scroll[st->page], mid = top + box[i].h / 2;
        switch (row->control) {
        case RC_TOGGLE: {
            int parent = toggle_parent(row->id);
            bool off = (parent == SET_TOG_FILES && !st->cfg->index_files) ||
                       (parent == SET_TOG_CONTENT && !st->cfg->content_search);
            push_item(o, n, max, SI_TOGGLE, row->id, off, SET_CONTENT_X, top, SET_ROW_RIGHT, top + box[i].h);
            break;
        }
        case RC_PILLS: {
            int x = SET_ROW_RIGHT - pills_w(row->id), y = mid - SET_PILL_H / 2;
            for (int p = 0; p < PILLS[row->id].n; p++) {
                int w = body_w(PILLS[row->id].label[p]) + SET_PILL_PX * 2;
                push_item(o, n, max, SI_PILL, SET_PILL_ENCODE(row->id, p), false, x, y, x + w, y + SET_PILL_H);
                x += w + SET_PILL_GAP;
            }
            break;
        }
        case RC_SLIDER: {
            int x = SET_ROW_RIGHT - SET_SLIDER_VALUE_W - SET_SLIDER_W;
            push_item(o, n, max, SI_SLIDER, 0, false, x, mid - SP(14), x + SET_SLIDER_W, mid + SP(14));
            break;
        }
        default: {
            int ids[2], x = SET_ROW_RIGHT, y = mid - SET_BTN_H / 2;
            for (int b = row_buttons(row, ids) - 1; b >= 0; b--) {
                int w = button_w(ids[b]);
                push_item(o, n, max, SI_BUTTON, ids[b], row_button_disabled(st, ids[b]), x - w, y, x, y + SET_BTN_H);
                x -= w + SET_BTN_GAP;
            }
            break;
        }
        }
    }
    for (int i = first; i < *n; i++) o[i].clipped = true;
    push_scroll_thumb(st, o, n, max, height);
}

int settings_slider_value(const RECT *r, int mx)
{
    int x0 = r->left + SET_SLIDER_KNOB / 2, w = r->right - r->left - SET_SLIDER_KNOB;
    int steps = SHOWN_RESULTS_MAX - SHOWN_RESULTS_MIN;
    int v = mx <= x0 ? 0 : ((mx - x0) * steps + w / 2) / w;
    return SHOWN_RESULTS_MIN + (v > steps ? steps : v);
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
    int sc  = st->scroll[page];
    int top = settings_list_top(page);
    int vb  = top + set_viewport_h(page);

    push_item(o, n, max, SI_BACK, 0, false, SET_CONTENT_X, SET_CONTENT_Y,
              SET_CONTENT_X + body_w(L"Back") + SET_BTN_PX * 2 + SP(16), SET_CONTENT_Y + SET_BTN_H);
    for (int i = 0; i < count; i++) {
        int ry = top - sc + i * SET_LISTROW_H;
        if (ry < top || ry + SET_LISTROW_H > vb) continue;   /* row-snapped window */
        push_item(o, n, max, SI_LIST_ROW, i, false,
                  SET_CONTENT_X, ry, SET_ROW_RIGHT, ry + SET_LISTROW_H);
    }
    push_scroll_thumb(st, o, n, max, count * SET_LISTROW_H);

    int x = SET_BAR_X0;
    push_bar_button(o, n, max, SET_BTN_ADD_FOLDER, false, &x);
    push_bar_button(o, n, max, SET_BTN_REMOVE_FOLDER, st->list_sel < 0, &x);
}

/* Row text per list page. */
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
    if (st->page == SET_PAGE_HIDDEN && st->blocklist) {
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

    push_scroll_thumb(st, o, n, max, vis * SET_LISTROW_H);

    int x = SET_BAR_X0;
    if (st->editing) {
        push_bar_button(o, n, max, SET_BTN_CANCEL, false, &x);
    } else {
        push_bar_button(o, n, max, SET_BTN_ALIAS_ADD, false, &x);
        push_bar_button(o, n, max, SET_BTN_ALIAS_EDIT, st->list_sel < 0, &x);
        push_bar_button(o, n, max, SET_BTN_ALIAS_REMOVE, st->list_sel < 0, &x);
    }
}
static void build_hidden(SettingsState *st, SettingsItem *o, int *n, int max)
{
    BlockList *bl = st->blocklist;
    int sc  = st->scroll[SET_PAGE_HIDDEN];
    int top = SET_LIST_TOP;
    int vb  = top + set_viewport_h(SET_PAGE_HIDDEN);
    int count = bl ? bl->count : 0;

    for (int i = 0; i < count; i++) {
        int ry = top - sc + i * SET_LISTROW_H;
        if (ry < top || ry + SET_LISTROW_H > vb) continue;
        push_item(o, n, max, SI_LIST_ROW, i, false,
                  SET_CONTENT_X, ry, SET_ROW_RIGHT, ry + SET_LISTROW_H);
    }

    push_scroll_thumb(st, o, n, max, count * SET_LISTROW_H);

    int x = SET_BAR_X0;
    push_bar_button(o, n, max, SET_BTN_BLOCK_REMOVE, st->list_sel < 0, &x);
}

static int set_viewport_h(int page)
{
    if (!settings_is_list_page(page)) return SET_CONTENT_BOTTOM - SET_CONTENT_Y;
    return (SET_LIST_DIV_Y - settings_list_top(page)) / SET_LISTROW_H * SET_LISTROW_H;   /* whole rows */
}

int settings_content_height(SettingsState *st)
{
    if (!settings_is_list_page(st->page)) {
        RowBox box[MAX_ROWS];
        return layout_rows(st, box);
    }
    switch (st->page) {
    case SET_PAGE_ALIASES: {
        int c = alias_active_count(st->aliases);
        if (st->editing && st->edit_index < 0) c += 1;
        return c * SET_LISTROW_H;
    }
    case SET_PAGE_HIDDEN:
        return st->blocklist ? st->blocklist->count * SET_LISTROW_H : 0;
    default: return path_list_count(st, st->page) * SET_LISTROW_H;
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
    int top = settings_is_list_page(st->page) ? settings_list_top(st->page) : SET_CONTENT_Y;
    int rel = (cursor_y - st->drag_offset) - top;
    int s = rel * maxs / track;
    if (settings_is_list_page(st->page)) {   /* list pages snap to whole rows */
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
    t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;   /* a toggle overshoots */
    int v = (int)(GetRValue(a) + (GetRValue(b) - GetRValue(a)) * t + 0.5f);
    return RGB(v, v, v);
}

/* t and tail are the knob's front and back edge: 0 = off (left), 1 = on (right). While it
 * moves they are apart, and the knob is that much longer and slightly flatter. */
static void draw_toggle(GfxSurface *g, const RECT *row, float t, float tail, float enabled, float hover)
{
    int y = (row->top + row->bottom - SET_TOGGLE_H) / 2;
    const RECT box = { row->right - SET_TOGGLE_W, y, row->right, y + SET_TOGGLE_H }, *r = &box;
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
    float kx = (float)r->left + SET_TOGGLE_INSET + (t < tail ? t : tail) * travel;
    float stretch = (t < tail ? tail - t : t - tail) * travel, h = ks - stretch * 0.2f;
    gfx_fill_rrect(g, kx, (float)(r->top + r->bottom) / 2 - h / 2, ks + stretch, h, SET_TOGGLE_KNOB_R, knob);
}

/* `value` may be between two stops while the knob moves. */
static void draw_slider(GfxSurface *g, const RECT *r, float value, int shown, float hover)
{
    float h = SET_SLIDER_TRACK, y = (float)(r->top + r->bottom) / 2, k = (float)SET_SLIDER_KNOB;
    float w = (float)(r->right - r->left), t = (value - SHOWN_RESULTS_MIN) / (SHOWN_RESULTS_MAX - SHOWN_RESULTS_MIN);
    float kx = r->left + t * (w - k);
    wchar_t num[8];
    gfx_fill_rrect(g, (float)r->left, y - h / 2, w, h, h / 2, SET_ARGB_SLIDER_TRACK);
    gfx_fill_rrect(g, (float)r->left, y - h / 2, kx - r->left + k / 2, h, h / 2, SET_ARGB_ACCENT);
    gfx_fill_rrect(g, kx, y - k / 2, k, k, SET_TOGGLE_R, lerp_argb(0xFFFFFFFFu, 0xFFFFD9CAu, hover));
    _snwprintf_s(num, 8, _TRUNCATE, L"%d", shown);
    RECT n = { r->right, r->top, r->right + SET_SLIDER_VALUE_W, r->bottom };
    n.left = n.right - body_w(num);
    text(g, FONT_BODY, num, n, GFX_VCENTER, SET_TXT_WHITE);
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
    int parent = toggle_parent(id);
    if (parent >= 0 && !toggle_on(st, parent)) return false;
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
    case SET_TOG_MIXED:      return st->cfg->content_mixed;
    default:                 return false;
    }
}

void settings_anim_init(SettingsState *st)
{
    for (int id = 0; id < SET_TOG_COUNT; id++) {
        st->tog_pos[id] = st->tog_tail[id] = st->tog_to[id] = toggle_on(st, id) ? 1.0f : 0.0f;
        st->tog_anim[id] = false;
        st->tog_t0[id] = 0;
    }
    st->slider  = (MotionTween){ (float)st->cfg->max_results, (float)st->cfg->max_results, 0, 0 };
    st->page_in = (MotionTween){ 1.0f, 1.0f, 0, 0 };
}

void settings_anim_sync(SettingsState *st)
{
    DWORD now = GetTickCount();
    for (int id = 0; id < SET_TOG_COUNT; id++) {
        float to = toggle_on(st, id) ? 1.0f : 0.0f;
        if (to == st->tog_to[id]) continue;
        st->tog_from[id] = st->tog_pos[id];   /* ease from wherever it sits now */
        st->tog_tail_from[id] = st->tog_tail[id];
        st->tog_to[id] = to;
        st->tog_t0[id] = now;
        st->tog_anim[id] = true;
    }
    if (st->slider.to != (float)st->cfg->max_results)
        motion_to(&st->slider, (float)st->cfg->max_results, now, motion_duration(MOTION_SELECT_MS));
}

bool settings_anim_tick(SettingsState *st)
{
    DWORD now = GetTickCount();
    bool active = false;
    for (int id = 0; id < SET_TOG_COUNT; id++) {
        if (!st->tog_anim[id]) continue;
        float from = st->tog_from[id], tail = st->tog_tail_from[id], to = st->tog_to[id];
        DWORD dur = motion_duration(MOTION_TOGGLE_MS), ms = now - st->tog_t0[id];
        if (!dur || ms >= dur + MOTION_TOGGLE_LAG_MS) {
            st->tog_pos[id] = st->tog_tail[id] = to;
            st->tog_anim[id] = false;
        } else {
            st->tog_pos[id]  = from + (to - from) * motion_toggle((float)ms / dur);
            st->tog_tail[id] = tail + (to - tail) * motion_toggle(((float)ms - MOTION_TOGGLE_LAG_MS) / dur);
            active = true;
        }
    }
    return active || !motion_done(&st->slider, now) || !motion_done(&st->page_in, now)
                  || !motion_done(&st->hover_in, now)
                  || !motion_done(&st->hover_out, now);
}

static bool pill_selected(SettingsState *st, int idx)
{
    int g = SET_PILL_GROUP(idx), o = SET_PILL_OPTION(idx);
    if (g == SET_PG_FREQ)  return st->cfg->index_frequency == FREQ_PILL_ORDER[o];
    if (g == SET_PG_COLOR) return st->cfg->color_theme == COLOR_PILL_ORDER[o];
    if (g == SET_PG_SHAPE) return st->cfg->shape_theme == SHAPE_PILL_ORDER[o];
    return false;
}

static void content_status_line(const SettingsState *st, wchar_t *out, size_t cch)
{
    ContentStatus cs;
    wchar_t part[64];
    content_indexer_status(&cs);
    if (st->actions.delete_index && !st->cfg->content_search)
        wcscpy_s(out, cch, L"The index is deleted when you close Settings.");
    else if (!st->cfg->content_search)
        wcscpy_s(out, cch, L"Document search is off.");
    else if (st->cfg->content_root_count == 0)
        wcscpy_s(out, cch, L"No folders chosen yet.");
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
        wcscat_s(out, cch, L"\nPDF files are skipped: Windows' PDF filter is missing.");
}

/* Titles and descriptions; dx is the page slide. */
static void paint_rows_text(SettingsState *st, GfxSurface *g, int dx)
{
    RowBox box[MAX_ROWS];
    layout_rows(st, box);
    for (int i = 0; i < PAGE_ROWS[st->page].n; i++) {
        const SettingsRow *row = &PAGE_ROWS[st->page].rows[i];
        const RowBox *b = &box[i];
        int y = SET_CONTENT_Y + b->top - st->scroll[st->page], x = SET_CONTENT_X + dx, parent = row_parent(row);
        float on = parent >= 0 ? st->tog_pos[parent] : 1.0f;   /* dims with the toggle it depends on */
        bool desc = b->desc[0] != L'\0';
        RECT t = { x, y, b->text_right + dx, y + (desc ? ROW_TITLE_H : b->h) };
        text(g, FONT_BODY, row->title, t, desc ? 0 : GFX_VCENTER, lerp_txt(SET_TXT_40, SET_TXT_WHITE, on));
        RECT d = { x, y + ROW_TITLE_H, b->text_right + dx, y + b->h };
        if (desc) text(g, FONT_BODY, b->desc, d, GFX_WRAP, lerp_txt(SET_TXT_40, SET_TXT_60, on));
        if (row->control == RC_FOLDERS) {
            wchar_t sum[32];
            folder_summary(st, row->id, sum, 32);
            RECT s = { b->text_right + ROW_TEXT_GAP + dx, y, SET_ROW_RIGHT + dx, y + b->h };
            text(g, FONT_BODY, sum, s, GFX_VCENTER, lerp_txt(SET_TXT_40, SET_TXT_80, on));
        }
    }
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

/* Shared surface of the action buttons and Reset. */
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
    /* A row page's track rides its content viewport; list pages keep the track
     * between the description and the action-bar divider. */
    bool list = settings_is_list_page(page);
    int top = list ? settings_list_top(page) : SET_CONTENT_Y;
    int len = set_scroll_track_len((list ? SET_LIST_DIV_Y : SET_CONTENT_BOTTOM) - top);
    RECT track = { SET_SCROLL_X, top, SET_SCROLL_X + dpi_hairline(g_settings_dpi), top + len };
    fill_rr(g, &track, 0.0f, SET_ARGB_SCROLL_TRACK);
    fill_rr(g, thumb, SET_SCROLL_THUMB_R, SET_ARGB_SCROLL_THUMB);
}

/* A list page's description, its action-bar divider and what an empty list means. */
static void paint_list_text(SettingsState *st, GfxSurface *g, int dx)
{
    static const wchar_t *TITLES[SET_PAGE_COUNT] = {
        [SET_PAGE_DIRS] = L"Extra folders", [SET_PAGE_FILE_ROOTS] = L"Folders to search",
        [SET_PAGE_FILE_EXCL] = L"Folders to skip", [SET_PAGE_CONTENT_ROOTS] = L"Folders to search",
    };
    static const wchar_t *DESCS[SET_PAGE_COUNT] = {
        [SET_PAGE_ALIASES] = L"Type a few letters to jump to an app, like \"ff\" for Firefox.",
        [SET_PAGE_HIDDEN]  = L"To hide a result, select it and press Shift+Del.",
        [SET_PAGE_DIRS] = L"Everything in these folders can be found, even with file search off.",
        [SET_PAGE_FILE_ROOTS] = L"File search only looks in these folders and drives. Results from the Everything app "
                                L"or the Windows service can still come from anywhere.",
        [SET_PAGE_FILE_EXCL] = L"File and document search skip these folders and everything in them. The Everything app "
                               L"and the Windows service can still find files there.",
        [SET_PAGE_CONTENT_ROOTS] = L"Documents in these folders are searched by their text, which is stored unencrypted "
                                   L"in your Windows profile.",
    };
    static const wchar_t *EMPTY[SET_PAGE_COUNT] = {
        [SET_PAGE_ALIASES] = L"No aliases yet.", [SET_PAGE_HIDDEN] = L"Nothing is hidden.",
        [SET_PAGE_DIRS] = L"No extra folders.", [SET_PAGE_FILE_ROOTS] = L"All drives are searched.",
        [SET_PAGE_FILE_EXCL] = L"No folders are skipped.", [SET_PAGE_CONTENT_ROOTS] = L"No folders chosen yet.",
    };
    int page = st->page, top = settings_list_top(page), y = SET_CONTENT_Y, x = SET_CONTENT_X + dx;
    if (TITLES[page]) {
        int bx = x + body_w(L"Back") + SET_BTN_PX * 2 + SP(16) + SET_BTN_GAP;
        text(g, FONT_BODY, TITLES[page], (RECT){ bx, y, SET_ROW_RIGHT + dx, y + SET_BTN_H }, GFX_VCENTER, SET_TXT_WHITE);
        y += SET_BTN_H + SP(8);
    }
    text(g, FONT_BODY, DESCS[page], (RECT){ x, y, SET_ROW_RIGHT + dx, top - SP(4) }, GFX_WRAP, SET_TXT_60);
    if (settings_content_height(st) == 0)
        text(g, FONT_BODY, EMPTY[page], (RECT){ x + SET_LISTROW_PX, top, SET_ROW_RIGHT + dx, top + SET_LISTROW_H },
             GFX_VCENTER, SET_TXT_40);
    divider(g, SET_BAR_X0 + dx, SET_CONTENT_RIGHT, SET_LIST_DIV_Y);
}

static void draw_back(GfxSurface *g, const RECT *r, float hover);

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

static void draw_close(GfxSurface *g, SettingsState *st, const RECT *r);
static void draw_nav(GfxSurface *g, SettingsState *st, const SettingsItem *it);
static void draw_revert(GfxSurface *g, SettingsState *st, const RECT *r);

void settings_draw(SettingsState *st, GfxSurface *g)
{
    RECT tr = { SET_PAD, SET_PAD, SP(400), SET_PAD + SP(36) };
    text(g, FONT_TITLE, L"Settings", tr, 0, SET_TXT_40);
    divider(g, SET_PAD, SET_CONTENT_RIGHT, SET_HEADER_DIV_Y);

    /* A folder page and its parent slide past each other: the new one comes in from its side. */
    float in = motion_value(&st->page_in, GetTickCount());
    int dx = (int)(SP(8) * (1.0f - in) * st->page_dir);
    RECT page = { SET_CONTENT_X - SP(8), SET_CONTENT_Y, SET_PANEL_W, SET_PANEL_H };
    RECT view = { SET_CONTENT_X - SP(8), SET_CONTENT_Y, SET_CONTENT_RIGHT, SET_CONTENT_BOTTOM };
    bool in_page = false, rows = !settings_is_list_page(st->page);

    SettingsItem items[SET_MAX_ITEMS];
    int n = settings_build_items(st, items, SET_MAX_ITEMS);
    for (int i = 0; i < n; i++) {
        SettingsItem *it = &items[i];
        bool chrome = it->kind == SI_CLOSE || it->kind == SI_NAV || it->kind == SI_REVERT;
        if (!chrome) OffsetRect(&it->rect, dx, 0);
        if (!chrome && !in_page) {   /* the chrome comes first */
            in_page = true;
            if (in < 1.0f) gfx_push_opacity(g, page, in);
        }
        if (it->clipped) gfx_push_clip(g, view);
        switch (it->kind) {
        case SI_CLOSE:  draw_close(g, st, &it->rect); break;
        case SI_NAV:    draw_nav(g, st, it); break;
        case SI_REVERT: draw_revert(g, st, &it->rect); break;
        case SI_TOGGLE:
            draw_toggle(g, &it->rect, st->tog_pos[it->index], st->tog_tail[it->index],
                        toggle_parent(it->index) >= 0 ? st->tog_pos[toggle_parent(it->index)] : 1.0f,
                        hover_amount(st, SI_TOGGLE, it->index));
            break;
        case SI_PILL:
            draw_pill(g, &it->rect, PILLS[SET_PILL_GROUP(it->index)].label[SET_PILL_OPTION(it->index)],
                      pill_selected(st, it->index), hover_amount(st, SI_PILL, it->index));
            break;
        case SI_SLIDER:
            draw_slider(g, &it->rect, motion_value(&st->slider, GetTickCount()), st->cfg->max_results,
                        st->slider_drag ? 1.0f : hover_amount(st, SI_SLIDER, 0));
            break;
        case SI_BACK: draw_back(g, &it->rect, hover_amount(st, SI_BACK, 0)); break;
        case SI_LIST_ROW:
            draw_list_row(g, &it->rect, list_row_text(st, it->index),
                          st->list_sel == it->index, hover_amount(st, SI_LIST_ROW, it->index),
                          st->page == SET_PAGE_ALIASES);
            break;
        case SI_SCROLL_THUMB:
            draw_scroll(g, st->page, &it->rect);
            break;
        case SI_BUTTON: {
            int icon;
            const wchar_t *lbl = button_label(it->index, &icon);
            float on = it->disabled ? 0.0f : 1.0f;
            if (it->index == SET_BTN_INDEX_REBUILD && !st->actions.rebuild_index) on = st->tog_pos[SET_TOG_CONTENT];
            if (it->index == SET_BTN_OPEN_PAGE + SET_PAGE_FILE_ROOTS)             on = st->tog_pos[SET_TOG_FILES];
            draw_button(g, &it->rect, lbl, icon, hover_amount(st, SI_BUTTON, it->index), on);
            break;
        }
        case SI_TEXT_SLOT: {
            const wchar_t *txt = (it->index == 0) ? st->edit_key : st->edit_target;
            const wchar_t *ph  = (it->index == 0) ? L"Alias (max. 4)"
                                                  : L"App name";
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
        if (it->clipped) gfx_pop_clip(g);
    }

    if (rows) {
        gfx_push_clip(g, view);
        paint_rows_text(st, g, dx);
        gfx_pop_clip(g);
    } else {
        paint_list_text(st, g, dx);
    }
    if (in_page && in < 1.0f) gfx_pop_opacity(g);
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

static void draw_back(GfxSurface *g, const RECT *r, float hover)
{
    draw_button_bg(g, r, hover, 1.0f);
    float x = (float)(r->left + SET_BTN_PX) + 0.5f, y = (float)(r->top + r->bottom) / 2 + 0.5f;
    float k = SPF(4.0f), pen = SPF(1.5f);
    gfx_line(g, x + k, y - k, x, y, 0xCCFFFFFFu, pen);
    gfx_line(g, x, y, x + k, y + k, 0xCCFFFFFFu, pen);
    text(g, FONT_BODY, L"Back", (RECT){ r->left + SET_BTN_PX + SP(16), r->top, r->right, r->bottom },
         GFX_VCENTER, SET_TXT_80);
}

static void draw_nav(GfxSurface *g, SettingsState *st, const SettingsItem *it)
{
    const RECT *r = &it->rect;
    bool selected = st->page == it->index || settings_parent_page(st->page) == it->index;
    float hover = hover_amount(st, SI_NAV, it->index);
    if (selected)          fill_rr(g, r, SET_NAV_R, SET_ARGB_NAV_SEL);
    else if (hover > 0.0f) fill_rr(g, r, SET_NAV_R, fade_argb(SET_ARGB_HOVER, hover));
    RECT t = { r->left + SET_LISTROW_PX, r->top, r->right, r->bottom };
    text(g, FONT_BODY, SET_NAV_LABELS[it->index], t, GFX_VCENTER, selected ? SET_TXT_WHITE : SET_TXT_80);
}

static void draw_revert(GfxSurface *g, SettingsState *st, const RECT *r)
{
    draw_button_bg(g, r, hover_amount(st, SI_REVERT, 0), 1.0f);
    text(g, FONT_BODY, RESET_LABEL, *r, GFX_CENTER | GFX_VCENTER, SET_TXT_80);
}
