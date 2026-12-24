#include "dir_scan.h"

#include <shlwapi.h>
#include <stdbool.h>
#include <stdio.h>
#include <wchar.h>

/* _snwprintf leaves the buffer unterminated on truncation; treat an
   over-long path as unscannable instead of handing on a garbage string. */
static bool join_path(wchar_t *out, const wchar_t *dir, const wchar_t *name)
{
    int n = _snwprintf(out, MAX_PATH, L"%s\\%s", dir, name);
    return n >= 0 && n < MAX_PATH;
}

void dir_scan_recursive(const wchar_t *dir, int max_depth,
                        dir_scan_cb cb, void *user)
{
    wchar_t pattern[MAX_PATH];
    if (!join_path(pattern, dir, L"*")) return;

    WIN32_FIND_DATAW fd;
    HANDLE hFind = FindFirstFileW(pattern, &fd);
    if (hFind == INVALID_HANDLE_VALUE) return;

    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0)
            continue;

        wchar_t full_path[MAX_PATH];
        if (!join_path(full_path, dir, fd.cFileName)) continue;

        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (_wcsicmp(fd.cFileName, L"node_modules") == 0) continue;   /* packages, not the user's files */
            /* Don't follow junctions/symlinks: a link back up the tree would
               recurse until the path overflows. Other reparse directories
               (OneDrive/cloud placeholders) are real folders, so keep those. */
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
                (fd.dwReserved0 == IO_REPARSE_TAG_MOUNT_POINT ||
                 fd.dwReserved0 == IO_REPARSE_TAG_SYMLINK))
                continue;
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
