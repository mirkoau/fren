#include "everything_ipc.h"
#include "file_store.h"
#include <string.h>

#define MAX_NAME_CHARS 32767
#define REPLY_CLASS    L"FrenEverythingReply"
#define QUERY_TIMEOUT_MS 1000

/* ---------- pure wire code ---------- */

size_t everything_build_query2(const wchar_t *search, uint32_t reply_hwnd, uint32_t reply_id,
                               uint32_t max_results, uint32_t search_flags,
                               void *buf, size_t cap)
{
    size_t chars = search ? wcslen(search) : 0;
    size_t need = sizeof(EVERYTHING_IPC_QUERY2) + (chars + 1) * sizeof(wchar_t);
    if (chars == 0 || chars > MAX_NAME_CHARS || need > cap) return 0;

    EVERYTHING_IPC_QUERY2 q = {
        .reply_hwnd = reply_hwnd,
        .reply_copydata_message = reply_id,
        .search_flags = search_flags,
        .offset = 0,
        .max_results = max_results,
        .request_flags = EVERYTHING_FREN_REQUEST,
        .sort_type = EVERYTHING_IPC_SORT_NAME_ASCENDING,
    };
    memcpy(buf, &q, sizeof(q));
    memcpy((char *)buf + sizeof(q), search, (chars + 1) * sizeof(wchar_t));
    return need;
}

/* Reads a DWORD-length-prefixed, null-terminated string at *off; advances *off. */
static bool read_str(const unsigned char *d, size_t size, size_t *off, const wchar_t **s, DWORD *len)
{
    DWORD n;
    if (*off + sizeof(DWORD) > size) return false;
    memcpy(&n, d + *off, sizeof(n));
    *off += sizeof(DWORD);
    if (n > MAX_NAME_CHARS) return false;
    size_t bytes = ((size_t)n + 1) * sizeof(wchar_t);
    if (*off + bytes > size) return false;
    *s = (const wchar_t *)(d + *off);
    if (memcmp(d + *off + (size_t)n * sizeof(wchar_t), L"\0", sizeof(wchar_t)) != 0) return false;
    *len = n;
    *off += bytes;
    return true;
}

int everything_parse_list2(const void *data, size_t size, EverythingHit *out, int max)
{
    const unsigned char *d = (const unsigned char *)data;
    EVERYTHING_IPC_LIST2 list;
    if (!data || size < sizeof(list) || max <= 0) return -1;
    memcpy(&list, d, sizeof(list));
    if (list.request_flags != EVERYTHING_FREN_REQUEST) return -1;
    if (list.numitems > (size - sizeof(list)) / sizeof(EVERYTHING_IPC_ITEM2)) return -1;

    int n = 0;
    for (DWORD i = 0; i < list.numitems && n < max; i++) {
        EVERYTHING_IPC_ITEM2 it;
        memcpy(&it, d + sizeof(list) + (size_t)i * sizeof(it), sizeof(it));

        size_t off = it.data_offset;
        const wchar_t *name, *path;
        DWORD name_len, path_len, attrs;
        if (off > size) return -1;
        if (!read_str(d, size, &off, &name, &name_len)) return -1;
        if (!read_str(d, size, &off, &path, &path_len)) return -1;
        if (off + sizeof(DWORD) > size) return -1;
        memcpy(&attrs, d + off, sizeof(attrs));

        EverythingHit *h = &out[n];
        bool root = (it.flags & EVERYTHING_IPC_ROOT) != 0;
        int len;
        if (path_len == 0) {
            /* a drive comes back as "C:": give it the backslash a root path has */
            len = _snwprintf(h->path, MAX_PATH, root ? L"%.*ls\\" : L"%.*ls", (int)name_len, name);
        } else {
            bool sep = path[path_len - 1] != L'\\';
            len = _snwprintf(h->path, MAX_PATH, sep ? L"%.*ls\\%.*ls" : L"%.*ls%.*ls",
                             (int)path_len, path, (int)name_len, name);
        }
        if (len < 0 || len >= MAX_PATH || name_len == 0) continue;   /* too long for fren: skip */
        h->path[len] = L'\0';
        h->flags = 0;
        if (it.flags & EVERYTHING_IPC_FOLDER) h->flags |= FILE_REC_DIR;
        if (attrs & FILE_ATTRIBUTE_HIDDEN) h->flags |= FILE_REC_HIDDEN;
        if (attrs & FILE_ATTRIBUTE_SYSTEM) h->flags |= FILE_REC_SYSTEM;
        n++;
    }
    return n;
}

/* ---------- runtime ---------- */

static struct {
    volatile LONG  enabled;
    HWND           hwnd;
    HANDLE         thread, ready, reply;
    CRITICAL_SECTION cs;
    bool           cs_init;
    EverythingHit *out;
    int            max, n;
    volatile LONG  quit;
} E;

void everything_set_enabled(bool enabled)
{
    InterlockedExchange(&E.enabled, enabled ? 1 : 0);
}

bool everything_active(void)
{
    return E.enabled && FindWindowW(EVERYTHING_IPC_WNDCLASSW, NULL) != NULL;
}

static LRESULT CALLBACK reply_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_COPYDATA) {
        const COPYDATASTRUCT *cds = (const COPYDATASTRUCT *)l;
        if (cds && cds->dwData == EVERYTHING_REPLY_ID) {
            EnterCriticalSection(&E.cs);
            if (E.out) {
                int n = everything_parse_list2(cds->lpData, cds->cbData, E.out, E.max);
                E.n = n;
                E.out = NULL;
                SetEvent(E.reply);
            }
            LeaveCriticalSection(&E.cs);
            return TRUE;
        }
    }
    return DefWindowProcW(h, m, w, l);
}

static DWORD WINAPI reply_thread(LPVOID unused)
{
    (void)unused;
    HINSTANCE inst = GetModuleHandleW(NULL);
    WNDCLASSEXW wc = { .cbSize = sizeof(wc), .lpfnWndProc = reply_proc,
                       .hInstance = inst, .lpszClassName = REPLY_CLASS };
    RegisterClassExW(&wc);
    E.hwnd = CreateWindowExW(0, REPLY_CLASS, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, inst, NULL);
    if (E.hwnd) {
        /* An elevated Everything may reply from a higher integrity level. */
        ChangeWindowMessageFilterEx(E.hwnd, WM_COPYDATA, MSGFLT_ALLOW, NULL);
    }
    SetEvent(E.ready);
    if (!E.hwnd) return 1;

    MSG msg;
    while (!E.quit && GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    DestroyWindow(E.hwnd);
    UnregisterClassW(REPLY_CLASS, inst);
    E.hwnd = NULL;
    return 0;
}

static bool ensure_started(void)
{
    if (E.hwnd) return true;
    if (!E.cs_init) {
        InitializeCriticalSection(&E.cs);
        E.cs_init = true;
    }
    if (E.thread) {
        /* An earlier start is still pending, or exited without a window. */
        if (WaitForSingleObject(E.thread, 0) != WAIT_OBJECT_0) return false;
        CloseHandle(E.thread);
        E.thread = NULL;
    }
    if (!E.ready) E.ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!E.reply) E.reply = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!E.ready || !E.reply) return false;
    ResetEvent(E.ready);
    E.quit = 0;
    E.thread = CreateThread(NULL, 0, reply_thread, NULL, 0, NULL);
    if (!E.thread) return false;
    WaitForSingleObject(E.ready, 2000);
    return E.hwnd != NULL;
}

int everything_query(const wchar_t *query, EverythingHit *out, int max,
                     const volatile LONG *gen_ptr, LONG gen)
{
    HWND ev = FindWindowW(EVERYTHING_IPC_WNDCLASSW, NULL);
    if (!E.enabled || !ev || !ensure_started()) return -1;
    if (max > EVERYTHING_MAX_RESULTS) max = EVERYTHING_MAX_RESULTS;

    unsigned char buf[sizeof(EVERYTHING_IPC_QUERY2) + 1024 * sizeof(wchar_t)];
    DWORD flags = wcschr(query, L'\\') ? EVERYTHING_IPC_MATCHPATH : 0;
    size_t bytes = everything_build_query2(query, (uint32_t)(uintptr_t)E.hwnd, EVERYTHING_REPLY_ID,
                                           (uint32_t)max, flags, buf, sizeof(buf));
    if (bytes == 0) return -1;

    EnterCriticalSection(&E.cs);
    E.out = out;
    E.max = max;
    E.n = -1;
    ResetEvent(E.reply);
    LeaveCriticalSection(&E.cs);

    COPYDATASTRUCT cds = { EVERYTHING_IPC_COPYDATA_QUERY2W, (DWORD)bytes, buf };
    DWORD_PTR res = 0;
    int result = -1;
    if (SendMessageTimeoutW(ev, WM_COPYDATA, (WPARAM)E.hwnd, (LPARAM)&cds,
                            SMTO_ABORTIFHUNG, 500, &res) && res) {
        for (int waited = 0; waited < QUERY_TIMEOUT_MS; waited += 10) {
            if (gen_ptr && *gen_ptr != gen) break;
            if (WaitForSingleObject(E.reply, 10) == WAIT_OBJECT_0) break;
        }
    }

    /* Detach the buffer so a late reply can't write into freed stack. */
    EnterCriticalSection(&E.cs);
    result = E.n;
    E.out = NULL;
    LeaveCriticalSection(&E.cs);
    return result;
}

void everything_stop(void)
{
    if (!E.thread) return;
    E.quit = 1;
    if (E.hwnd) PostMessageW(E.hwnd, WM_NULL, 0, 0);
    PostThreadMessageW(GetThreadId(E.thread), WM_QUIT, 0, 0);
    WaitForSingleObject(E.thread, 3000);
    CloseHandle(E.thread);
    E.thread = NULL;
}
