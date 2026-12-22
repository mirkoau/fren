#ifndef RESOURCE_H
#define RESOURCE_H

// Icons / embedded data
#define IDI_FREN          101
#define IDR_SEARCH_PNG    102
#define IDR_ALIASES_JSON  103
#define IDR_SND_TICK      104
#define IDR_SND_LAUNCH    105
#define IDR_SND_OPEN      106
#define IDR_SND_CLICK     107

// Tray menu
#define IDM_SETTINGS      301
#define IDM_REINDEX       302
#define IDM_QUIT          303

// Custom messages
#define WM_TRAYICON       (WM_USER + 1)
#define WM_REINDEX        (WM_USER + 2)
#define WM_INDEX_SWAPPED  (WM_USER + 3)
#define WM_FREN_ICON_READY (WM_USER + 4)   /* lParam = IconLoadResult*, see icon_loader.h */
#define WM_FREN_FILE_RESULTS (WM_USER + 5) /* wParam = query gen, lParam = FileResultSet* (UI frees), see file_result.h */
#define WM_FREN_CONTENT_RESULTS (WM_USER + 6) /* wParam = query gen, lParam = ContentResultSet* (UI frees) */

#endif // RESOURCE_H
