#ifndef FREN_USN_PARSE_H
#define FREN_USN_PARSE_H

#include <stdint.h>
#include <stddef.h>
#include <wchar.h>

/* Pure parsing of USN_RECORD_V2 byte buffers (FSCTL_ENUM_USN_DATA / FSCTL_READ_USN_JOURNAL
 * output). No Win32 types: the constants are mirrored here so this compiles into the tests. */

#define USNP_REASON_FILE_CREATE  0x00000100u
#define USNP_REASON_FILE_DELETE  0x00000200u
#define USNP_REASON_RENAME_OLD   0x00001000u
#define USNP_REASON_RENAME_NEW   0x00002000u
#define USNP_REASON_CLOSE        0x80000000u

#define USNP_ATTR_HIDDEN     0x00000002u
#define USNP_ATTR_SYSTEM     0x00000004u
#define USNP_ATTR_DIRECTORY  0x00000010u

#define USNP_MAX_NAME 255   /* NTFS limit, in UTF-16 units */

typedef struct UsnRec {
    uint64_t frn;
    uint64_t parent_frn;
    int64_t  usn;
    uint32_t reason;
    uint32_t attrs;
    int      name_len;
    wchar_t  name[USNP_MAX_NAME + 1];   /* NUL-terminated copy */
} UsnRec;

/* Parses one record at the start of buf[0..avail). Returns:
 *   1  parsed a V2 record into *out, *used = bytes to advance
 *   0  a well-formed record of another major version: skip *used bytes, *out untouched
 *      (also returned for a V2 record whose name is "." / ".." or holds / : * ? " < > | or a
 *      control char: skipped, since such a name could redirect a rebuilt path)
 *  -1  malformed (truncated, bad length/offsets, empty or illegal name): stop reading
 * Every field is bounds-checked against both RecordLength and avail. */
int usn_parse_record(const uint8_t *buf, size_t avail, UsnRec *out, size_t *used);

/* The first 8 bytes of an ENUM/READ output are the next start FRN / USN. Returns false
 * if len < 8. Records follow at offset 8. */
int usn_buffer_header(const uint8_t *buf, size_t len, uint64_t *next);

#endif
