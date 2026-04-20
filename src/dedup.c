#include "dedup.h"
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define DEDUP_SLOTS    32768u
#define DEDUP_MAX_FILL (DEDUP_SLOTS * 3u / 4u)

typedef struct {
    wchar_t key[MAX_PATH];  /* empty string = free slot */
} DedupSlot;

struct DedupSet {
    DedupSlot *slots;
    unsigned   count;
};

static unsigned hash_key(const wchar_t *s)
{
    /* FNV-1a over the wchar_t sequence. */
    unsigned h = 2166136261u;
    for (; *s; s++) {
        h ^= (unsigned)*s;
        h *= 16777619u;
    }
    return h;
}

/* Canonicalize `in` into `out` (size MAX_PATH). */
static void canonicalize(const wchar_t *in, wchar_t *out)
{
    wchar_t tmp[MAX_PATH];
    DWORD n = GetFullPathNameW(in, MAX_PATH, tmp, NULL);
    if (n == 0 || n >= MAX_PATH) {
        wcsncpy(tmp, in, MAX_PATH - 1);
        tmp[MAX_PATH - 1] = L'\0';
    }

    /* Strip ",<optional sign><digits>" suffix (from registry DisplayIcon). */
    wchar_t *comma = wcsrchr(tmp, L',');
    if (comma) {
        const wchar_t *p = comma + 1;
        if (*p == L'-' || *p == L'+') p++;
        int only_digits = (*p != L'\0');
        for (; *p; p++) {
            if (*p < L'0' || *p > L'9') { only_digits = 0; break; }
        }
        if (only_digits) *comma = L'\0';
    }

    /* Trim trailing whitespace. */
    int len = (int)wcslen(tmp);
    while (len > 0 && (tmp[len - 1] == L' ' || tmp[len - 1] == L'\t'))
        tmp[--len] = L'\0';

    _wcslwr(tmp);

    wcsncpy(out, tmp, MAX_PATH - 1);
    out[MAX_PATH - 1] = L'\0';
}

DedupSet *dedup_create(void)
{
    DedupSet *s = (DedupSet *)calloc(1, sizeof(*s));
    if (!s) return NULL;
    s->slots = (DedupSlot *)calloc(DEDUP_SLOTS, sizeof(DedupSlot));
    if (!s->slots) { free(s); return NULL; }
    return s;
}

void dedup_destroy(DedupSet *s)
{
    if (!s) return;
    free(s->slots);
    free(s);
}

bool dedup_try_insert(DedupSet *s, const wchar_t *path)
{
    if (!s || !path || !*path) return true;
    if (s->count >= DEDUP_MAX_FILL) return true;

    wchar_t key[MAX_PATH];
    canonicalize(path, key);

    unsigned idx = hash_key(key) & (DEDUP_SLOTS - 1u);
    for (unsigned probe = 0; probe < DEDUP_SLOTS; probe++) {
        DedupSlot *slot = &s->slots[idx];
        if (slot->key[0] == L'\0') {
            wcsncpy(slot->key, key, MAX_PATH - 1);
            slot->key[MAX_PATH - 1] = L'\0';
            s->count++;
            return true;
        }
        if (wcscmp(slot->key, key) == 0) return false;
        idx = (idx + 1u) & (DEDUP_SLOTS - 1u);
    }
    return true;
}
