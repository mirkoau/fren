#include "fullscreen.h"

bool is_fullscreen_app_running(void)
{
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    if (fg == GetDesktopWindow() || fg == GetShellWindow()) return false;

    RECT wnd_rect;
    if (!GetWindowRect(fg, &wnd_rect)) return false;

    HMONITOR mon = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = { .cbSize = sizeof(MONITORINFO) };
    if (!GetMonitorInfoW(mon, &mi)) return false;

    return (wnd_rect.left   <= mi.rcMonitor.left  &&
            wnd_rect.top    <= mi.rcMonitor.top   &&
            wnd_rect.right  >= mi.rcMonitor.right &&
            wnd_rect.bottom >= mi.rcMonitor.bottom);
}
