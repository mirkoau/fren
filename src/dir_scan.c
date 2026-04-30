#include "dir_scan.h"

#include <shlwapi.h>
#include <stdio.h>
#include <wchar.h>

void dir_scan_recursive(const wchar_t *dir, int max_depth,
                        dir_scan_cb cb, void *user)
{
    wchar_t pattern[MAX_PATH];
    _snwprintf(pattern, MAX_PATH, L"%s\\*", dir);

    WIN32_FIND_DATAW fd;
    HANDLE hFind = FindFirstFileW(pattern, &fd);
    if (hFind == INVALID_HANDLE_VALUE) return;

    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0)
            continue;

        wchar_t full_path[MAX_PATH];
        _snwprintf(full_path, MAX_PATH, L"%s\\%s", dir, fd.cFileName);

        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (max_depth != 0)
                dir_scan_recursive(full_path,
                                   max_depth < 0 ? -1 : max_depth - 1,
                                   cb, user);
        } else {
            cb(full_path, user);
        }
    } while (FindNextFileW(hFind, &fd));

    FindClose(hFind);
}
