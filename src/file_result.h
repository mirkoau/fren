#ifndef FREN_FILE_RESULT_H
#define FREN_FILE_RESULT_H

#include <windows.h>
#include <stdbool.h>
#include <stdint.h>

/* The worker delivers a few more rows than MAX_RESULTS so that dropping rows that
 * duplicate an app result (Start Menu .lnk files) can't leave the file tier empty. */
#define FILE_RESULT_MAX 16

typedef struct FileResult {
    wchar_t path[MAX_PATH];
    wchar_t name[260];
    int     score;
    bool    is_dir;
} FileResult;

/* Heap block posted as lParam of WM_FREN_FILE_RESULTS; the UI frees it. */
typedef struct FileResultSet {
    uint32_t   gen;
    int        count;
    FileResult rows[FILE_RESULT_MAX];
} FileResultSet;

#endif
