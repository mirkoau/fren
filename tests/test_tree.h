#ifndef FREN_TEST_TREE_H
#define FREN_TEST_TREE_H

/* Folder trees for tests, below the run's private temp folder. */
#include <windows.h>
#include <stdio.h>
#include <string.h>

static inline const wchar_t *tree_path(const wchar_t *rel)
{
    static wchar_t buf[8][MAX_PATH];
    static int at;
    wchar_t *p = buf[at++ & 7], tmp[MAX_PATH], full[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    GetLongPathNameW(tmp, full, MAX_PATH);
    swprintf(p, MAX_PATH, L"%stree%s%s", full, *rel ? L"\\" : L"", rel);
    return p;
}

/* Creates the folders on the way; `rel` ending in '\' is a folder. */
static inline bool tree_write(const wchar_t *rel, const char *text)
{
    wchar_t p[MAX_PATH];
    wcscpy_s(p, MAX_PATH, tree_path(rel));
    for (wchar_t *s = wcsstr(p, L"\\tree\\") + 1; (s = wcschr(s, L'\\')) != NULL; s++) {
        *s = 0;
        CreateDirectoryW(p, NULL);
        *s = L'\\';
    }
    if (p[wcslen(p) - 1] == L'\\') return true;
    HANDLE h = CreateFileW(p, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, CREATE_ALWAYS, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD w;
    WriteFile(h, text, (DWORD)strlen(text), &w, NULL);
    CloseHandle(h);
    return true;
}

static inline void tree_remove_at(const wchar_t *dir)
{
    wchar_t p[MAX_PATH];
    WIN32_FIND_DATAW fd;
    swprintf(p, MAX_PATH, L"%s\\*", dir);
    HANDLE h = FindFirstFileW(p, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        swprintf(p, MAX_PATH, L"%s\\%s", dir, fd.cFileName);
        SetFileAttributesW(p, FILE_ATTRIBUTE_NORMAL);
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileW(p);
        else if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) RemoveDirectoryW(p);   /* not its target */
        else tree_remove_at(p);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    RemoveDirectoryW(dir);
}

static inline void tree_remove(void) { tree_remove_at(tree_path(L"")); }

#endif
