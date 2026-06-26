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
