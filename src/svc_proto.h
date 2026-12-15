#ifndef FREN_SVC_PROTO_H
#define FREN_SVC_PROTO_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <wchar.h>

/* Wire protocol between fren.exe and fren_svc.exe over \\.\pipe\fren-indexer-<user SID>.
 * One pipe message (message-mode pipe) = one frame. Pure encode/decode over byte
 * buffers, no Win32: pipe input is untrusted, so every decoder validates every field
 * and the exact total length, and returns failure rather than guessing.
 *
 * Frame (little endian):  u32 magic | u16 version | u16 type | body
 *   REQ_QUERY    body: u32 gen | u32 max | u32 qlen | wchar q[qlen]
 *   RESP_RESULTS body: u32 gen | u32 count | count x { u16 flags | u16 plen | wchar path[plen] }
 *   REQ_STATUS   body: (empty)
 *   RESP_STATUS  body: u32 count | count x { u16 letter | u16 state | u32 0 | u32 files_lo | u32 files_hi }
 *   REQ_CREATE_JOURNAL body: u16 letter | u16 0 | u32 SVC_CREATE_CONFIRM
 *   RESP_CREATE  body: u16 letter | u16 0 | u32 code
 *   RESP_ERROR   body: u32 code */

#define SVC_MAGIC        0x4E504652u   /* "RFPN" */
#define SVC_VERSION      1
#define SVC_HEADER_SIZE  8

#define SVC_MAX_QUERY    256           /* wchars */
#define SVC_MAX_ROWS     50
#define SVC_PATH_MAX     260           /* wchars including the terminator */
#define SVC_MAX_VOLUMES  26
#define SVC_MAX_MSG      (SVC_HEADER_SIZE + 8 + SVC_MAX_ROWS * (4 + (SVC_PATH_MAX - 1) * 2))
#define SVC_REQ_MAX_MSG  (SVC_HEADER_SIZE + 12 + SVC_MAX_QUERY * 2)

#define SVC_SERVICE_NAME  L"fren-indexer"
#define SVC_EXE_NAME      L"fren_svc.exe"
#define SVC_PIPE_PREFIX   L"\\\\.\\pipe\\fren-indexer-"   /* the per-user pipe name prefix */
#define SVC_SID_MAX       128

#define SVC_CREATE_CONFIRM 0x4C4E4A43u   /* "CJNL": only an explicit, confirmed UI action sends it */

enum {
    SVC_REQ_QUERY          = 1,
    SVC_REQ_STATUS         = 2,
    SVC_REQ_CREATE_JOURNAL = 3,
    SVC_RESP_RESULTS       = 0x101,
    SVC_RESP_STATUS        = 0x102,
    SVC_RESP_CREATE        = 0x103,
    SVC_RESP_ERROR         = 0x1FF
};

/* Per-volume state reported by STATUS. */
enum {
    SVC_VOL_READY          = 0,
    SVC_VOL_JOURNAL_ABSENT = 1,   /* no USN journal; fren may offer to create one */
    SVC_VOL_ENUMERATING    = 2,
    SVC_VOL_ERROR          = 3
};

/* RESP_CREATE codes. */
enum {
    SVC_CREATE_ACCEPTED    = 0,
    SVC_CREATE_BAD_VOLUME  = 1,
    SVC_CREATE_NOT_ABSENT  = 2,
    SVC_CREATE_NOT_ALLOWED = 3
};

/* RESP_ERROR codes. */
enum { SVC_ERR_BAD_REQUEST = 1, SVC_ERR_FILTER_FAILED = 2 };

typedef struct SvcQuery {
    uint32_t gen, max;
    wchar_t  text[SVC_MAX_QUERY + 1];
} SvcQuery;

typedef struct SvcRow {
    wchar_t  path[SVC_PATH_MAX];
    uint16_t flags;                 /* FILE_REC_DIR / HIDDEN / SYSTEM bits */
} SvcRow;

typedef struct SvcVolume {
    wchar_t  letter;
    uint16_t state;
    uint64_t files;
} SvcVolume;

/* Writes the per-user pipe name for a SID string such as "S-1-5-21-1-2-3-1001".
 * Returns false if the string isn't plain SID characters (only S, digits and '-',
 * 3..SVC_SID_MAX-1 chars) or the name doesn't fit - the name is built from it. */
bool svc_pipe_name(const wchar_t *sid_string, wchar_t *out, size_t cap);

/* Validates the header; returns the frame type or -1 (short, bad magic/version). */
int svc_msg_type(const void *buf, size_t len);

/* Each encoder returns the frame size, or 0 if it doesn't fit / an argument is invalid. */
size_t svc_encode_query(uint32_t gen, uint32_t max, const wchar_t *text, void *buf, size_t cap);
size_t svc_encode_results(uint32_t gen, const SvcRow *rows, int n, void *buf, size_t cap);
size_t svc_encode_status_req(void *buf, size_t cap);
size_t svc_encode_status(const SvcVolume *v, int n, void *buf, size_t cap);
size_t svc_encode_create_req(wchar_t letter, void *buf, size_t cap);
size_t svc_encode_create_resp(wchar_t letter, uint32_t code, void *buf, size_t cap);
size_t svc_encode_error(uint32_t code, void *buf, size_t cap);

/* Decoders: true / row count on success, false / -1 on anything malformed. */
bool svc_decode_query(const void *buf, size_t len, SvcQuery *out);
int  svc_decode_results(const void *buf, size_t len, uint32_t *gen, SvcRow *rows, int max);
bool svc_decode_status_req(const void *buf, size_t len);
int  svc_decode_status(const void *buf, size_t len, SvcVolume *out, int max);
bool svc_decode_create_req(const void *buf, size_t len, wchar_t *letter);
bool svc_decode_create_resp(const void *buf, size_t len, wchar_t *letter, uint32_t *code);
bool svc_decode_error(const void *buf, size_t len, uint32_t *code);

#endif
