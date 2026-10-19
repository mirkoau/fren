#include "dedup.h"
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define DEDUP_SLOTS      32768u
#define DEDUP_MAX_FILL   (DEDUP_SLOTS * 3u / 4u)
#define DEDUP_NAME_SLOTS 4096u
#define DEDUP_NAME_MAX_FILL (DEDUP_NAME_SLOTS * 3u / 4u)
#define DEDUP_NAME_KEY   260  /* matches IndexEntry.name capacity */

typedef struct {
    wchar_t key[MAX_PATH];  /* empty string = free slot */
} DedupSlot;

typedef struct {
    wchar_t key[DEDUP_NAME_KEY];  /* empty string = free slot */
} DedupNameSlot;

struct DedupSet {
    DedupSlot     *slots;
    unsigned       count;
    DedupNameSlot *name_slots;
    unsigned       name_count;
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
    s->name_slots = (DedupNameSlot *)calloc(DEDUP_NAME_SLOTS,
                                            sizeof(DedupNameSlot));
    if (!s->name_slots) { free(s->slots); free(s); return NULL; }
    return s;
}

void dedup_destroy(DedupSet *s)
{
    if (!s) return;
    free(s->name_slots);
    free(s->slots);
    free(s);
}

/* Canonicalize a display name: trim leading/trailing whitespace and
   lowercase. No path resolution. Output must be DEDUP_NAME_KEY wchars. */
static bool canonicalize_name(const wchar_t *in, wchar_t *out)
{
    if (!in) { out[0] = L'\0'; return false; }

    while (*in == L' ' || *in == L'\t') in++;
    if (!*in) { out[0] = L'\0'; return false; }

    wcsncpy(out, in, DEDUP_NAME_KEY - 1);
    out[DEDUP_NAME_KEY - 1] = L'\0';

    int len = (int)wcslen(out);
    while (len > 0 && (out[len - 1] == L' ' || out[len - 1] == L'\t'))
        out[--len] = L'\0';
    if (len == 0) return false;

    _wcslwr(out);
    return true;
}

/* Probe the name table. If `insert` is true, writes the key on a miss. */
static bool name_seen_or_insert(DedupSet *s, const wchar_t *key, bool insert)
{
    unsigned idx = hash_key(key) & (DEDUP_NAME_SLOTS - 1u);
    for (unsigned probe = 0; probe < DEDUP_NAME_SLOTS; probe++) {
        DedupNameSlot *slot = &s->name_slots[idx];
        if (slot->key[0] == L'\0') {
            if (insert) {
                wcsncpy(slot->key, key, DEDUP_NAME_KEY - 1);
                slot->key[DEDUP_NAME_KEY - 1] = L'\0';
                s->name_count++;
            }
            return false;
        }
        if (wcscmp(slot->key, key) == 0) return true;
        idx = (idx + 1u) & (DEDUP_NAME_SLOTS - 1u);
    }
    return false;
}

bool dedup_try_insert(DedupSet *s, const wchar_t *path)
{
    return dedup_try_insert_named(s, path, NULL);
}

bool dedup_try_insert_named(DedupSet *s, const wchar_t *path,
                            const wchar_t *display_name)
{
    if (!s || !path || !*path) return true;
    if (s->count >= DEDUP_MAX_FILL) return true;

    wchar_t name_key[DEDUP_NAME_KEY];
    bool have_name = canonicalize_name(display_name, name_key);

    /* Check name first — cheap probe, no inserts yet. */
    if (have_name && name_seen_or_insert(s, name_key, false)) return false;

    wchar_t key[MAX_PATH];
    canonicalize(path, key);

    unsigned idx = hash_key(key) & (DEDUP_SLOTS - 1u);
    for (unsigned probe = 0; probe < DEDUP_SLOTS; probe++) {
        DedupSlot *slot = &s->slots[idx];
        if (slot->key[0] == L'\0') {
            wcsncpy(slot->key, key, MAX_PATH - 1);
            slot->key[MAX_PATH - 1] = L'\0';
            s->count++;
            /* Stop adding names past the fill limit: a full open-addressed
               table turns every probe into a whole-table scan. Names already
               stored still dedup. */
            if (have_name && s->name_count < DEDUP_NAME_MAX_FILL)
                name_seen_or_insert(s, name_key, true);
            return true;
        }
        if (wcscmp(slot->key, key) == 0) return false;
        idx = (idx + 1u) & (DEDUP_SLOTS - 1u);
    }
    return true;
}
