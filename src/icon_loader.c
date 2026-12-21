#include "icon_loader.h"
#include "icon_util.h"
#include <objbase.h>
#include <stdlib.h>
#include <string.h>

#define ICON_QUEUE_CAP 32

static struct {
    HANDLE            thread;
    HANDLE            event;
    CRITICAL_SECTION  lock;
    wchar_t           queue[ICON_QUEUE_CAP][MAX_PATH];   /* oldest first */
    int               px;                                /* size of the latest request */
    int               count;
    wchar_t           inflight[MAX_PATH];
    volatile LONG     running;
    HWND              hwnd;
    UINT              msg;
    bool              started;
} g_loader;

static DWORD WINAPI loader_proc(LPVOID unused)
{
    (void)unused;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    while (g_loader.running) {
        WaitForSingleObject(g_loader.event, INFINITE);

        for (;;) {
            wchar_t path[MAX_PATH];
            int px;
            EnterCriticalSection(&g_loader.lock);
            if (!g_loader.running || g_loader.count == 0) {
                LeaveCriticalSection(&g_loader.lock);
                break;
            }
            /* LIFO: the latest keystroke's rows are the ones on screen. */
            wcscpy(path, g_loader.queue[--g_loader.count]);
            wcscpy(g_loader.inflight, path);
            px = g_loader.px;
            LeaveCriticalSection(&g_loader.lock);

            IconLoadResult *r = (IconLoadResult *)calloc(1, sizeof(*r));
            if (r) {
                wcscpy(r->path, path);
                r->px = px;
                r->icon = icon_get_for_path(path, px);
                if (!PostMessageW(g_loader.hwnd, g_loader.msg, 0, (LPARAM)r)) {
                    if (r->icon) DestroyIcon(r->icon);
                    free(r);
                }
            }

            EnterCriticalSection(&g_loader.lock);
            g_loader.inflight[0] = L'\0';
            LeaveCriticalSection(&g_loader.lock);
        }
    }

    CoUninitialize();
    return 0;
}

void icon_loader_start(HWND notify_hwnd, UINT msg)
{
    if (g_loader.started) return;
    InitializeCriticalSection(&g_loader.lock);
    g_loader.event = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_loader.hwnd = notify_hwnd;
    g_loader.msg = msg;
    g_loader.running = 1;
    g_loader.thread = CreateThread(NULL, 0, loader_proc, NULL, 0, NULL);
    g_loader.started = true;
}

void icon_loader_request(const wchar_t *path, int px)
{
    if (!g_loader.started || !path || !*path || wcslen(path) >= MAX_PATH) return;

    EnterCriticalSection(&g_loader.lock);
    /* After a DPI change an in-flight load is at the old size and will be dropped. */
    bool dup = px == g_loader.px && _wcsicmp(g_loader.inflight, path) == 0;
    g_loader.px = px;
    for (int i = 0; i < g_loader.count && !dup; i++)
        dup = _wcsicmp(g_loader.queue[i], path) == 0;
    if (!dup) {
        if (g_loader.count == ICON_QUEUE_CAP) {
            memmove(g_loader.queue[0], g_loader.queue[1],
                    sizeof(g_loader.queue[0]) * (ICON_QUEUE_CAP - 1));
            g_loader.count--;
        }
        wcscpy(g_loader.queue[g_loader.count++], path);
    }
    LeaveCriticalSection(&g_loader.lock);
    if (!dup) SetEvent(g_loader.event);
}

void icon_loader_stop(void)
{
    if (!g_loader.started) return;
    g_loader.running = 0;
    SetEvent(g_loader.event);
    WaitForSingleObject(g_loader.thread, INFINITE);
    CloseHandle(g_loader.thread);
    CloseHandle(g_loader.event);

    /* Results the worker posted but the UI never handled. */
    MSG m;
    while (PeekMessageW(&m, g_loader.hwnd, g_loader.msg, g_loader.msg, PM_REMOVE)) {
        IconLoadResult *r = (IconLoadResult *)m.lParam;
        if (r) {
            if (r->icon) DestroyIcon(r->icon);
            free(r);
        }
    }
    DeleteCriticalSection(&g_loader.lock);
    g_loader.started = false;
}
