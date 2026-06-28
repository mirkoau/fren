#include "frequent.h"

typedef struct { int idx; double score; int count; } Cand;

/* Strict "a ranks before b": higher score, then higher launch count, then
 * lower index (stable). */
static int cand_better(const Cand *a, const Cand *b)
{
    if (a->score != b->score) return a->score > b->score;
    if (a->count != b->count) return a->count > b->count;
    return a->idx < b->idx;
}

int frequent_select(const IndexEntry *entries, int count,
                    const UsageData *usage, ULONGLONG now,
                    int out_idx[FREQUENT_MAX])
{
    Cand top[FREQUENT_MAX];
    int n = 0;

    for (int i = 0; i < count; i++) {
        if (entries[i].type != INDEX_TYPE_APP) continue;
        int c = usage_get_count(usage, entries[i].path);
        if (c <= 0) continue;

        Cand cur = { i, usage_frecency_score(usage, entries[i].path, now), c };

        /* Bounded top-4 insertion: walk left while cur beats the kept item. */
        int pos = n;
        while (pos > 0 && cand_better(&cur, &top[pos - 1])) pos--;
        if (pos >= FREQUENT_MAX) continue;   /* worse than all 4 kept */

        int last = (n < FREQUENT_MAX) ? n : FREQUENT_MAX - 1;
        for (int k = last; k > pos; k--) top[k] = top[k - 1];
        top[pos] = cur;
        if (n < FREQUENT_MAX) n++;
    }

    for (int i = 0; i < n; i++) out_idx[i] = top[i].idx;
    return n;
}
