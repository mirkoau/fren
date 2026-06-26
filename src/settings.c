#include "settings.h"
#include "settings_widgets.h"
#include <dwmapi.h>
#include <wchar.h>
#include <string.h>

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

static int settings_hit_test(SettingsState *st, int mx, int my,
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
    if (st->blocklist) st->blocklist->count = 0;
    st->list_sel = -1;
    st->editing = false;
    InvalidateRect(st->hwnd, NULL, TRUE);
}

/* Click dispatch for chrome items; page items handled in later tasks via
 * settings_dispatch_page (declared here, defined as a stub until Task 4). */
static bool settings_dispatch_page(SettingsState *st, const SettingsItem *it);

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
        default: return false;   /* SET_TOG_POPULAR (also blocked by it->disabled) */
        }
    }
    if (it->kind == SI_PILL) {
        int grp = SET_PILL_GROUP(it->index), o = SET_PILL_OPTION(it->index);
        if (grp == SET_PG_FREQ) {
            static const IndexFrequency ord[5] = {
                FREQ_ON_STARTUP, FREQ_EVERY_4_HOURS, FREQ_EVERY_HOUR,
                FREQ_EVERY_30_MIN, FREQ_EVERY_15_MIN };
            st->cfg->index_frequency = ord[o];
            return true;
        }
        if (grp == SET_PG_COLOR) {
            static const ColorThemeId c[3] = {
                COLOR_THEME_GLASS, COLOR_THEME_CHARCOAL, COLOR_THEME_CREAM };
            st->cfg->color_theme = c[o];
            return true;
        }
        if (grp == SET_PG_SHAPE) {
            static const ShapeThemeId s[3] = {
                SHAPE_THEME_DEFAULT, SHAPE_THEME_SHARP, SHAPE_THEME_SOFT };
            st->cfg->shape_theme = s[o];
            return true;
        }
    }
    return false;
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
        HDC hdc = BeginPaint(hwnd, &ps);
        settings_paint(st, hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_KEYDOWN:
        if (!st) break;
        if (wParam == VK_ESCAPE) { DestroyWindow(hwnd); return 0; }
        break;
    case WM_MOUSEMOVE: {
        if (!st) break;
        SettingsItem items[SET_MAX_ITEMS];
        int n = settings_build_items(st, items, SET_MAX_ITEMS);
        int hit = settings_hit_test(st, (int)(short)LOWORD(lParam),
                                    (int)(short)HIWORD(lParam), items, n);
        SettingsItemKind hk = SI_NAV; int hi = -1; bool has = false;
        if (hit >= 0 && !items[hit].disabled) {
            hk = items[hit].kind; hi = items[hit].index; has = true;
        }
        if (has != st->has_hover || hk != st->hover_kind || hi != st->hover_index) {
            st->has_hover = has; st->hover_kind = hk; st->hover_index = hi;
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
    case WM_LBUTTONDOWN: {
        if (!st) break;
        SettingsItem items[SET_MAX_ITEMS];
        int n = settings_build_items(st, items, SET_MAX_ITEMS);
        int hit = settings_hit_test(st, (int)(short)LOWORD(lParam),
                                    (int)(short)HIWORD(lParam), items, n);
        if (hit < 0 || items[hit].disabled) return 0;
        const SettingsItem *it = &items[hit];
        switch (it->kind) {
        case SI_CLOSE: DestroyWindow(hwnd); return 0;
        case SI_NAV:
            if (st->page != it->index) {
                st->page = it->index;
                st->list_sel = -1;
                st->editing = false;
                InvalidateRect(hwnd, NULL, TRUE);
            }
            return 0;
        case SI_REVERT: settings_do_revert(st); return 0;
        default:
            if (settings_dispatch_page(st, it))
                InvalidateRect(hwnd, NULL, TRUE);
            return 0;
        }
    }
    case WM_DESTROY:
        if (st) st->done = true;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void settings_show(HWND parent, HINSTANCE hInstance,
                   FrenConfig *cfg, AliasData *aliases, BlockList *blocklist)
{
    static bool class_registered = false;
    if (!class_registered) {
        WNDCLASSEXW wc;
        memset(&wc, 0, sizeof(wc));
        wc.cbSize        = sizeof(wc);
        wc.style         = CS_HREDRAW | CS_VREDRAW;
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
    st.hFontTitle = CreateFontW(-SET_TITLE_PX, 0,0,0, FW_NORMAL, 0,0,0,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    st.hFontBody = CreateFontW(-SET_BODY_PX, 0,0,0, FW_NORMAL, 0,0,0,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

    /* center on the monitor under the cursor */
    POINT cur; GetCursorPos(&cur);
    HMONITOR mon = MonitorFromPoint(cur, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(mon, &mi);
    int x = mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - SET_PANEL_W) / 2;
    int y = mi.rcWork.top  + (mi.rcWork.bottom - mi.rcWork.top - SET_PANEL_H) / 2;

    HWND hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW, SETTINGS_CLASS, L"fren Settings",
        WS_POPUP, x, y, SET_PANEL_W, SET_PANEL_H,
        parent, NULL, hInstance, &st);
    if (!hwnd) goto cleanup_fonts;
    st.hwnd = hwnd;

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

cleanup_fonts:
    if (st.hFontTitle) DeleteObject(st.hFontTitle);
    if (st.hFontBody)  DeleteObject(st.hFontBody);
}
