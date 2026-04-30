#include "tray.h"
#include <shellapi.h>

static NOTIFYICONDATAW nid = {0};
static bool tray_exists = false;

void tray_create(HWND hwnd, HINSTANCE hInstance)
{
    nid.cbSize = sizeof(NOTIFYICONDATAW);
    nid.hWnd = hwnd;
    nid.uID = 1;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = WM_TRAYICON;
    nid.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_FREN));
    wcscpy(nid.szTip, L"fren");

    Shell_NotifyIconW(NIM_ADD, &nid);
    tray_exists = true;
}

void tray_destroy(void)
{
    if (tray_exists) {
        Shell_NotifyIconW(NIM_DELETE, &nid);
        tray_exists = false;
    }
}

void tray_set_visible(bool visible)
{
    if (visible && !tray_exists) {
        Shell_NotifyIconW(NIM_ADD, &nid);
        tray_exists = true;
    } else if (!visible && tray_exists) {
        Shell_NotifyIconW(NIM_DELETE, &nid);
        tray_exists = false;
    }
}

void tray_show_menu(HWND hwnd)
{
    HMENU hMenu = CreatePopupMenu();
    AppendMenuW(hMenu, MF_STRING, IDM_SETTINGS, L"Settings");
    AppendMenuW(hMenu, MF_STRING, IDM_REINDEX, L"Re-index now");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hMenu, MF_STRING, IDM_QUIT, L"Quit");

    POINT pt;
    GetCursorPos(&pt);

    SetForegroundWindow(hwnd);
    TrackPopupMenu(hMenu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, NULL);
    PostMessageW(hwnd, WM_NULL, 0, 0);

    DestroyMenu(hMenu);
}
