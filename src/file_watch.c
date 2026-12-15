#include "file_watch.h"
#include "file_crawl.h"
#include <string.h>

#define MAX_REL_COMPONENTS 512

uint16_t file_watch_flags_from_attrs(DWORD a)
{
    uint16_t f = 0;
    if (a == INVALID_FILE_ATTRIBUTES) return 0;
    if (a & FILE_ATTRIBUTE_DIRECTORY) f |= FILE_REC_DIR;
    if (a & FILE_ATTRIBUTE_HIDDEN)    f |= FILE_REC_HIDDEN;
    if (a & FILE_ATTRIBUTE_SYSTEM)    f |= FILE_REC_SYSTEM;
    return f;
}

typedef struct Comp {
    const wchar_t *s;
    int            len;
} Comp;

/* Splits on backslashes, ignoring empty parts. Returns count, -1 if the path is unusable. */
static int split_rel(const wchar_t *rel, Comp *out, int max)
{
    int n = 0;
    const wchar_t *p = rel;
    while (*p) {
        while (*p == L'\\') p++;
        if (!*p) break;
        const wchar_t *start = p;
        while (*p && *p != L'\\') p++;
        if (n == max || p - start > 0xFFFF) return -1;
        out[n].s = start;
        out[n].len = (int)(p - start);
        n++;
    }
    return n;
}

static bool path_is_skipped(const Comp *c, int n)
{
    for (int i = 0; i < n; i++) {
        wchar_t name[MAX_PATH], prev[MAX_PATH];
        if (c[i].len >= MAX_PATH) continue;
        memcpy(name, c[i].s, (size_t)c[i].len * sizeof(wchar_t));
        name[c[i].len] = L'\0';
        prev[0] = L'\0';
        if (i > 0 && c[i - 1].len < MAX_PATH) {
            memcpy(prev, c[i - 1].s, (size_t)c[i - 1].len * sizeof(wchar_t));
            prev[c[i - 1].len] = L'\0';
        }
        if (file_crawl_skip_name(name, i > 0 ? prev : NULL)) return true;
    }
    return false;
}

bool fs_apply_event(FileStore *fs, uint32_t root_rec, DWORD action, const wchar_t *relpath,
                    uint16_t flags, uint32_t *rec_out)
{
    if (rec_out) *rec_out = FS_NONE;
    if (!relpath || root_rec >= fs->count) return false;

    Comp comps[MAX_REL_COMPONENTS];
    int n = split_rel(relpath, comps, MAX_REL_COMPONENTS);
    if (n <= 0 || path_is_skipped(comps, n)) return false;

    if (action == FILE_ACTION_ADDED || action == FILE_ACTION_RENAMED_NEW_NAME) {
        bool changed = false;
        uint32_t cur = root_rec;
        for (int i = 0; i < n; i++) {
            bool last = (i == n - 1);
            uint32_t next = fs_find_child(fs, cur, comps[i].s, comps[i].len);
            if (next == FS_NONE) {
                next = fs_add(fs, cur, comps[i].s, comps[i].len,
                              last ? flags : (uint16_t)FILE_REC_DIR);
                if (next == FS_NONE) return changed;
                changed = true;
            }
            cur = next;
        }
        if (rec_out) *rec_out = cur;
        return changed;
    }

    if (action == FILE_ACTION_REMOVED || action == FILE_ACTION_RENAMED_OLD_NAME) {
        uint32_t cur = root_rec;
        for (int i = 0; i < n; i++) {
            cur = fs_find_child(fs, cur, comps[i].s, comps[i].len);
            if (cur == FS_NONE) return false;
        }
        fs_mark_subtree_deleted(fs, cur);
        return true;
    }

    return false;
}

bool file_watch_open(FileWatch *w, const wchar_t *root)
{
    memset(w, 0, sizeof(*w));
    w->dir = CreateFileW(root, FILE_LIST_DIRECTORY,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                         OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, NULL);
    if (w->dir == INVALID_HANDLE_VALUE) { w->dir = NULL; return false; }
    w->event = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!w->event) { CloseHandle(w->dir); w->dir = NULL; return false; }
    w->ov.hEvent = w->event;
    return true;
}

int file_watch_wait(FileWatch *w, DWORD timeout_ms, FileWatchCb cb, void *ctx)
{
    if (!w->dir) return FILE_WATCH_ERROR;
    if (!w->pending) {
        ResetEvent(w->event);
        if (!ReadDirectoryChangesW(w->dir, w->buf, FILE_WATCH_BUF_BYTES, TRUE,
                                   FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME,
                                   NULL, &w->ov, NULL))
            return FILE_WATCH_ERROR;
        w->pending = true;
    }
    if (WaitForSingleObject(w->event, timeout_ms) == WAIT_TIMEOUT) return 0;

    DWORD bytes = 0;
    BOOL ok = GetOverlappedResult(w->dir, &w->ov, &bytes, FALSE);
    w->pending = false;
    if (!ok) return GetLastError() == ERROR_NOTIFY_ENUM_DIR ? FILE_WATCH_OVERFLOW : FILE_WATCH_ERROR;
    if (bytes == 0) return FILE_WATCH_OVERFLOW;

    int count = 0;
    const BYTE *p = (const BYTE *)w->buf;
    for (;;) {
        const FILE_NOTIFY_INFORMATION *fni = (const FILE_NOTIFY_INFORMATION *)p;
        wchar_t name[4096];
        int len = (int)(fni->FileNameLength / sizeof(wchar_t));
        if (len > 0 && len < 4096) {
            memcpy(name, fni->FileName, (size_t)len * sizeof(wchar_t));
            name[len] = L'\0';
            if (cb) cb(ctx, fni->Action, name);
            count++;
        }
        if (fni->NextEntryOffset == 0) break;
        p += fni->NextEntryOffset;
    }
    return count;
}

void file_watch_close(FileWatch *w)
{
    if (w->dir && w->pending) {
        CancelIoEx(w->dir, &w->ov);
        DWORD b;
        GetOverlappedResult(w->dir, &w->ov, &b, TRUE);
    }
    if (w->dir) CloseHandle(w->dir);
    if (w->event) CloseHandle(w->event);
    w->dir = NULL;
    w->event = NULL;
    w->pending = false;
}
