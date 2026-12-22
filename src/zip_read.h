#ifndef FREN_ZIP_READ_H
#define FREN_ZIP_READ_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Reads entries of a ZIP held in memory. Limits apply to the bytes an entry really
 * produces, not to the sizes the archive claims. */
#define ZIP_MAX_ENTRIES     10000
#define ZIP_MAX_ENTRY_BYTES (100u << 20)
#define ZIP_MAX_TOTAL_BYTES (200u << 20)

typedef struct ZipReader ZipReader;

ZipReader *zip_open(const uint8_t *data, size_t len);   /* NULL if damaged or too many entries */
void       zip_close(ZipReader *z);
int        zip_count(const ZipReader *z);
/* Name of entry i, or "" when it is unusable. Valid until the next call. */
const char *zip_name(ZipReader *z, int i);
/* Heap, NUL-terminated (caller frees). NULL if absent, encrypted, damaged or too large.
 * Exact name first, then without regard to case. */
char *zip_read_entry(ZipReader *z, const char *name, size_t *len);
/* A read failed because of a size limit. */
bool  zip_over_budget(const ZipReader *z);

#ifdef FREN_TESTS
void zip_test_set_limits(size_t entry, size_t total);   /* 0, 0 restores the defaults */
#endif

#endif
