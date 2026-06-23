#include "settings.h"
#include "resource.h"
#include "aliases.h"
#include "theme.h"
#include <shlobj.h>
#include <shobjidl.h>
#include <objbase.h>
#include <commctrl.h>
#include <stdio.h>
#include <wctype.h>
#include <stdbool.h>
#include <string.h>

static FrenConfig *s_cfg = NULL;
static AliasData  *s_aliases = NULL;
static BlockList  *s_blocklist = NULL;
static HWND        s_hPageGeneral = NULL;
static HWND        s_hPageAliases = NULL;
static HWND        s_hPageBlocked = NULL;
static HWND        s_hPageTheme   = NULL;

/* ---- General page (existing logic, lifted from old settings.c) ---- */

static void general_populate(HWND hDlg)
{
    CheckDlgButton(hDlg, IDC_CHK_STARTUP,
                   s_cfg->open_on_startup ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hDlg, IDC_CHK_FULLSCREEN,
                   s_cfg->block_on_fullscreen ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hDlg, IDC_CHK_TRAYICON,
                   s_cfg->show_tray_icon ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hDlg, IDC_CHK_INDEX_STEAM,
                   s_cfg->index_steam ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hDlg, IDC_CHK_INDEX_PF,
                   s_cfg->index_program_files ? BST_CHECKED : BST_UNCHECKED);

    HWND hCombo = GetDlgItem(hDlg, IDC_CMB_FREQUENCY);
    for (int i = 0; i < FREQ_COUNT; i++)
        SendMessageW(hCombo, CB_ADDSTRING, 0,
                     (LPARAM)config_frequency_label((IndexFrequency)i));
    SendMessageW(hCombo, CB_SETCURSEL, (WPARAM)s_cfg->index_frequency, 0);

    HWND hList = GetDlgItem(hDlg, IDC_LST_DIRECTORIES);
    for (int i = 0; i < s_cfg->indexed_dir_count; i++)
        SendMessageW(hList, LB_ADDSTRING, 0,
                     (LPARAM)s_cfg->indexed_directories[i]);
}

static void general_read(HWND hDlg)
{
    s_cfg->open_on_startup =
        (IsDlgButtonChecked(hDlg, IDC_CHK_STARTUP) == BST_CHECKED);
    s_cfg->block_on_fullscreen =
        (IsDlgButtonChecked(hDlg, IDC_CHK_FULLSCREEN) == BST_CHECKED);
    s_cfg->show_tray_icon =
        (IsDlgButtonChecked(hDlg, IDC_CHK_TRAYICON) == BST_CHECKED);
    s_cfg->index_steam =
        (IsDlgButtonChecked(hDlg, IDC_CHK_INDEX_STEAM) == BST_CHECKED);
    s_cfg->index_program_files =
        (IsDlgButtonChecked(hDlg, IDC_CHK_INDEX_PF) == BST_CHECKED);

    HWND hCombo = GetDlgItem(hDlg, IDC_CMB_FREQUENCY);
    int sel = (int)SendMessageW(hCombo, CB_GETCURSEL, 0, 0);
    if (sel >= 0 && sel < FREQ_COUNT)
        s_cfg->index_frequency = (IndexFrequency)sel;

    HWND hList = GetDlgItem(hDlg, IDC_LST_DIRECTORIES);
    int count = (int)SendMessageW(hList, LB_GETCOUNT, 0, 0);
    if (count > MAX_INDEXED_DIRS) count = MAX_INDEXED_DIRS;
    s_cfg->indexed_dir_count = count;
    for (int i = 0; i < count; i++)
        SendMessageW(hList, LB_GETTEXT, (WPARAM)i,
                     (LPARAM)s_cfg->indexed_directories[i]);
}

static void general_add_directory(HWND hDlg)
{
    IFileDialog *pfd = NULL;
    HRESULT hr = CoCreateInstance(&CLSID_FileOpenDialog, NULL,
                                  CLSCTX_INPROC_SERVER,
                                  &IID_IFileOpenDialog, (void **)&pfd);
    if (FAILED(hr)) return;
    DWORD options;
    pfd->lpVtbl->GetOptions(pfd, &options);
    pfd->lpVtbl->SetOptions(pfd, options | FOS_PICKFOLDERS);
    hr = pfd->lpVtbl->Show(pfd, hDlg);
    if (SUCCEEDED(hr)) {
        IShellItem *psi = NULL;
        hr = pfd->lpVtbl->GetResult(pfd, &psi);
        if (SUCCEEDED(hr)) {
            wchar_t *path = NULL;
            psi->lpVtbl->GetDisplayName(psi, SIGDN_FILESYSPATH, &path);
            if (path) {
                HWND hList = GetDlgItem(hDlg, IDC_LST_DIRECTORIES);
                SendMessageW(hList, LB_ADDSTRING, 0, (LPARAM)path);
                CoTaskMemFree(path);
            }
            psi->lpVtbl->Release(psi);
        }
    }
    pfd->lpVtbl->Release(pfd);
}

static void general_remove_directory(HWND hDlg)
{
    HWND hList = GetDlgItem(hDlg, IDC_LST_DIRECTORIES);
    int sel = (int)SendMessageW(hList, LB_GETCURSEL, 0, 0);
    if (sel != LB_ERR)
        SendMessageW(hList, LB_DELETESTRING, (WPARAM)sel, 0);
}

static INT_PTR CALLBACK general_dlg_proc(HWND hDlg, UINT msg,
                                          WPARAM wParam, LPARAM lParam)
{
    (void)lParam;
    switch (msg) {
    case WM_INITDIALOG:
        general_populate(hDlg);
        return TRUE;
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDC_BTN_ADD_DIR: general_add_directory(hDlg); return TRUE;
        case IDC_BTN_REM_DIR: general_remove_directory(hDlg); return TRUE;
        }
        break;
    }
    return FALSE;
}

/* ---- Aliases page ---- */

static void aliases_format_row(const Alias *a, wchar_t *buf, int buf_len)
{
    const wchar_t *prefix = L"";
    if (a->user_added) prefix = L"* ";
    else if (a->tombstoned) prefix = L"(off) ";
    _snwprintf(buf, buf_len, L"%s%s -> %s", prefix, a->key, a->target);
    buf[buf_len - 1] = L'\0';
}

static void aliases_repopulate_list(HWND hDlg)
{
    HWND hList = GetDlgItem(hDlg, IDC_LST_ALIASES);
    int prev_sel = (int)SendMessageW(hList, LB_GETCURSEL, 0, 0);
    SendMessageW(hList, LB_RESETCONTENT, 0, 0);
    if (s_aliases == NULL) return;
    for (int i = 0; i < s_aliases->count; i++) {
        wchar_t row[ALIAS_KEY_MAX + ALIAS_TARGET_MAX + 16];
        aliases_format_row(&s_aliases->entries[i], row,
                           (int)(sizeof(row)/sizeof(row[0])));
        int li = (int)SendMessageW(hList, LB_ADDSTRING, 0, (LPARAM)row);
        SendMessageW(hList, LB_SETITEMDATA, (WPARAM)li, (LPARAM)i);
    }
    if (prev_sel != LB_ERR && prev_sel < s_aliases->count)
        SendMessageW(hList, LB_SETCURSEL, (WPARAM)prev_sel, 0);
}

/* Modal dialog for add/edit. Caller seeds key_buf/target_buf with initial text
 * (empty string for new entries). Returns true if user clicked OK and key
 * passed validation; updates buffers. */
typedef struct {
    wchar_t key[ALIAS_KEY_MAX];
    wchar_t target[ALIAS_TARGET_MAX];
    bool key_locked;       /* true for Edit (key field disabled) */
} AliasEditCtx;
static AliasEditCtx s_edit_ctx;

static INT_PTR CALLBACK alias_edit_proc(HWND hDlg, UINT msg,
                                        WPARAM wParam, LPARAM lParam)
{
    (void)lParam;
    switch (msg) {
    case WM_INITDIALOG:
        SetDlgItemTextW(hDlg, IDC_EDIT_ALIAS_KEY,    s_edit_ctx.key);
        SetDlgItemTextW(hDlg, IDC_EDIT_ALIAS_TARGET, s_edit_ctx.target);
        SendDlgItemMessageW(hDlg, IDC_EDIT_ALIAS_KEY,    EM_LIMITTEXT, ALIAS_KEY_MAX-1, 0);
        SendDlgItemMessageW(hDlg, IDC_EDIT_ALIAS_TARGET, EM_LIMITTEXT, ALIAS_TARGET_MAX-1, 0);
        if (s_edit_ctx.key_locked)
            EnableWindow(GetDlgItem(hDlg, IDC_EDIT_ALIAS_KEY), FALSE);
        return TRUE;
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDOK: {
            wchar_t k[ALIAS_KEY_MAX] = {0}, t[ALIAS_TARGET_MAX] = {0};
            GetDlgItemTextW(hDlg, IDC_EDIT_ALIAS_KEY,    k, ALIAS_KEY_MAX);
            GetDlgItemTextW(hDlg, IDC_EDIT_ALIAS_TARGET, t, ALIAS_TARGET_MAX);
            if (k[0] == L'\0' || t[0] == L'\0') {
                MessageBoxW(hDlg, L"Key and target must both be non-empty.",
                            L"Alias", MB_OK | MB_ICONWARNING);
                return TRUE;
            }
            for (int i = 0; k[i]; i++) k[i] = (wchar_t)towlower(k[i]);
            wcsncpy(s_edit_ctx.key,    k, ALIAS_KEY_MAX);    s_edit_ctx.key[ALIAS_KEY_MAX-1] = L'\0';
            wcsncpy(s_edit_ctx.target, t, ALIAS_TARGET_MAX); s_edit_ctx.target[ALIAS_TARGET_MAX-1] = L'\0';
            EndDialog(hDlg, IDOK);
            return TRUE;
        }
        case IDCANCEL:
            EndDialog(hDlg, IDCANCEL);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

static void aliases_action_add(HWND hDlg)
{
    if (s_aliases == NULL) return;
    HINSTANCE hInst = (HINSTANCE)GetWindowLongPtrW(hDlg, GWLP_HINSTANCE);
    s_edit_ctx.key[0] = L'\0';
    s_edit_ctx.target[0] = L'\0';
    s_edit_ctx.key_locked = false;
    if (DialogBoxW(hInst, MAKEINTRESOURCEW(IDD_ALIAS_EDIT), hDlg, alias_edit_proc) == IDOK) {
        if (aliases_add_user(s_aliases, s_edit_ctx.key, s_edit_ctx.target))
            aliases_repopulate_list(hDlg);
    }
}

static void aliases_action_edit(HWND hDlg)
{
    if (s_aliases == NULL) return;
    HWND hList = GetDlgItem(hDlg, IDC_LST_ALIASES);
    int sel = (int)SendMessageW(hList, LB_GETCURSEL, 0, 0);
    if (sel == LB_ERR) return;
    int idx = (int)SendMessageW(hList, LB_GETITEMDATA, (WPARAM)sel, 0);
    if (idx < 0 || idx >= s_aliases->count) return;

    HINSTANCE hInst = (HINSTANCE)GetWindowLongPtrW(hDlg, GWLP_HINSTANCE);
    wcsncpy(s_edit_ctx.key,    s_aliases->entries[idx].key,    ALIAS_KEY_MAX);
    wcsncpy(s_edit_ctx.target, s_aliases->entries[idx].target, ALIAS_TARGET_MAX);
    s_edit_ctx.key[ALIAS_KEY_MAX-1] = L'\0';
    s_edit_ctx.target[ALIAS_TARGET_MAX-1] = L'\0';
    s_edit_ctx.key_locked = true;  /* keep key stable; editing target/override only */

    if (DialogBoxW(hInst, MAKEINTRESOURCEW(IDD_ALIAS_EDIT), hDlg, alias_edit_proc) == IDOK) {
        aliases_add_user(s_aliases, s_edit_ctx.key, s_edit_ctx.target);
        aliases_repopulate_list(hDlg);
    }
}

static void aliases_action_remove(HWND hDlg)
{
    if (s_aliases == NULL) return;
    HWND hList = GetDlgItem(hDlg, IDC_LST_ALIASES);
    int sel = (int)SendMessageW(hList, LB_GETCURSEL, 0, 0);
    if (sel == LB_ERR) return;
    int idx = (int)SendMessageW(hList, LB_GETITEMDATA, (WPARAM)sel, 0);
    if (aliases_remove_at(s_aliases, idx))
        aliases_repopulate_list(hDlg);
}

static void aliases_action_restore(HWND hDlg)
{
    if (s_aliases == NULL) return;
    aliases_restore_defaults(s_aliases);
    aliases_repopulate_list(hDlg);
}

static INT_PTR CALLBACK aliases_dlg_proc(HWND hDlg, UINT msg,
                                          WPARAM wParam, LPARAM lParam)
{
    (void)lParam;
    switch (msg) {
    case WM_INITDIALOG:
        aliases_repopulate_list(hDlg);
        return TRUE;
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDC_BTN_ALIAS_ADD:     aliases_action_add(hDlg);     return TRUE;
        case IDC_BTN_ALIAS_EDIT:    aliases_action_edit(hDlg);    return TRUE;
        case IDC_BTN_ALIAS_REMOVE:  aliases_action_remove(hDlg);  return TRUE;
        case IDC_BTN_ALIAS_RESTORE: aliases_action_restore(hDlg); return TRUE;
        }
        break;
    }
    return FALSE;
}

/* ---- Blocked page ---- */

static void blocked_repopulate_list(HWND hDlg)
{
    HWND hList = GetDlgItem(hDlg, IDC_LST_BLOCKED);
    int prev_sel = (int)SendMessageW(hList, LB_GETCURSEL, 0, 0);
    SendMessageW(hList, LB_RESETCONTENT, 0, 0);
    if (s_blocklist == NULL) return;
    for (int i = 0; i < s_blocklist->count; i++) {
        const BlockEntry *e = &s_blocklist->entries[i];
        const wchar_t *label = e->name[0] ? e->name : e->path;
        int li = (int)SendMessageW(hList, LB_ADDSTRING, 0, (LPARAM)label);
        SendMessageW(hList, LB_SETITEMDATA, (WPARAM)li, (LPARAM)i);
    }
    if (prev_sel != LB_ERR && prev_sel < s_blocklist->count)
        SendMessageW(hList, LB_SETCURSEL, (WPARAM)prev_sel, 0);
}

static void blocked_remove_selected(HWND hDlg)
{
    if (s_blocklist == NULL) return;
    HWND hList = GetDlgItem(hDlg, IDC_LST_BLOCKED);
    int sel = (int)SendMessageW(hList, LB_GETCURSEL, 0, 0);
    if (sel == LB_ERR) return;
    int idx = (int)SendMessageW(hList, LB_GETITEMDATA, (WPARAM)sel, 0);
    if (blocklist_remove_at(s_blocklist, idx))
        blocked_repopulate_list(hDlg);
}

static INT_PTR CALLBACK blocked_dlg_proc(HWND hDlg, UINT msg,
                                         WPARAM wParam, LPARAM lParam)
{
    (void)lParam;
    switch (msg) {
    case WM_INITDIALOG:
        blocked_repopulate_list(hDlg);
        return TRUE;
    /* The list box has LBS_WANTKEYBOARDINPUT, so it forwards key presses here.
     * Delete unblocks the highlighted entry; everything else keeps the default
     * list-box behavior (arrows, etc.). A dialog proc returns its value via
     * DWLP_MSGRESULT: -2 = handled (no default action), -1 = default action. */
    case WM_VKEYTOITEM:
        if (LOWORD(wParam) == VK_DELETE) {
            blocked_remove_selected(hDlg);
            SetWindowLongPtrW(hDlg, DWLP_MSGRESULT, -2);
            return TRUE;
        }
        SetWindowLongPtrW(hDlg, DWLP_MSGRESULT, -1);
        return TRUE;
    }
    return FALSE;
}

/* ---- Theme page ---- */

static void theme_populate(HWND hDlg)
{
    HWND hColor = GetDlgItem(hDlg, IDC_CMB_COLOR_THEME);
    for (int i = 0; i < COLOR_THEME_COUNT; i++)
        SendMessageW(hColor, CB_ADDSTRING, 0,
                     (LPARAM)theme_color_label((ColorThemeId)i));
    SendMessageW(hColor, CB_SETCURSEL, (WPARAM)s_cfg->color_theme, 0);

    HWND hShape = GetDlgItem(hDlg, IDC_CMB_SHAPE_THEME);
    for (int i = 0; i < SHAPE_THEME_COUNT; i++)
        SendMessageW(hShape, CB_ADDSTRING, 0,
                     (LPARAM)theme_shape_label((ShapeThemeId)i));
    SendMessageW(hShape, CB_SETCURSEL, (WPARAM)s_cfg->shape_theme, 0);
}

static void theme_read(HWND hDlg)
{
    int c = (int)SendMessageW(GetDlgItem(hDlg, IDC_CMB_COLOR_THEME),
                              CB_GETCURSEL, 0, 0);
    if (c >= 0 && c < COLOR_THEME_COUNT) s_cfg->color_theme = (ColorThemeId)c;

    int s = (int)SendMessageW(GetDlgItem(hDlg, IDC_CMB_SHAPE_THEME),
                              CB_GETCURSEL, 0, 0);
    if (s >= 0 && s < SHAPE_THEME_COUNT) s_cfg->shape_theme = (ShapeThemeId)s;
}

static INT_PTR CALLBACK theme_dlg_proc(HWND hDlg, UINT msg,
                                       WPARAM wParam, LPARAM lParam)
{
    (void)wParam; (void)lParam;
    switch (msg) {
    case WM_INITDIALOG:
        theme_populate(hDlg);
        return TRUE;
    }
    return FALSE;
}

/* ---- Host (tab) dialog ---- */

static void host_show_tab(HWND hDlg, int idx)
{
    ShowWindow(s_hPageGeneral, idx == 0 ? SW_SHOW : SW_HIDE);
    ShowWindow(s_hPageAliases, idx == 1 ? SW_SHOW : SW_HIDE);
    ShowWindow(s_hPageBlocked, idx == 2 ? SW_SHOW : SW_HIDE);
    ShowWindow(s_hPageTheme,   idx == 3 ? SW_SHOW : SW_HIDE);
    (void)hDlg;
}

static INT_PTR CALLBACK host_dlg_proc(HWND hDlg, UINT msg,
                                       WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_INITDIALOG: {
        HWND hTab = GetDlgItem(hDlg, IDC_TAB_MAIN);
        TCITEMW ti = { .mask = TCIF_TEXT };
        ti.pszText = L"General"; SendMessageW(hTab, TCM_INSERTITEMW, 0, (LPARAM)&ti);
        ti.pszText = L"Aliases"; SendMessageW(hTab, TCM_INSERTITEMW, 1, (LPARAM)&ti);
        ti.pszText = L"Blocked"; SendMessageW(hTab, TCM_INSERTITEMW, 2, (LPARAM)&ti);
        ti.pszText = L"Theme";   SendMessageW(hTab, TCM_INSERTITEMW, 3, (LPARAM)&ti);

        HINSTANCE hInst = (HINSTANCE)GetWindowLongPtrW(hDlg, GWLP_HINSTANCE);
        s_hPageGeneral = CreateDialogW(hInst, MAKEINTRESOURCEW(IDD_SETTINGS_GENERAL),
                                       hDlg, general_dlg_proc);
        s_hPageAliases = CreateDialogW(hInst, MAKEINTRESOURCEW(IDD_SETTINGS_ALIASES),
                                       hDlg, aliases_dlg_proc);
        s_hPageBlocked = CreateDialogW(hInst, MAKEINTRESOURCEW(IDD_SETTINGS_BLOCKED),
                                       hDlg, blocked_dlg_proc);
        s_hPageTheme   = CreateDialogW(hInst, MAKEINTRESOURCEW(IDD_SETTINGS_THEME),
                                       hDlg, theme_dlg_proc);

        /* Position child pages inside the tab control's display rect. */
        RECT rc; GetClientRect(hTab, &rc);
        SendMessageW(hTab, TCM_ADJUSTRECT, FALSE, (LPARAM)&rc);
        MapWindowPoints(hTab, hDlg, (POINT *)&rc, 2);
        SetWindowPos(s_hPageGeneral, NULL, rc.left, rc.top,
                     rc.right - rc.left, rc.bottom - rc.top, SWP_NOZORDER);
        SetWindowPos(s_hPageAliases, NULL, rc.left, rc.top,
                     rc.right - rc.left, rc.bottom - rc.top, SWP_NOZORDER);
        SetWindowPos(s_hPageBlocked, NULL, rc.left, rc.top,
                     rc.right - rc.left, rc.bottom - rc.top, SWP_NOZORDER);
        SetWindowPos(s_hPageTheme, NULL, rc.left, rc.top,
                     rc.right - rc.left, rc.bottom - rc.top, SWP_NOZORDER);

        host_show_tab(hDlg, 0);
        return TRUE;
    }
    case WM_NOTIFY: {
        LPNMHDR nm = (LPNMHDR)lParam;
        if (nm->idFrom == IDC_TAB_MAIN && nm->code == TCN_SELCHANGE) {
            int idx = (int)SendMessageW(GetDlgItem(hDlg, IDC_TAB_MAIN), TCM_GETCURSEL, 0, 0);
            host_show_tab(hDlg, idx);
        }
        return TRUE;
    }
    case WM_COMMAND:
        if (LOWORD(wParam) == IDCANCEL) {
            if (s_hPageGeneral) general_read(s_hPageGeneral);
            if (s_hPageTheme) theme_read(s_hPageTheme);
            config_save(s_cfg);
            if (s_aliases) aliases_save(s_aliases);  /* harmless if no edits */
            if (s_blocklist) blocklist_save(s_blocklist);
            EndDialog(hDlg, 0);
            return TRUE;
        }
        break;
    case WM_DESTROY:
        s_hPageGeneral = s_hPageAliases = s_hPageBlocked = s_hPageTheme = NULL;
        return TRUE;
    }
    return FALSE;
}

void settings_show(HWND parent, HINSTANCE hInstance,
                   FrenConfig *cfg, AliasData *aliases, BlockList *blocklist)
{
    s_cfg = cfg;
    s_aliases = aliases;
    s_blocklist = blocklist;
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_TAB_CLASSES };
    InitCommonControlsEx(&icc);
    DialogBoxW(hInstance, MAKEINTRESOURCEW(IDD_SETTINGS), parent, host_dlg_proc);
}
