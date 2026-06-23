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

// Settings dialog tabs
#define IDC_TAB_MAIN            220
#define IDD_SETTINGS_GENERAL    221
#define IDD_SETTINGS_ALIASES    222
#define IDD_SETTINGS_BLOCKED    223
#define IDD_SETTINGS_THEME      224

// Aliases tab controls
#define IDC_LST_ALIASES         230
#define IDC_BTN_ALIAS_ADD       231
#define IDC_BTN_ALIAS_EDIT      232
#define IDC_BTN_ALIAS_REMOVE    233
#define IDC_BTN_ALIAS_RESTORE   234

// Alias add/edit modal
#define IDD_ALIAS_EDIT          240
#define IDC_EDIT_ALIAS_KEY      241
#define IDC_EDIT_ALIAS_TARGET   242

// Blocked tab controls
#define IDC_LST_BLOCKED         250

// Theme tab controls
#define IDC_CMB_COLOR_THEME     260
#define IDC_CMB_SHAPE_THEME     261

#endif // RESOURCE_H
