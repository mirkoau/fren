#include "settings.h"
#include "settings_widgets.h"
#include "svc_client.h"
#include "svc_install.h"
#include <dwmapi.h>
#include <wchar.h>
#include <string.h>
#include <wctype.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <objbase.h>

#pragma comment(lib, "dwmapi.lib")

/* ---- acrylic (undocumented; mirror window.c) --------------------------- */
typedef enum { ACCENT_DISABLED = 0, ACCENT_ENABLE_ACRYLICBLURBEHIND = 4 } ACCENT_STATE;
typedef struct { ACCENT_STATE AccentState; DWORD AccentFlags; DWORD GradientColor; DWORD AnimationId; } ACCENT_POLICY;
typedef struct { DWORD Attrib; PVOID pvData; SIZE_T cbData; } WINDOWCOMPOSITIONATTRIBDATA;
typedef BOOL (WINAPI *pfnSWCA)(HWND, WINDOWCOMPOSITIONATTRIBDATA *);

static void settings_apply_acrylic(HWND hwnd)
{
    static pfnSWCA p = NULL;
    if (!p) {
        HMODULE u = GetModuleHandleW(L"user32.dll");
        if (u) p = (pfnSWCA)GetProcAddress(u, "SetWindowCompositionAttribute");
    }
    if (!p) return;
    ACCENT_POLICY ap = { ACCENT_ENABLE_ACRYLICBLURBEHIND, 0, SET_ACRYLIC_TINT, 0 };
    WINDOWCOMPOSITIONATTRIBDATA d = { 19 /* WCA_ACCENT_POLICY */, &ap, sizeof(ap) };
    p(hwnd, &d);
}

static const wchar_t SETTINGS_CLASS[] = L"FrenSettings";
#define SET_CARET_TIMER 1
#define SET_ANIM_TIMER  2
#define SET_STATUS_TIMER 3   /* refreshes "Indexed N files" while that page is open */

/* Defined further down; settings_do_revert resets edit state and stops the
 * caret timer for consistency even though revert is unreachable mid-edit. */
static void settings_caret_stop(SettingsState *st);

static int settings_hit_test(int mx, int my,
                             SettingsItem *items, int n)
{
    /* topmost wins: scan from the end (content appended last). */
    for (int i = n - 1; i >= 0; i--) {
        const RECT *r = &items[i].rect;
        if (mx >= r->left && mx < r->right && my >= r->top && my < r->bottom)
            return i;
    }
    return -1;
}

static void settings_do_revert(SettingsState *st)
{
    int r = MessageBoxW(st->hwnd,
        L"Reset all fren settings to defaults? This clears your aliases, "
        L"blocked entries, and indexed folders.",
        L"Revert to Default", MB_YESNO | MB_ICONWARNING);
    if (r != IDYES) return;
    config_defaults(st->cfg);
    if (st->aliases) aliases_restore_defaults(st->aliases);
    if (st->blocklist) blocklist_clear(st->blocklist);
    st->list_sel = -1;
    st->editing = false;
    settings_caret_stop(st);
    InvalidateRect(st->hwnd, NULL, TRUE);
}

/* Click dispatch for chrome items; page items handled in later tasks via
 * settings_dispatch_page (declared here, defined as a stub until Task 4). */
static bool settings_dispatch_page(SettingsState *st, const SettingsItem *it);
static bool settings_dispatch_button(SettingsState *st, int id);
static void settings_alias_paste(SettingsState *st);
static void settings_ensure_visible(SettingsState *st);

static bool settings_dispatch_page(SettingsState *st, const SettingsItem *it)
{
    if (it->kind == SI_TOGGLE) {
        switch (it->index) {
        case SET_TOG_STARTUP:
            st->cfg->open_on_startup = !st->cfg->open_on_startup; return true;
        case SET_TOG_FULLSCREEN:
            st->cfg->block_on_fullscreen = !st->cfg->block_on_fullscreen; return true;
        case SET_TOG_STEAM:
            st->cfg->index_steam = !st->cfg->index_steam; return true;
        case SET_TOG_PF:
            st->cfg->index_program_files = !st->cfg->index_program_files; return true;
        case SET_TOG_POPULAR:
            st->cfg->show_popular = !st->cfg->show_popular; return true;
        case SET_TOG_SOUND:
            st->cfg->sound_effects = !st->cfg->sound_effects; return true;
        case SET_TOG_SYSSHORTCUTS:
            st->cfg->index_system_shortcuts = !st->cfg->index_system_shortcuts; return true;
        case SET_TOG_FILES:
            st->cfg->index_files = !st->cfg->index_files; return true;
        case SET_TOG_EVERYTHING:
            st->cfg->use_everything = !st->cfg->use_everything; return true;
        case SET_TOG_HIDDEN:
            st->cfg->file_include_hidden = !st->cfg->file_include_hidden; return true;
        case SET_TOG_CONTENT:
            st->cfg->content_search = !st->cfg->content_search; return true;
        case SET_TOG_MIXED:
            st->cfg->content_mixed = !st->cfg->content_mixed; return true;
        default: return false;
        }
    }
    if (it->kind == SI_PILL) {
        int grp = SET_PILL_GROUP(it->index), o = SET_PILL_OPTION(it->index);
        /* Shared order tables (settings_widgets.h) — same arrays the render
         * side uses for pill selection, so click value == drawn-selected value. */
        if (grp == SET_PG_FREQ)  { st->cfg->index_frequency = FREQ_PILL_ORDER[o];  return true; }
        if (grp == SET_PG_COLOR) { st->cfg->color_theme     = COLOR_PILL_ORDER[o]; return true; }
        if (grp == SET_PG_SHAPE) { st->cfg->shape_theme     = SHAPE_PILL_ORDER[o]; return true; }
        if (grp == SET_PG_RESULTS) { st->cfg->max_results = SHOWN_RESULTS_MIN + o; return true; }
    }
    return false;
}

/* The path-list pages (indexed dirs, file locations, excluded folders, text folders)
 * differ only in their backing array. */
typedef struct {
    wchar_t (*paths)[MAX_PATH];
    int *count;
    int  max;
} PathList;

static bool path_list_for_page(SettingsState *st, int page, PathList *pl)
{
    switch (page) {
    case SET_PAGE_DIRS:
        *pl = (PathList){ st->cfg->indexed_directories, &st->cfg->indexed_dir_count, MAX_INDEXED_DIRS };
        return true;
    case SET_PAGE_FILE_ROOTS:
        *pl = (PathList){ st->cfg->file_roots, &st->cfg->file_root_count, MAX_FILE_ROOTS };
        return true;
    case SET_PAGE_FILE_EXCL:
        *pl = (PathList){ st->cfg->file_excludes, &st->cfg->file_exclude_count, MAX_FILE_EXCLUDES };
        return true;
    case SET_PAGE_CONTENT_ROOTS:
        *pl = (PathList){ st->cfg->content_roots, &st->cfg->content_root_count, MAX_CONTENT_ROOTS };
        return true;
    default:
        return false;
    }
}

static bool settings_add_directory(SettingsState *st)
{
    PathList pl;
    if (!path_list_for_page(st, st->page, &pl) || *pl.count >= pl.max) return false;
    IFileDialog *pfd = NULL;
    HRESULT hr = CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER,
                                  &IID_IFileOpenDialog, (void **)&pfd);
    if (FAILED(hr)) return false;
    bool added = false;
    DWORD opt; pfd->lpVtbl->GetOptions(pfd, &opt);
    pfd->lpVtbl->SetOptions(pfd, opt | FOS_PICKFOLDERS);
    if (SUCCEEDED(pfd->lpVtbl->Show(pfd, st->hwnd))) {
        IShellItem *psi = NULL;
        if (SUCCEEDED(pfd->lpVtbl->GetResult(pfd, &psi))) {
            wchar_t *path = NULL;
            psi->lpVtbl->GetDisplayName(psi, SIGDN_FILESYSPATH, &path);
            if (path) {
                int i = *pl.count;
                wcsncpy(pl.paths[i], path, MAX_PATH);
                pl.paths[i][MAX_PATH - 1] = L'\0';
                (*pl.count)++;
                added = true;
                CoTaskMemFree(path);
            }
            psi->lpVtbl->Release(psi);
        }
    }
    pfd->lpVtbl->Release(pfd);
    return added;
}

static bool settings_remove_directory(SettingsState *st)
{
    int sel = st->list_sel;
    PathList pl;
    if (!path_list_for_page(st, st->page, &pl)) return false;
    if (sel < 0 || sel >= *pl.count) return false;
    for (int j = sel; j < *pl.count - 1; j++)
        memcpy(pl.paths[j], pl.paths[j + 1], sizeof(pl.paths[j]));
    (*pl.count)--;
    st->list_sel = -1;
    settings_clamp_scroll(st);
    return true;
}

static int settings_rows_per_page(void)
{
    return (SET_LIST_DIV_Y - SET_LIST_TOP) / SET_LISTROW_H;
}

static void settings_ensure_visible(SettingsState *st)
{
    if (st->list_sel < 0) return;
    PathList pl;
    if (!path_list_for_page(st, st->page, &pl) && st->page != SET_PAGE_BLACKLIST &&
        st->page != SET_PAGE_ALIASES) return;
    int pos = st->list_sel;
    if (st->page == SET_PAGE_ALIASES && st->aliases) {
        pos = 0;
        for (int i = 0; i < st->list_sel && i < st->aliases->count; i++)
            if (!st->aliases->entries[i].tombstoned) pos++;
    }
    int H = SET_LISTROW_H;
    int first = st->scroll[st->page] / H;
    int rows  = settings_rows_per_page();
    if (pos < first)              st->scroll[st->page] = pos * H;
    else if (pos >= first + rows) st->scroll[st->page] = (pos - rows + 1) * H;
    settings_clamp_scroll(st);
}

static void settings_caret_start(SettingsState *st)
{
    st->caret_on = true;
    SetTimer(st->hwnd, SET_CARET_TIMER, 500, NULL);
}
static void settings_caret_stop(SettingsState *st)
{
    KillTimer(st->hwnd, SET_CARET_TIMER);
    st->caret_on = false;
}

static void settings_alias_begin_add(SettingsState *st)
{
    st->editing = true; st->edit_index = -1; st->edit_slot = 0;
    st->edit_key[0] = L'\0'; st->edit_target[0] = L'\0';
    st->scroll[SET_PAGE_ALIASES] = 1 << 30;   /* jump to the trailing editor */
    settings_clamp_scroll(st);
    settings_caret_start(st);
}

static void settings_alias_begin_edit(SettingsState *st)
{
    int sel = st->list_sel;
    if (!st->aliases || sel < 0 || sel >= st->aliases->count) return;
    if (st->aliases->entries[sel].tombstoned) return;
    st->editing = true; st->edit_index = sel; st->edit_slot = 0;
    wcsncpy(st->edit_key, st->aliases->entries[sel].key, ALIAS_KEY_MAX);
    st->edit_key[ALIAS_KEY_MAX - 1] = L'\0';
    wcsncpy(st->edit_target, st->aliases->entries[sel].target, ALIAS_TARGET_MAX);
    st->edit_target[ALIAS_TARGET_MAX - 1] = L'\0';
    settings_caret_start(st);
}

static bool settings_alias_remove(SettingsState *st)
{
    int sel = st->list_sel;
    if (!st->aliases || sel < 0 || sel >= st->aliases->count) return false;
    if (!aliases_remove_at(st->aliases, sel)) return false;
    st->list_sel = -1;
    settings_clamp_scroll(st);
    return true;
}

static void settings_alias_cancel(SettingsState *st)
{
    st->editing = false; st->edit_index = -1;
    settings_caret_stop(st);
}

/* Returns true if committed (editing closed); false = invalid, stay in edit. */
static bool settings_alias_commit(SettingsState *st)
{
    if (!aliases_commit_edit(st->aliases, st->edit_index, st->edit_key, st->edit_target))
        return false;
    st->editing = false; st->edit_index = -1; st->list_sel = -1;
    settings_caret_stop(st);
    settings_clamp_scroll(st);
    return true;
}

#define SET_ALIAS_KEY_INPUT_MAX 4   /* "Shortcut (max. 4 characters)" */

/* Append one typed/pasted char to the active edit slot. Control chars are
 * dropped (editing keys arrive via WM_KEYDOWN); keys are lowercased. */
static void settings_edit_append(SettingsState *st, wchar_t ch)
{
    if (ch < 32) return;
    if (st->edit_slot == 0) {
        int len = (int)wcslen(st->edit_key);
        if (len < SET_ALIAS_KEY_INPUT_MAX) {
            st->edit_key[len] = (wchar_t)towlower(ch);
            st->edit_key[len + 1] = L'\0';
        }
    } else {
        int len = (int)wcslen(st->edit_target);
        if (len < ALIAS_TARGET_MAX - 1) {
            st->edit_target[len] = ch;
            st->edit_target[len + 1] = L'\0';
        }
    }
}

static void settings_alias_paste(SettingsState *st)
{
    if (!OpenClipboard(st->hwnd)) return;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (h) {
        const wchar_t *src = (const wchar_t *)GlobalLock(h);
        if (src) {
            for (const wchar_t *p = src; *p; p++) settings_edit_append(st, *p);
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
}

static void settings_move_selection(SettingsState *st, int dir)
{
    PathList pl;
    if (path_list_for_page(st, st->page, &pl) || st->page == SET_PAGE_BLACKLIST) {
        int c = (st->page == SET_PAGE_BLACKLIST)
                ? (st->blocklist ? st->blocklist->count : 0)
                : *pl.count;
        if (c == 0) return;
        int s = (st->list_sel < 0) ? (dir > 0 ? 0 : c - 1) : st->list_sel + dir;
        if (s < 0) s = 0; if (s >= c) s = c - 1;
        st->list_sel = s;
    } else if (st->page == SET_PAGE_ALIASES && st->aliases) {
        int i = st->list_sel;
        if (i < 0) { i = (dir > 0) ? -1 : st->aliases->count; }
        do { i += dir; } while (i >= 0 && i < st->aliases->count &&
                                st->aliases->entries[i].tombstoned);
        if (i >= 0 && i < st->aliases->count) st->list_sel = i;
    } else return;
    settings_ensure_visible(st);
    InvalidateRect(st->hwnd, NULL, FALSE);
}

static bool settings_dispatch_button(SettingsState *st, int id)
{
    switch (id) {
    case SET_BTN_ADD_DIR:
    case SET_BTN_ADD_ROOT:
    case SET_BTN_ADD_CROOT:
    case SET_BTN_ADD_EXCL:       return settings_add_directory(st);
    case SET_BTN_REMOVE_DIR:
    case SET_BTN_REMOVE_ROOT:
    case SET_BTN_REMOVE_CROOT:
    case SET_BTN_REMOVE_EXCL:    return settings_remove_directory(st);
    case SET_BTN_INDEX_REBUILD:
        st->actions.rebuild_index = true;
        return true;
    case SET_BTN_INDEX_DELETE:
        if (MessageBoxW(st->hwnd,
                L"Delete the text search index?\n\n"
                L"This also turns text search off. Your documents aren't touched.",
                L"Delete index", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return false;
        st->actions.delete_index = true;
        st->actions.rebuild_index = false;
        if (st->cfg->content_search) {
            st->cfg->content_search = false;
            settings_anim_kick(st, SET_TOG_CONTENT);
            settings_anim_kick(st, SET_TOG_MIXED);
            SetTimer(st->hwnd, SET_ANIM_TIMER, SET_TOG_ANIM_TICK, NULL);
        }
        return true;
    case SET_BTN_SVC_INSTALL:
        /* Machine-state change: always an explicit confirm, then UAC on top. */
        if (MessageBoxW(st->hwnd,
                L"Install the fren indexing service?\n\n"
                L"It runs in the background as the LocalSystem account and starts with Windows. "
                L"It lists file names from your NTFS drives and only returns files you can already "
                L"access; it never reads file contents.\n\n"
                L"Windows will ask for administrator permission.",
                L"fren indexing service", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES)
            svc_install_request_elevated(true, false, NULL);
        return false;
    case SET_BTN_SVC_UNINSTALL:
        if (MessageBoxW(st->hwnd,
                L"Remove the fren indexing service?\n\nWindows will ask for administrator permission.",
                L"fren indexing service", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES)
            svc_install_request_elevated(false, false, NULL);
        return false;
    case SET_BTN_SVC_JOURNAL: {
        SvcStatusInfo s;
        svc_client_status_get(&s);
        wchar_t letter = 0;
        for (int i = 0; s.reachable && i < s.n && !letter; i++)
            if (s.vol[i].state == SVC_VOL_JOURNAL_ABSENT) letter = s.vol[i].letter;
        if (!letter) return false;
        wchar_t msg[640];
        _snwprintf(msg, 639,
            L"Drive %c: has no NTFS change journal, so the service cannot index it yet.\n\n"
            L"Creating one CHANGES THE DRIVE: Windows will reserve up to 32 MB on %c: for a log "
            L"of file changes. It is harmless and Windows creates one on most drives by default, "
            L"but fren will not do it unless you say so. The service only accepts this from an elevated administrator, so fren itself must be running as administrator.\n\n"
            L"Create the change journal on %c: now?", letter, letter, letter);
        msg[639] = L'\0';
        if (MessageBoxW(st->hwnd, msg, L"Create USN journal", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES)
            svc_client_create_journal_async(letter);
        return false;
    }
    case SET_BTN_ALIAS_ADD:      settings_alias_begin_add(st);  return true;
    case SET_BTN_ALIAS_EDIT:     settings_alias_begin_edit(st); return true;
    case SET_BTN_ALIAS_REMOVE:   return settings_alias_remove(st);
    case SET_BTN_CANCEL:         settings_alias_cancel(st);     return true;
    case SET_BTN_BLOCK_REMOVE: {
        int sel = st->list_sel;
        if (st->blocklist && sel >= 0 && sel < st->blocklist->count &&
            blocklist_remove_at(st->blocklist, sel)) {
            st->list_sel = -1;
            settings_clamp_scroll(st);
            return true;
        }
        return false;
    }
    default: return false;
    }
}

/* Rebuild the current page's items into `items` (SET_MAX_ITEMS long) and
 * hit-test the client point packed in a mouse message's lParam. */
static int settings_hit_at(SettingsState *st, LPARAM lParam, SettingsItem *items)
{
    int n = settings_build_items(st, items, SET_MAX_ITEMS);
    return settings_hit_test((int)(short)LOWORD(lParam),
                             (int)(short)HIWORD(lParam), items, n);
}

/* Keystrokes while an alias row is being edited. All keys are swallowed. */
static void settings_edit_keydown(SettingsState *st, HWND hwnd, WPARAM key)
{
    switch (key) {
    case VK_ESCAPE:
        settings_alias_cancel(st); InvalidateRect(hwnd, NULL, TRUE); return;
    case VK_RETURN:
        if (settings_alias_commit(st)) InvalidateRect(hwnd, NULL, TRUE);
        return;
    case VK_TAB:
        st->edit_slot ^= 1;
        break;
    case VK_BACK: {
        wchar_t *b = (st->edit_slot == 0) ? st->edit_key : st->edit_target;
        int len = (int)wcslen(b);
        if (len > 0) b[len - 1] = L'\0';
        break;
    }
    case 'V':
        if (!(GetKeyState(VK_CONTROL) & 0x8000)) return;
        settings_alias_paste(st);
        break;
    default:
        return;
    }
    st->caret_on = true;
    InvalidateRect(hwnd, NULL, FALSE);
}

static void settings_on_click(SettingsState *st, HWND hwnd, LPARAM lParam)
{
    int my = (int)(short)HIWORD(lParam);
    SettingsItem items[SET_MAX_ITEMS];
    int hit = settings_hit_at(st, lParam, items);
    /* Drag the window by its header strip (everything above the divider,
       except the close button). WS_POPUP has no system caption, so hand
       Windows a synthetic one and let it run the native move loop. */
    if (my < SET_HEADER_DIV_Y &&
        !(hit >= 0 && items[hit].kind == SI_CLOSE)) {
        ReleaseCapture();
        SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
        return;
    }
    if (st->editing) {
        if (hit >= 0 && items[hit].kind == SI_TEXT_SLOT) {
            st->edit_slot = items[hit].index; st->caret_on = true;
            InvalidateRect(hwnd, NULL, FALSE);
        } else if (hit >= 0 && items[hit].kind == SI_BUTTON &&
                   items[hit].index == SET_BTN_CANCEL) {
            settings_alias_cancel(st); InvalidateRect(hwnd, NULL, TRUE);
        } else {
            if (settings_alias_commit(st)) InvalidateRect(hwnd, NULL, TRUE);
            /* invalid commit: stay in edit, no-op */
        }
        return;
    }
    if (hit < 0 || items[hit].disabled) return;
    const SettingsItem *it = &items[hit];
    switch (it->kind) {
    case SI_CLOSE: DestroyWindow(hwnd); return;
    case SI_NAV:
        if (st->page != it->index) {
            st->page = it->index;
            st->list_sel = -1;
            st->editing = false;
            InvalidateRect(hwnd, NULL, TRUE);
        }
        return;
    case SI_REVERT: settings_do_revert(st); return;
    case SI_LIST_ROW:
        st->list_sel = it->index;
        InvalidateRect(hwnd, NULL, FALSE);
        return;
    case SI_SCROLL_THUMB:
        st->dragging = true;
        st->drag_offset = my - it->rect.top;
        SetCapture(hwnd);
        return;
    case SI_BUTTON:
        if (settings_dispatch_button(st, it->index))
            InvalidateRect(hwnd, NULL, TRUE);
        return;
    default:
        if (settings_dispatch_page(st, it)) {
            if (it->kind == SI_TOGGLE) {
                settings_anim_kick(st, it->index);
                if (it->index == SET_TOG_CONTENT) settings_anim_kick(st, SET_TOG_MIXED);
                SetTimer(hwnd, SET_ANIM_TIMER, SET_TOG_ANIM_TICK, NULL);
            }
            InvalidateRect(hwnd, NULL, TRUE);
        }
        return;
    }
}

static LRESULT CALLBACK settings_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    SettingsState *st = (SettingsState *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

    switch (msg) {
    case WM_CREATE: {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lParam;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1; /* we paint everything */
    case WM_PAINT: {
        if (!st) break;
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);   /* validate first: a lost device re-invalidates */
        settings_paint(st);
        return 0;
    }
    case WM_DPICHANGED: {   /* dragged to another monitor, or its scaling changed */
        if (!st) break;
        const RECT *r = (const RECT *)lParam;
        settings_set_dpi(st, HIWORD(wParam));
        settings_clamp_scroll(st);
        SetWindowPos(hwnd, NULL, r->left, r->top, SET_PANEL_W, SET_PANEL_H,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        InvalidateRect(hwnd, NULL, TRUE);
        return 0;
    }
    case WM_KEYDOWN:
        if (!st) break;
        if (st->editing) { settings_edit_keydown(st, hwnd, wParam); return 0; }
        if (wParam == VK_ESCAPE) { DestroyWindow(hwnd); return 0; }
        if (wParam == VK_DOWN) { settings_move_selection(st, 1);  return 0; }
        if (wParam == VK_UP)   { settings_move_selection(st, -1); return 0; }
        break;
    case WM_CHAR:
        if (!st || !st->editing) break;
        if ((wchar_t)wParam < 32) return 0;   /* handled in WM_KEYDOWN */
        settings_edit_append(st, (wchar_t)wParam);
        st->caret_on = true; InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_TIMER:
        if (st && wParam == SET_CARET_TIMER) {
            st->caret_on = !st->caret_on;
            InvalidateRect(hwnd, NULL, FALSE);
        } else if (st && wParam == SET_STATUS_TIMER) {
            if (st->page == SET_PAGE_FILES || st->page == SET_PAGE_CONTENT) InvalidateRect(hwnd, NULL, FALSE);
        } else if (st && wParam == SET_ANIM_TIMER) {
            if (!settings_anim_tick(st)) KillTimer(hwnd, SET_ANIM_TIMER);
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_LBUTTONDBLCLK: {
        if (!st || st->page != SET_PAGE_ALIASES || st->editing) break;
        SettingsItem items[SET_MAX_ITEMS];
        int hit = settings_hit_at(st, lParam, items);
        if (hit >= 0 && items[hit].kind == SI_LIST_ROW) {
            st->list_sel = items[hit].index;
            settings_alias_begin_edit(st);
            InvalidateRect(hwnd, NULL, TRUE);
        }
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (!st) break;
        if (st->dragging) {
            settings_scroll_drag(st, (int)(short)HIWORD(lParam));
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        SettingsItem items[SET_MAX_ITEMS];
        int hit = settings_hit_at(st, lParam, items);
        SettingsItemKind hk = SI_NAV; int hi = -1; bool has = false;
        if (hit >= 0 && !items[hit].disabled) {
            hk = items[hit].kind; hi = items[hit].index; has = true;
        }
        if (has != st->has_hover || hk != st->hover_kind || hi != st->hover_index) {
            settings_hover_set(st, has, hk, hi);
            SetTimer(hwnd, SET_ANIM_TIMER, SET_TOG_ANIM_TICK, NULL);
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }
    case WM_SETCURSOR:
        if (st && st->has_hover && LOWORD(lParam) == HTCLIENT) {
            SetCursor(LoadCursorW(NULL, IDC_HAND));
            return TRUE;
        }
        break;
    case WM_MOUSEWHEEL:
        if (!st) break;
        st->scroll[st->page] += (GET_WHEEL_DELTA_WPARAM(wParam) < 0)
                                ? SET_LISTROW_H : -SET_LISTROW_H;
        settings_clamp_scroll(st);
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_LBUTTONUP:
        if (st && st->dragging) { st->dragging = false; ReleaseCapture(); }
        return 0;
    case WM_CAPTURECHANGED:
        /* Capture stolen mid thumb-drag: clear the flag so the next mouse-move
         * doesn't keep scrolling without capture. */
        if (st) st->dragging = false;
        return 0;
    case WM_LBUTTONDOWN:
        if (!st) break;
        settings_on_click(st, hwnd, lParam);
        return 0;
    case WM_DESTROY:
        if (st) {
            gfx_surface_destroy(st->surface);   /* its composition target needs the hwnd */
            st->surface = NULL;
            st->done = true;
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

SettingsActions settings_show(HWND parent, HINSTANCE hInstance,
                   FrenConfig *cfg, AliasData *aliases, BlockList *blocklist)
{
    static bool class_registered = false;
    if (!class_registered) {
        WNDCLASSEXW wc;
        memset(&wc, 0, sizeof(wc));
        wc.cbSize        = sizeof(wc);
        wc.style         = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
        wc.lpfnWndProc   = settings_proc;
        wc.hInstance     = hInstance;
        wc.hCursor       = LoadCursorW(NULL, IDC_ARROW);
        wc.lpszClassName = SETTINGS_CLASS;
        RegisterClassExW(&wc);
        class_registered = true;
    }

    SettingsState st;
    memset(&st, 0, sizeof(st));
    st.hInstance = hInstance;
    st.cfg = cfg; st.aliases = aliases; st.blocklist = blocklist;
    st.page = SET_PAGE_GENERAL;
    st.list_sel = -1;
    st.edit_index = -1;

    /* center on the monitor under the cursor, at that monitor's DPI */
    POINT cur; GetCursorPos(&cur);
    HMONITOR mon = MonitorFromPoint(cur, MONITOR_DEFAULTTONEAREST);
    settings_set_dpi(&st, (int)dpi_for_monitor(mon));
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(mon, &mi);
    int x = mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - SET_PANEL_W) / 2;
    int y = mi.rcWork.top  + (mi.rcWork.bottom - mi.rcWork.top - SET_PANEL_H) / 2;

    HWND hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP, SETTINGS_CLASS, L"fren Settings",
        WS_POPUP, x, y, SET_PANEL_W, SET_PANEL_H,
        parent, NULL, hInstance, &st);
    if (!hwnd) return st.actions;
    st.hwnd = hwnd;
    st.surface = gfx_surface_create(hwnd);
    settings_anim_init(&st);   /* knobs start at their saved state, no animation */
    SetTimer(hwnd, SET_STATUS_TIMER, 1000, NULL);

    settings_apply_acrylic(hwnd);
    INT pref = SET_DWM_RADIUS > 0 ? 2 /* DWMWCP_ROUND */ : 1;
    DwmSetWindowAttribute(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &pref, sizeof(pref));
    MARGINS m = { 1,1,1,1 };
    DwmExtendFrameIntoClientArea(hwnd, &m);   /* DWM drop shadow */

    EnableWindow(parent, FALSE);
    ShowWindow(hwnd, SW_SHOW);
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
        if (st.done) break;
    }
    EnableWindow(parent, TRUE);
    SetForegroundWindow(parent);

    if (!st.done) PostQuitMessage((int)msg.wParam); /* WM_QUIT during modal */

    /* Persist (mirrors the old host_dlg_proc IDCANCEL save). */
    config_save(cfg);
    if (aliases) aliases_save(aliases);
    if (blocklist) blocklist_save(blocklist);
    return st.actions;
}
