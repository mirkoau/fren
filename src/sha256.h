#ifndef FREN_SHA256_H
#define FREN_SHA256_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/* Plain streaming SHA-256 (FIPS 180-4). Used to verify fren_svc.exe against the hash
 * embedded in fren.exe before a LocalSystem service is registered from it. */

typedef struct Sha256 {
    uint32_t h[8];
    uint64_t total;
    uint8_t  buf[64];
    size_t   used;
} Sha256;

void sha256_init(Sha256 *s);
void sha256_update(Sha256 *s, const void *data, size_t n);
void sha256_final(Sha256 *s, uint8_t out[32]);

/* True if `hex` is exactly 64 hex digits (either case) equal to digest. */
bool sha256_matches_hex(const uint8_t digest[32], const char *hex);

#endif
