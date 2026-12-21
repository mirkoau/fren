#include "fuzz.h"
#include "index_cache.h"

#define HEADER 20

static void patch_hash(uint8_t *p, size_t n)
{
    uint64_t h = 1469598103934665603ull;
    for (size_t i = HEADER; i < n; i++) { h ^= p[i]; h *= 1099511628211ull; }
    memcpy(p + 12, &h, 8);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static Index *ix;
    if (!ix) ix = (Index *)calloc(1, sizeof(Index));
    CHECK(ix != NULL);

    /* As is, then with a valid hash so mutations get past the checksum. */
    if (!index_cache_load_buffer(ix, data, size)) CHECK(ix->count == 0);
    if (size < HEADER) return 0;
    uint8_t *copy = (uint8_t *)malloc(size);
    CHECK(copy != NULL);
    memcpy(copy, data, size);
    patch_hash(copy, size);
    bool ok = index_cache_load_buffer(ix, copy, size);
    free(copy);
    if (!ok) { CHECK(ix->count == 0); return 0; }

    CHECK(ix->count >= 0 && ix->count <= MAX_INDEX_ENTRIES);
    for (int i = 0; i < ix->count; i++) {
        const IndexEntry *e = &ix->entries[i];
        CHECK(e->path[0] && wcsnlen(e->path, MAX_PATH) < MAX_PATH);
        CHECK(wcsnlen(e->name, 260) < 260 && wcsnlen(e->alt_name, 64) < 64);
        CHECK(wcsnlen(e->company, 128) < 128 && wcsnlen(e->description, 256) < 256);
        CHECK(wcsnlen(e->icon_src, MAX_PATH) < MAX_PATH);
    }

    /* What was loaded survives a save/load cycle unchanged. */
    size_t n1 = 0, n2 = 0;
    int count = ix->count;
    unsigned char *s1 = index_cache_serialize(ix, &n1);
    CHECK(s1 && index_cache_load_buffer(ix, s1, n1) && ix->count == count);
    unsigned char *s2 = index_cache_serialize(ix, &n2);
    CHECK(s2 && n1 == n2 && memcmp(s1, s2, n1) == 0);
    free(s1);
    free(s2);
    return 0;
}
