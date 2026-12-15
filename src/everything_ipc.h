#ifndef FREN_EVERYTHING_IPC_H
#define FREN_EVERYTHING_IPC_H

#include <windows.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

/* Constants and wire layouts below are copied from voidtools' official
 * ipc/everything_ipc.h (Everything-SDK.zip, https://www.voidtools.com/Everything-SDK.zip,
 * verified 2026-12-15). EVERYTHING_IPC_COPYDATA_QUERY2 needs Everything 1.4.1+. */

/* The IPC window every running Everything creates. */
#define EVERYTHING_IPC_WNDCLASSW                 L"EVERYTHING_TASKBAR_NOTIFICATION"

#define EVERYTHING_IPC_COPYDATA_QUERY2W          18

#define EVERYTHING_IPC_MATCHPATH                 0x00000004   /* search_flags: match the path too */

#define EVERYTHING_IPC_SORT_NAME_ASCENDING       1

/* request_flags; data is returned in this bit order after each item's data_offset. */
#define EVERYTHING_IPC_QUERY2_REQUEST_NAME       0x00000001
#define EVERYTHING_IPC_QUERY2_REQUEST_PATH       0x00000002
#define EVERYTHING_IPC_QUERY2_REQUEST_ATTRIBUTES 0x00000100

/* EVERYTHING_IPC_ITEM2.flags */
#define EVERYTHING_IPC_FOLDER                    0x00000001
#define EVERYTHING_IPC_ROOT                      0x00000002   /* a drive/root */

#pragma pack(push, 1)
typedef struct EVERYTHING_IPC_QUERY2 {
    DWORD reply_hwnd;               /* 32 bits are enough for a window handle, even on x64 */
    DWORD reply_copydata_message;   /* dwData of the WM_COPYDATA that carries the reply */
    DWORD search_flags;
    DWORD offset;
    DWORD max_results;
    DWORD request_flags;
    DWORD sort_type;
    /* followed by the null-terminated search string (WCHAR for QUERY2W) */
} EVERYTHING_IPC_QUERY2;

typedef struct EVERYTHING_IPC_ITEM2 {
    DWORD flags;
    DWORD data_offset;              /* from the start of the EVERYTHING_IPC_LIST2 */
} EVERYTHING_IPC_ITEM2;

typedef struct EVERYTHING_IPC_LIST2 {
    DWORD totitems;
    DWORD numitems;
    DWORD offset;
    DWORD request_flags;
    DWORD sort_type;
    /* EVERYTHING_IPC_ITEM2 items[numitems]; then item data */
} EVERYTHING_IPC_LIST2;
#pragma pack(pop)

/* What fren asks for and the layout it can parse. */
#define EVERYTHING_FREN_REQUEST (EVERYTHING_IPC_QUERY2_REQUEST_NAME | \
                                 EVERYTHING_IPC_QUERY2_REQUEST_PATH | \
                                 EVERYTHING_IPC_QUERY2_REQUEST_ATTRIBUTES)
#define EVERYTHING_MAX_RESULTS   50
#define EVERYTHING_REPLY_ID      0x46524E31u   /* "FRN1": dwData of replies to fren */

typedef struct EverythingHit {
    wchar_t  path[MAX_PATH];   /* full path */
    uint16_t flags;            /* FILE_REC_DIR / HIDDEN / SYSTEM (file_store.h) */
} EverythingHit;

/* Pure: writes an EVERYTHING_IPC_QUERY2 + search text into buf. Returns the byte
 * count to put in COPYDATASTRUCT.cbData, or 0 if it doesn't fit / is empty. */
size_t everything_build_query2(const wchar_t *search, uint32_t reply_hwnd, uint32_t reply_id,
                               uint32_t max_results, uint32_t search_flags,
                               void *buf, size_t cap);

/* Pure: validates and parses a reply (EVERYTHING_IPC_LIST2 requested with
 * EVERYTHING_FREN_REQUEST). Returns the number of hits written (<= max), or -1 if the
 * buffer is malformed or has another layout. */
int everything_parse_list2(const void *data, size_t size, EverythingHit *out, int max);

/* Master switch (config.use_everything) and detection. everything_active() is true
 * when enabled and an Everything IPC window exists right now. */
void everything_set_enabled(bool enabled);
bool everything_active(void);

/* Sends `query` to Everything and waits (<= ~1 s) for the reply on a hidden window.
 * Returns the hit count, or -1 when Everything is unavailable, silent, or *gen_ptr
 * stopped matching `gen` (superseded query). Thread-safe against itself only for one
 * caller at a time (the file search worker). */
int everything_query(const wchar_t *query, EverythingHit *out, int max,
                     const volatile LONG *gen_ptr, LONG gen);

void everything_stop(void);

#endif
