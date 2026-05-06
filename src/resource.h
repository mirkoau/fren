#ifndef RESOURCE_H
#define RESOURCE_H

// Icons
#define IDI_FREN      101
#define IDR_SEARCH_PNG      102
#define IDR_ALIASES_JSON   103

// Settings dialog
#define IDD_SETTINGS         200
#define IDC_CHK_STARTUP      201
#define IDC_CHK_FULLSCREEN   202
#define IDC_CHK_TRAYICON     203
#define IDC_CMB_FREQUENCY    204
#define IDC_LST_DIRECTORIES  205
#define IDC_BTN_ADD_DIR      206
#define IDC_BTN_REM_DIR      207
#define IDC_CHK_INDEX_STEAM  208
#define IDC_CHK_INDEX_PF     209

// Tray menu
#define IDM_SETTINGS         301
#define IDM_REINDEX          302
#define IDM_QUIT             303

// Custom messages
#define WM_TRAYICON         (WM_USER + 1)
#define WM_REINDEX          (WM_USER + 2)

#endif // RESOURCE_H
