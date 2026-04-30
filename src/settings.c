#include "settings.h"
#include "resource.h"
#include <shlobj.h>
#include <shobjidl.h>
#include <objbase.h>

static FrenConfig *s_cfg = NULL;

static void populate_controls(HWND hDlg)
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
    for (int i = 0; i < FREQ_COUNT; i++) {
        SendMessageW(hCombo, CB_ADDSTRING, 0,
                     (LPARAM)config_frequency_label((IndexFrequency)i));
    }
    SendMessageW(hCombo, CB_SETCURSEL, (WPARAM)s_cfg->index_frequency, 0);

    HWND hList = GetDlgItem(hDlg, IDC_LST_DIRECTORIES);
    for (int i = 0; i < s_cfg->indexed_dir_count; i++) {
        SendMessageW(hList, LB_ADDSTRING, 0,
                     (LPARAM)s_cfg->indexed_directories[i]);
    }
}

static void read_controls(HWND hDlg)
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
    for (int i = 0; i < count; i++) {
        SendMessageW(hList, LB_GETTEXT, (WPARAM)i,
                     (LPARAM)s_cfg->indexed_directories[i]);
    }
}

static void add_directory(HWND hDlg)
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

static void remove_directory(HWND hDlg)
{
    HWND hList = GetDlgItem(hDlg, IDC_LST_DIRECTORIES);
    int sel = (int)SendMessageW(hList, LB_GETCURSEL, 0, 0);
    if (sel != LB_ERR) {
        SendMessageW(hList, LB_DELETESTRING, (WPARAM)sel, 0);
    }
}

static INT_PTR CALLBACK settings_dlg_proc(HWND hDlg, UINT msg,
                                           WPARAM wParam, LPARAM lParam)
{
    (void)lParam;
    switch (msg) {
    case WM_INITDIALOG:
        populate_controls(hDlg);
        return TRUE;

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDC_BTN_ADD_DIR:
            add_directory(hDlg);
            return TRUE;
        case IDC_BTN_REM_DIR:
            remove_directory(hDlg);
            return TRUE;
        case IDC_CHK_STARTUP:
        case IDC_CHK_FULLSCREEN:
        case IDC_CHK_TRAYICON:
        case IDC_CHK_INDEX_STEAM:
        case IDC_CHK_INDEX_PF:
        case IDC_CMB_FREQUENCY:
            return TRUE;
        case IDCANCEL:
            read_controls(hDlg);
            config_save(s_cfg);
            EndDialog(hDlg, 0);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

void settings_show(HWND parent, HINSTANCE hInstance, FrenConfig *cfg)
{
    s_cfg = cfg;
    DialogBoxW(hInstance, MAKEINTRESOURCEW(IDD_SETTINGS), parent,
               settings_dlg_proc);
}
