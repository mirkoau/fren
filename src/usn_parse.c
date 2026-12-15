#include "usn_parse.h"
#include <stdbool.h>
#include <string.h>

/* USN_RECORD_V2 layout (offsets in bytes). Read with memcpy: buffers are only
 * guaranteed byte-aligned and may come from anywhere. */
#define OFF_RECORD_LENGTH   0
#define OFF_MAJOR           4
#define OFF_FRN             8
#define OFF_PARENT_FRN     16
#define OFF_USN            24
#define OFF_REASON         40
#define OFF_ATTRS          52
#define OFF_NAME_LENGTH    56
#define OFF_NAME_OFFSET    58
#define V2_HEADER_SIZE     60

static uint16_t rd16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }
static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint64_t rd64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }

int usn_buffer_header(const uint8_t *buf, size_t len, uint64_t *next)
{
    if (!buf || len < 8) return 0;
    *next = rd64(buf);
    return 1;
}

int usn_parse_record(const uint8_t *buf, size_t avail, UsnRec *out, size_t *used)
{
    if (!buf || !used || avail < 8) return -1;
    uint32_t rlen = rd32(buf + OFF_RECORD_LENGTH);
    uint16_t major = rd16(buf + OFF_MAJOR);
    /* A record never straddles the buffer, is 8-byte aligned and holds at least the
     * length+version words; anything else means we've lost sync. */
    if (rlen < 8 || rlen > avail || (rlen & 7u) != 0) return -1;

    if (major != 2) {
        *used = rlen;
        return 0;
    }
    if (!out || rlen < V2_HEADER_SIZE) return -1;

    uint32_t nlen = rd16(buf + OFF_NAME_LENGTH);
    uint32_t noff = rd16(buf + OFF_NAME_OFFSET);
    if (nlen == 0 || (nlen & 1u) != 0 || nlen > USNP_MAX_NAME * 2u) return -1;
    if (noff < V2_HEADER_SIZE || (uint64_t)noff + nlen > rlen) return -1;

    int n = (int)(nlen / 2);
    bool illegal = false;
    for (int i = 0; i < n; i++) {
        uint16_t c = rd16(buf + noff + (size_t)i * 2);
        if (c == 0 || c == L'\\') return -1;   /* can't occur in an NTFS name; would corrupt paths */
        /* Names with these (possible via WSL / the native API) could make a path mean
         * something else once re-parsed as a Win32 path; such records are skipped, not fatal. */
        if (c < 0x20 || c == L'/' || c == L':' || c == L'*' || c == L'?' || c == L'"' ||
            c == L'<' || c == L'>' || c == L'|')
            illegal = true;
        out->name[i] = (wchar_t)c;
    }
    out->name[n] = L'\0';
    if ((n == 1 && out->name[0] == L'.') || (n == 2 && out->name[0] == L'.' && out->name[1] == L'.'))
        illegal = true;
    if (illegal) { *used = rlen; return 0; }
    out->name_len = n;
    out->frn = rd64(buf + OFF_FRN);
    out->parent_frn = rd64(buf + OFF_PARENT_FRN);
    out->usn = (int64_t)rd64(buf + OFF_USN);
    out->reason = rd32(buf + OFF_REASON);
    out->attrs = rd32(buf + OFF_ATTRS);
    *used = rlen;
    return 1;
}
