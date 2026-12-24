#include "segments.h"
#include "dedup.h"
#include "blocklist.h"
#include <stdlib.h>
#include <string.h>

#define SEGMENT_START_CAP 256

void segment_init(Segment *s)
{
    memset(s, 0, sizeof(*s));
}

void segment_clear(Segment *s)
{
    s->count = 0;
}

void segment_free(Segment *s)
{
    free(s->entries);
    memset(s, 0, sizeof(*s));
}

IndexEntry *segment_push(Segment *s)
{
    if (s->count >= MAX_INDEX_ENTRIES) return NULL;
    if (s->count == s->cap) {
        int ncap = s->cap ? s->cap * 2 : SEGMENT_START_CAP;
        if (ncap > MAX_INDEX_ENTRIES) ncap = MAX_INDEX_ENTRIES;
        IndexEntry *grown = (IndexEntry *)realloc(s->entries, (size_t)ncap * sizeof(IndexEntry));
        if (!grown) return NULL;
        s->entries = grown;
        s->cap = ncap;
    }
    IndexEntry *e = &s->entries[s->count++];
    memset(e, 0, sizeof(*e));
    return e;
}

/* Packaged (Store) apps install under ...\WindowsApps\; a Win32 entry there that
 * duplicates a UWP entry by name is just the package's raw exe. */
static bool under_windowsapps(const wchar_t *path)
{
    for (const wchar_t *p = path; *p; p++)
        if (_wcsnicmp(p, L"\\WindowsApps\\", 13) == 0) return true;
    return false;
}

static bool uwp_has_name(const Segment *uwp, const wchar_t *name)
{
    for (int i = 0; i < uwp->count; i++)
        if (_wcsicmp(uwp->entries[i].name, name) == 0) return true;
    return false;
}

/* Sources whose apps are filtered for uninstallers (Uninstall-registry rows
 * have their own filter; indexed dirs produce files, which are left alone). */
static bool filters_uninstallers(int src)
{
    return src == SRC_START_MENU || src == SRC_APP_PATHS || src == SRC_PROGRAM_FILES;
}

Index *merge_segments(const Segment segs[SRC_COUNT])
{
    int total = 0;
    for (int src = 0; src < SRC_COUNT; src++) total += segs[src].count;
    if (total > MAX_INDEX_ENTRIES) total = MAX_INDEX_ENTRIES;

    Index *ix = (Index *)calloc(1, sizeof(Index));
    DedupSet *dedup = dedup_create();
    if (!ix || !dedup || !index_reserve(ix, total)) {
        index_free(ix);
        if (dedup) dedup_destroy(dedup);
        return NULL;
    }

    for (int src = 0; src < SRC_COUNT; src++) {
        const Segment *seg = &segs[src];
        for (int i = 0; i < seg->count && ix->count < MAX_INDEX_ENTRIES; i++) {
            const IndexEntry *e = &seg->entries[i];
            if (e->type == INDEX_TYPE_APP) {
                if (filters_uninstallers(src) && blocklist_is_uninstaller(e->name, e->path)) continue;
                if (src != SRC_UWP && under_windowsapps(e->path) &&
                    uwp_has_name(&segs[SRC_UWP], e->name)) continue;
            }
            /* Apps collapse on display name across sources (the higher-priority
             * source wins); files keep path-only dedup so same-named files in
             * different dirs remain distinct. */
            bool keep = (e->type == INDEX_TYPE_APP)
                ? dedup_try_insert_named(dedup, e->path, e->name)
                : dedup_try_insert(dedup, e->path);
            if (!keep) continue;
            ix->entries[ix->count++] = *e;
        }
    }

    dedup_destroy(dedup);
    index_finalize(ix);
    return ix;
}
