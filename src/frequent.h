#ifndef FREN_FREQUENT_H
#define FREN_FREQUENT_H

#include <windows.h>
#include "search.h"
#include "usage.h"

#define FREQUENT_MAX 4

/* Pick the top (<=4) most-frecent apps for the frequent-results row.
 * Considers only entries with type == INDEX_TYPE_APP that have at least one
 * recorded launch (usage_get_count > 0). Ranks by usage_frecency_score
 * (unclamped decayed sum), ties broken by raw launch count, then index order
 * (stable). Writes chosen entry indices (best first) into out_idx; returns n. */
int frequent_select(const IndexEntry *entries, int count,
                    const UsageData *usage, ULONGLONG now,
                    int out_idx[FREQUENT_MAX]);

#endif /* FREN_FREQUENT_H */
