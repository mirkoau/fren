#include "search.h"
#include "usage.h"
#include "query_memory.h"
#include "aliases.h"
#include "blocklist.h"
#include <wchar.h>
#include <wctype.h>
#include <string.h>
#include <stdlib.h>
#include <stdbool.h>
#include <time.h>

#define SCORE_EXACT_FULL       2000
#define SCORE_EXACT_PREFIX     1500
/* SCORE_WORD_BOUNDARY (800) lives in search.h — shared with window.c. */
#define SCORE_INITIALS_BONUS    400
#define SCORE_SUBSTRING         400
#define SCORE_SUBSTRING_BOUNDARY_BONUS 50
#define SCORE_METADATA_PREFIX   350
#define SCORE_METADATA_SUBSTR   250
#define SCORE_SUBSEQUENCE       100
#define SCORE_TYPO_PREFIX        80
#define SCORE_TYPO_SUBSTRING     60
#define SCORE_MIN_THRESHOLD      55
#define SCORE_ALIAS_BONUS       500
#define SCORE_TYPE_APP_BONUS      5

/* Confidence multiplier for an uncorroborated speculative (Program Files
 * catch-all) entry. */
#define CONFIDENCE_SPECULATIVE  0.3

static const IndexEntry *g_sort_entries;

static int is_word_boundary(const wchar_t *str, int pos)
{
    if (pos == 0) return 1;
    wchar_t prev = str[pos - 1];
    wchar_t cur = str[pos];
    if (prev == L' ' || prev == L'-' || prev == L'_' || prev == L'.')
        return 1;
    if (iswlower(prev) && iswupper(cur))
        return 1;
    /* Treat a capital following another capital as a boundary so each letter of
     * an all-caps acronym counts as an initial ("AWS", "VLC") and the capital
     * starting a CamelWord after an acronym is caught (the 'V' in "PDFViewer").
     * Common for the dev tooling this launcher indexes. */
    if (iswupper(prev) && iswupper(cur))
        return 1;
    return 0;
}

/* Fold a character to a lowercase, accent-stripped base so accent-insensitive
 * queries match ("cafe" -> "Café", "muller" -> "Müller"). Covers the Latin-1
 * Supplement accented letters; everything else falls back to towlower. Applied
 * identically to query and candidate. Code points are numeric so this is
 * independent of the source file's encoding. Æ/ß fold to a single cell (a/s)
 * rather than expanding (ae/ss), which would change string length. */
static wchar_t fold_char(wchar_t c)
{
    switch (c) {
        case 0x00C0: case 0x00C1: case 0x00C2: case 0x00C3: case 0x00C4: case 0x00C5: case 0x00C6:
        case 0x00E0: case 0x00E1: case 0x00E2: case 0x00E3: case 0x00E4: case 0x00E5: case 0x00E6:
            return L'a';
        case 0x00C7: case 0x00E7:
            return L'c';
        case 0x00C8: case 0x00C9: case 0x00CA: case 0x00CB:
        case 0x00E8: case 0x00E9: case 0x00EA: case 0x00EB:
            return L'e';
        case 0x00CC: case 0x00CD: case 0x00CE: case 0x00CF:
        case 0x00EC: case 0x00ED: case 0x00EE: case 0x00EF:
            return L'i';
        case 0x00D0: case 0x00F0:
            return L'd';
        case 0x00D1: case 0x00F1:
            return L'n';
        case 0x00D2: case 0x00D3: case 0x00D4: case 0x00D5: case 0x00D6: case 0x00D8:
        case 0x00F2: case 0x00F3: case 0x00F4: case 0x00F5: case 0x00F6: case 0x00F8:
            return L'o';
        case 0x00D9: case 0x00DA: case 0x00DB: case 0x00DC:
        case 0x00F9: case 0x00FA: case 0x00FB: case 0x00FC:
            return L'u';
        case 0x00DD: case 0x00FD: case 0x00FF:
            return L'y';
        case 0x00DF:
            return L's';
        default:
            return (wchar_t)towlower(c);
    }
}

int path_depth_penalty(const wchar_t *path)
{
    int depth = 0;
    const wchar_t *p;
    if (path == NULL) return 0;
    for (p = path; *p; p++)
        if (*p == L'\\') depth++;
    if (depth <= 3) return 0;
    return (depth - 3) * 15;
}

int edit_distance(const wchar_t *a, int alen, const wchar_t *b, int blen, int max_dist)
{
    int d[64][64];
    int i, j;

    if (alen > 63) alen = 63;
    if (blen > 63) blen = 63;

    for (i = 0; i <= alen; i++) d[i][0] = i;
    for (j = 0; j <= blen; j++) d[0][j] = j;

    for (i = 1; i <= alen; i++) {
        int row_min = alen + blen; /* large sentinel */
        for (j = 1; j <= blen; j++) {
            int cost = (towlower(a[i - 1]) == towlower(b[j - 1])) ? 0 : 1;
            d[i][j] = d[i - 1][j] + 1;             /* deletion */
            if (d[i][j - 1] + 1 < d[i][j])
                d[i][j] = d[i][j - 1] + 1;          /* insertion */
            if (d[i - 1][j - 1] + cost < d[i][j])
                d[i][j] = d[i - 1][j - 1] + cost;   /* substitution */

            /* transposition (Damerau) */
            if (i > 1 && j > 1 &&
                towlower(a[i - 1]) == towlower(b[j - 2]) &&
                towlower(a[i - 2]) == towlower(b[j - 1])) {
                if (d[i - 2][j - 2] + cost < d[i][j])
                    d[i][j] = d[i - 2][j - 2] + cost;
            }

            if (d[i][j] < row_min) row_min = d[i][j];
        }
        /* Early exit: if the best in this row already exceeds max_dist,
           we can't improve (remaining rows only add cost). But this is
           just a heuristic — skip for correctness and keep it simple. */
    }

    return d[alen][blen] <= max_dist ? d[alen][blen] : max_dist + 1;
}

int search_score(const wchar_t *query, const wchar_t *name)
{
    int qlen = (int)wcslen(query);
    int nlen = (int)wcslen(name);
    if (qlen == 0 || nlen == 0) return 0;

    wchar_t qlower[260], nlower[260];
    int i;
    for (i = 0; i <= qlen && i < 259; i++)
        qlower[i] = fold_char(query[i]);
    for (i = 0; i <= nlen && i < 259; i++)
        nlower[i] = fold_char(name[i]);
    /* Explicitly terminate: the i<259 guard stops before copying the '\0' for a
     * name/query of exactly 259 chars, which would leave the buffer unterminated
     * for the wcsstr/wcsncmp below. */
    qlower[(qlen < 259) ? qlen : 259] = L'\0';
    nlower[(nlen < 259) ? nlen : 259] = L'\0';

    /* Exact full match */
    if (qlen == nlen && wcsncmp(qlower, nlower, qlen) == 0) {
        return SCORE_EXACT_FULL;
    }

    /* Exact prefix */
    if (wcsncmp(qlower, nlower, qlen) == 0) {
        int leftover = nlen - qlen;
        int bonus = 100 - (100 * leftover / nlen);
        if (bonus < 0) bonus = 0;
        if (bonus > 99) bonus = 99;
        return SCORE_EXACT_PREFIX + bonus;
    }

    /* Word boundary (with consecutive-initials bonus) */
    {
        int qi = 0;
        int boundary_matches = 0;
        int word_idx = 0;
        int expected_word = 0;
        int all_consecutive = 1;
        int ni;
        for (ni = 0; ni < nlen && qi < qlen; ni++) {
            int at_boundary = is_word_boundary(name, ni);
            if (at_boundary && ni > 0) word_idx++;

            if (at_boundary && fold_char(name[ni]) == qlower[qi]) {
                if (word_idx != expected_word) all_consecutive = 0;
                qi++;
                boundary_matches++;
                expected_word = word_idx + 1;
            }
        }
        if (qi == qlen) {
            int score = SCORE_WORD_BOUNDARY + boundary_matches * 10;
            if (all_consecutive && qlen >= 2)
                score += SCORE_INITIALS_BONUS;
            return score;
        }
    }

    /* Substring */
    {
        const wchar_t *pos = wcsstr(nlower, qlower);
        if (pos != NULL) {
            int offset = (int)(pos - nlower);
            int bonus = 100 - offset;
            if (bonus < 0) bonus = 0;
            /* A substring that begins on a word boundary ("code" in "VS Code")
             * is the more intentional match than a mid-word hit at a smaller
             * offset ("code" in "Xcode"), so give it a small boundary bonus.
             * Kept well under the word-boundary tier (800) so tiers don't invert. */
            if (is_word_boundary(name, offset))
                bonus += SCORE_SUBSTRING_BOUNDARY_BONUS;
            return SCORE_SUBSTRING + bonus;
        }
    }

    /* Subsequence (fzf-style quality score, computed in the same walk).
     * Reward consecutive runs and word-boundary landings; penalize total span
     * and a late first match. The result is clamped to a bounded band
     * [1, SCORE_SUBSEQUENCE+99] that stays below the metadata/substring tiers,
     * so a ranked subsequence never inverts a higher tier. */
    {
        int qi = 0, first = -1, last = -1, run = 0, bonus = 0;
        int ni;
        for (ni = 0; ni < nlen && qi < qlen; ni++) {
            if (nlower[ni] == qlower[qi]) {
                if (first < 0) first = ni;
                last = ni;
                run++;
                if (run >= 2)                   bonus += 5;   /* consecutive */
                if (is_word_boundary(name, ni)) bonus += 8;   /* boundary landing */
                qi++;
            } else {
                run = 0;
            }
        }
        if (qi == qlen) {
            int span = last - first;
            int s = SCORE_SUBSEQUENCE + bonus - (span - qlen) - first;
            if (s < 1) s = 1;
            if (s > SCORE_SUBSEQUENCE + 99) s = SCORE_SUBSEQUENCE + 99;
            return s;
        }
    }

    return 0;
}

static int search_score_metadata(const wchar_t *query, const wchar_t *company, const wchar_t *description)
{
    int qlen = (int)wcslen(query);
    int best = 0;
    const wchar_t *fields[2];
    int f;

    if (qlen == 0) return 0;

    fields[0] = company;
    fields[1] = description;

    wchar_t qlower[260];
    {
        int i;
        for (i = 0; i <= qlen && i < 259; i++)
            qlower[i] = fold_char(query[i]);
        qlower[(qlen < 259) ? qlen : 259] = L'\0';
    }

    for (f = 0; f < 2; f++) {
        int flen;
        wchar_t flower[512];
        const wchar_t *pos;
        int score;
        int i;

        if (fields[f] == NULL || fields[f][0] == L'\0') continue;

        flen = (int)wcslen(fields[f]);
        if (flen > 511) flen = 511;
        for (i = 0; i <= flen && i < 511; i++)
            flower[i] = fold_char(fields[f][i]);
        flower[(flen < 511) ? flen : 511] = L'\0';

        /* Prefix match */
        if (wcsncmp(qlower, flower, qlen) == 0) {
            if (SCORE_METADATA_PREFIX > best) best = SCORE_METADATA_PREFIX;
            continue;
        }

        /* Substring match */
        pos = wcsstr(flower, qlower);
        if (pos != NULL) {
            int offset = (int)(pos - flower);
            score = SCORE_METADATA_SUBSTR + (100 - offset);
            if (score < SCORE_METADATA_SUBSTR) score = SCORE_METADATA_SUBSTR;
            if (score > best) best = score;
        }
    }

    return best;
}

int search_score_full(const wchar_t *query, const IndexEntry *entry)
{
    int qlen = (int)wcslen(query);
    int nlen = (int)wcslen(entry->name);

    /* Best-of name vs metadata (Issue 4): a weak name subsequence must not
     * shadow a strong metadata signal (e.g. an exact-prefix company match).
     * Metadata tiers cap below the substring tier, so taking the max of the
     * two never inverts a higher name tier. */
    int name_score = search_score(query, entry->name);
    int meta_score = search_score_metadata(query, entry->company, entry->description);
    int best = name_score > meta_score ? name_score : meta_score;
    if (best > 0) return best;

    /* Typo matching (only if query length >= 3 and nothing matched above) */
    if (qlen >= 3) {
        wchar_t nlower[260];
        int i;
        int check_len;
        int dist;

        for (i = 0; i <= nlen && i < 259; i++)
            nlower[i] = towlower(entry->name[i]);

        /* Typo prefix: compare query against first min(qlen+2, nlen) chars of name */
        check_len = qlen + 2;
        if (check_len > nlen) check_len = nlen;

        dist = edit_distance(query, qlen, entry->name, check_len, 2);
        if (dist <= 1) return SCORE_TYPO_PREFIX;
        if (dist <= 2) return SCORE_TYPO_PREFIX - 15;

        /* Typo substring: check each word in name */
        {
            const wchar_t *name_ptr = entry->name;
            while (*name_ptr) {
                const wchar_t *word_start = name_ptr;
                int wlen;

                /* Skip separators */
                while (*name_ptr && *name_ptr != L' ' && *name_ptr != L'-' && *name_ptr != L'_')
                    name_ptr++;

                wlen = (int)(name_ptr - word_start);
                if (wlen > 0) {
                    dist = edit_distance(query, qlen, word_start, wlen, 1);
                    if (dist <= 1) return SCORE_TYPO_SUBSTRING;
                }

                /* Skip separator chars */
                while (*name_ptr == L' ' || *name_ptr == L'-' || *name_ptr == L'_')
                    name_ptr++;
            }
        }
    }

    return 0;
}

static int result_compare(const void *a, const void *b)
{
    const SearchResult *ra = (const SearchResult *)a;
    const SearchResult *rb = (const SearchResult *)b;

    /* Descending by score */
    if (rb->score != ra->score) return rb->score - ra->score;

    /* Tie-break: shorter name first */
    {
        int la = (int)wcslen(g_sort_entries[ra->index].name);
        int lb = (int)wcslen(g_sort_entries[rb->index].name);
        if (la != lb) return la - lb;
    }

    /* Tie-break: alphabetical */
    return _wcsicmp(g_sort_entries[ra->index].name, g_sort_entries[rb->index].name);
}

/* Parallel buffer to `all[]` in search_query: pin_strength > 0 means pinned. */
static double g_pin_strength[4096];

int search_query(const wchar_t *query,
                 const IndexEntry *entries, int entry_count,
                 const UsageData *usage,
                 const QueryMemory *query_memory,
                 const AliasData *aliases,
                 const BlockList *blocklist,
                 SearchResult *results)
{
    /* These large working buffers are `static`: search runs single-threaded on
     * the UI thread under the indexer read lock, the same invariant the
     * g_sort_entries / g_pin_strength globals already rely on. Keeping them off
     * the stack removes a ~150 KB per-call spike. */
    static SearchResult all[4096];
    int match_count = 0;
    int i, count;

    if (wcslen(query) == 0) return 0;

    /* Once-per-query alias lookup (case-folded query). */
    const Alias *active_alias = NULL;
    if (aliases != NULL) {
        wchar_t qlow[ALIAS_KEY_MAX];
        int qn = (int)wcslen(query);
        if (qn < ALIAS_KEY_MAX) {
            for (int k = 0; k < qn; k++) qlow[k] = (wchar_t)towlower(query[k]);
            qlow[qn] = L'\0';
            active_alias = alias_lookup(aliases, qlow);
        }
    }

    for (i = 0; i < entry_count && match_count < 4096; i++) {
        /* User-hidden entries never score into results. */
        if (blocklist != NULL && blocklist_contains(blocklist, entries[i].path))
            continue;

        int raw_score = search_score_full(query, &entries[i]);
        bool alias_hit = (active_alias != NULL &&
                          alias_matches_entry(active_alias, &entries[i]));

        /* Drop entries below threshold UNLESS an alias points at them — alias
         * matches are a strong intent signal and should surface even when the
         * fuzzy match against the entry name is weak. */
        if (raw_score < SCORE_MIN_THRESHOLD && !alias_hit) continue;
        if (match_count >= 4096) break;

        /* Source-provenance confidence. The Program Files catch-all indexes exes
         * that never declared themselves launchable, so an uncorroborated
         * speculative entry is second-class. Corroboration = a prior launch or an
         * alias hit (query-memory pins corroborate separately via the pin-step
         * resurrection path below). An uncorroborated speculative entry is hidden
         * unless the query is an intentional (word-boundary+) match, and demoted
         * by CONFIDENCE_SPECULATIVE when it does appear. Trust and recency are
         * orthogonal: this is independent of the frecency boost. */
        bool speculative  = (entries[i].source == ENTRY_SOURCE_SPECULATIVE);
        bool corroborated = alias_hit ||
                            (usage != NULL && usage_get_count(usage, entries[i].path) > 0);
        if (speculative && !corroborated && raw_score < SCORE_WORD_BOUNDARY)
            continue;   /* visibility gate */
        double confidence = (speculative && !corroborated) ? CONFIDENCE_SPECULATIVE : 1.0;

        int score = raw_score - path_depth_penalty(entries[i].path);

        /* For an ambiguous query the user almost always wants the app, so give
         * apps a small additive nudge. It breaks ties (an app and a same-named
         * file) toward the app without distorting strong matches — far smaller
         * than any tier gap, so it never reorders across tiers. Folded in before
         * the clamp so it can't resurrect an entry the depth penalty zeroed. */
        if (entries[i].type == INDEX_TYPE_APP) score += SCORE_TYPE_APP_BONUS;

        if (score < 0) score = 0;
        if (alias_hit) score += SCORE_ALIAS_BONUS;

        /* High-intent matches floor the cold multiplier to 1.0 so a brand-new
         * app surfaced by a strong match (exact, prefix, or word-boundary
         * initials like "vsc" -> Visual Studio Code) isn't buried for being
         * cold. Word-boundary is the floor: typing an app's acronym is one of
         * the strongest intent signals a launcher gets. */
        bool high_intent = (raw_score >= SCORE_WORD_BOUNDARY) || alias_hit;

        all[match_count].index = i;
        all[match_count].base_score = score;
        if (usage != NULL) {
            double boost = usage_get_boost(usage, entries[i].path);
            if (high_intent && boost < 1.0) boost = 1.0;
            all[match_count].score = (int)(score * boost * confidence);
        } else {
            all[match_count].score = (int)(score * confidence);
        }
        g_pin_strength[match_count] = 0.0;
        match_count++;
    }

    g_sort_entries = entries;
    qsort(all, match_count, sizeof(SearchResult), result_compare);
    /* After qsort, g_pin_strength[] is out of sync with all[] — clear it.
     * We then overlay pin info using a per-index lookup below. */
    for (i = 0; i < match_count; i++) g_pin_strength[i] = 0.0;

    /* ---- Pin step (absolute top placement) -------------------------- */
    if (query_memory != NULL) {
        QueryPin pins[MAX_QUERY_PINS];
        ULONGLONG now = (ULONGLONG)time(NULL);
        int n_pins = query_memory_lookup(query_memory, query, now, pins, MAX_QUERY_PINS);

        for (int p = 0; p < n_pins; p++) {
            /* Find this pin's path in all[] first. */
            int found = -1;
            for (int j = 0; j < match_count; j++) {
                if (_wcsicmp(entries[all[j].index].path, pins[p].path) == 0) {
                    found = j;
                    break;
                }
            }
            if (found >= 0) {
                g_pin_strength[found] = pins[p].strength;
                continue;
            }
            /* Not scored — resurrect if the path is in the index, unless the
             * user has blocked it (a stale pin must not bring it back). */
            if (blocklist != NULL && blocklist_contains(blocklist, pins[p].path))
                continue;
            for (int j = 0; j < entry_count; j++) {
                if (_wcsicmp(entries[j].path, pins[p].path) == 0) {
                    if (match_count < 4096) {
                        all[match_count].index = j;
                        all[match_count].base_score = 1;
                        all[match_count].score = 1;
                        g_pin_strength[match_count] = pins[p].strength;
                        match_count++;
                    }
                    break;
                }
            }
        }

        /* Stable partition: pinned first (ordered by strength desc, then score desc),
         * non-pinned after in their existing order. Simple O(n^2) selection-ish pass
         * is fine — match_count is small (pre-trim, a few dozen at most). */
        static SearchResult pinned_buf[4096];
        static double pinned_strengths[4096];
        int n_pinned = 0, n_rest = 0;
        static SearchResult rest_buf[4096];

        for (int j = 0; j < match_count; j++) {
            if (g_pin_strength[j] > 0.0) {
                pinned_buf[n_pinned] = all[j];
                pinned_strengths[n_pinned] = g_pin_strength[j];
                n_pinned++;
            } else {
                rest_buf[n_rest++] = all[j];
            }
        }

        /* Sort pinned by strength desc, then score desc (simple insertion sort — tiny N). */
        for (int a = 1; a < n_pinned; a++) {
            SearchResult sr = pinned_buf[a];
            double st = pinned_strengths[a];
            int b = a - 1;
            while (b >= 0 &&
                   (pinned_strengths[b] < st ||
                    (pinned_strengths[b] == st && pinned_buf[b].score < sr.score))) {
                pinned_buf[b + 1] = pinned_buf[b];
                pinned_strengths[b + 1] = pinned_strengths[b];
                b--;
            }
            pinned_buf[b + 1] = sr;
            pinned_strengths[b + 1] = st;
        }

        match_count = 0;
        for (int j = 0; j < n_pinned; j++) all[match_count++] = pinned_buf[j];
        for (int j = 0; j < n_rest;   j++) all[match_count++] = rest_buf[j];
    }

    count = match_count < MAX_RESULTS ? match_count : MAX_RESULTS;
    memcpy(results, all, count * sizeof(SearchResult));
    return count;
}
