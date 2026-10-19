#include "file_util.h"

#include <stdio.h>
#include <stdlib.h>

char *file_read_all(const wchar_t *path, size_t *out_len)
{
    if (out_len) *out_len = 0;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;

    char *buf = NULL;
    LARGE_INTEGER size;
    if (GetFileSizeEx(h, &size) && size.QuadPart > 0 &&
        size.QuadPart <= 256LL * 1024 * 1024) {
        DWORD want = (DWORD)size.QuadPart, got = 0;
        buf = (char *)malloc((size_t)want + 1);
        if (buf && ReadFile(h, buf, want, &got, NULL) && got == want) {
            buf[got] = '\0';
            if (out_len) *out_len = got;
        } else {
            free(buf);
            buf = NULL;
        }
    }
    CloseHandle(h);
    return buf;
}

bool file_write_atomic(const wchar_t *path, const char *data, size_t len)
{
    wchar_t tmp[MAX_PATH];
    int n = _snwprintf(tmp, MAX_PATH, L"%s.tmp", path);
    if (n < 0 || n >= MAX_PATH) return false;

    HANDLE h = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;

    bool ok = true;
    while (len > 0) {
        DWORD chunk = len > 0x40000000u ? 0x40000000u : (DWORD)len;
        DWORD wrote = 0;
        if (!WriteFile(h, data, chunk, &wrote, NULL) || wrote == 0) { ok = false; break; }
        data += wrote;
        len  -= wrote;
    }
    /* No FlushFileBuffers: the threat is the process being killed mid-write
       (taskkill before every rebuild), which the OS cache survives; a disk
       sync per launch would stall the UI thread for little extra safety. */
    CloseHandle(h);

    if (!ok || !MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmp);
        return false;
    }
    return true;
}
