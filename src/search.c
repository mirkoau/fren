#include "search.h"
#include "usage.h"
#include "query_memory.h"
#include "aliases.h"
#include "blocklist.h"
#include "path_hash.h"
#include <wchar.h>
#include <wctype.h>
#include <string.h>
#include <stdlib.h>
#include <stdbool.h>
#include <stdint.h>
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

    int prev_min = 0;   /* min of row i-1 (row 0's minimum is 0) */
    for (i = 1; i <= alen; i++) {
        int row_min = alen + blen; /* large sentinel */
        for (j = 1; j <= blen; j++) {
            int cost = (fold_char(a[i - 1]) == fold_char(b[j - 1])) ? 0 : 1;
            d[i][j] = d[i - 1][j] + 1;             /* deletion */
            if (d[i][j - 1] + 1 < d[i][j])
                d[i][j] = d[i][j - 1] + 1;          /* insertion */
            if (d[i - 1][j - 1] + cost < d[i][j])
                d[i][j] = d[i - 1][j - 1] + cost;   /* substitution */

            /* transposition (Damerau) */
            if (i > 1 && j > 1 &&
                fold_char(a[i - 1]) == fold_char(b[j - 2]) &&
                fold_char(a[i - 2]) == fold_char(b[j - 1])) {
                if (d[i - 2][j - 2] + cost < d[i][j])
                    d[i][j] = d[i - 2][j - 2] + cost;
            }

            if (d[i][j] < row_min) row_min = d[i][j];
        }
        /* Early exit: every later cell derives from rows i or i-1 (the
           transposition term reaches back two rows), so once both rows'
           minima exceed max_dist the result can't come back under it. */
        if (row_min > max_dist && prev_min > max_dist) return max_dist + 1;
        prev_min = row_min;
    }

    return d[alen][blen] <= max_dist ? d[alen][blen] : max_dist + 1;
}

/* ------------------------------------------------------------------ */
/*  Precomputed keys                                                  */
/* ------------------------------------------------------------------ */

#define QUERY_KEY_MAX 260

typedef struct {
    wchar_t text[QUERY_KEY_MAX];   /* fold_char applied */
    int     len;                   /* clamped to QUERY_KEY_MAX - 1 */
} QueryKey;

static void query_key_build(const wchar_t *query, QueryKey *q)
{
    int len = (int)wcslen(query);
    if (len > QUERY_KEY_MAX - 1) len = QUERY_KEY_MAX - 1;
    for (int i = 0; i < len; i++) q->text[i] = fold_char(query[i]);
    q->text[len] = L'\0';
    q->len = len;
}

static int fold_into(wchar_t *dst, int cap, const wchar_t *src)
{
    int n = 0;
    if (src) {
        while (src[n] && n < cap - 1) { dst[n] = fold_char(src[n]); n++; }
    }
    dst[n] = L'\0';
    return n;
}

static void key_build_from_strings(const wchar_t *name, const wchar_t *company,
                                   const wchar_t *description, SearchKey *out)
{
    memset(out, 0, sizeof(*out));
    out->name_len        = (uint16_t)fold_into(out->name, 260, name);
    out->company_len     = (uint16_t)fold_into(out->company, 128, company);
    out->description_len = (uint16_t)fold_into(out->description, 256, description);

    /* Word starts: exactly the positions is_word_boundary() accepts on the
     * original-case name. The bitmap answers "is pos a boundary" for every
     * position; word_start/initials keep the first SEARCH_KEY_MAX_WORDS. */
    for (int i = 0; i < out->name_len; i++) {
        if (!is_word_boundary(name, i)) continue;
        out->boundary_bits[i >> 6] |= 1ull << (i & 63);
        if (out->word_count < SEARCH_KEY_MAX_WORDS) {
            out->word_start[out->word_count] = (uint16_t)i;
            out->initials[out->word_count] = out->name[i];
            out->word_count++;
        }
    }
    out->initials[out->word_count] = L'\0';

    for (int i = 0; i < out->name_len; i++)
        out->char_mask |= 1ull << (out->name[i] & 63);
}

void search_key_build(const IndexEntry *e, SearchKey *out)
{
    key_build_from_strings(e->name, e->company, e->description, out);
}

static inline bool key_boundary(const SearchKey *k, int pos)
{
    return (k->boundary_bits[pos >> 6] >> (pos & 63)) & 1;
}

/* ------------------------------------------------------------------ */
/*  Scoring (key-based)                                               */
/* ------------------------------------------------------------------ */

static int score_name_key(const QueryKey *q, const SearchKey *k)
{
    int qlen = q->len;
    int nlen = k->name_len;
    if (qlen == 0 || nlen == 0) return 0;

    /* Exact full match */
    if (qlen == nlen && wcsncmp(q->text, k->name, qlen) == 0)
        return SCORE_EXACT_FULL;

    /* Exact prefix */
    if (wcsncmp(q->text, k->name, qlen) == 0) {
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
        for (int ni = 0; ni < nlen && qi < qlen; ni++) {
            bool at_boundary = key_boundary(k, ni);
            if (at_boundary && ni > 0) word_idx++;

            if (at_boundary && k->name[ni] == q->text[qi]) {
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
        const wchar_t *pos = wcsstr(k->name, q->text);
        if (pos != NULL) {
            int offset = (int)(pos - k->name);
            int bonus = 100 - offset;
            if (bonus < 0) bonus = 0;
            /* A substring that begins on a word boundary ("code" in "VS Code")
             * is the more intentional match than a mid-word hit at a smaller
             * offset ("code" in "Xcode"), so give it a small boundary bonus.
             * Kept well under the word-boundary tier (800) so tiers don't invert. */
            if (key_boundary(k, offset))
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
        for (int ni = 0; ni < nlen && qi < qlen; ni++) {
            if (k->name[ni] == q->text[qi]) {
                if (first < 0) first = ni;
                last = ni;
                run++;
                if (run >= 2)              bonus += 5;   /* consecutive */
                if (key_boundary(k, ni))   bonus += 8;   /* boundary landing */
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

static int score_metadata_key(const QueryKey *q, const SearchKey *k)
{
    int qlen = q->len;
    int best = 0;
    if (qlen == 0) return 0;

    const wchar_t *fields[2] = { k->company, k->description };
    for (int f = 0; f < 2; f++) {
        const wchar_t *flower = fields[f];
        if (flower[0] == L'\0') continue;

        /* Prefix match */
        if (wcsncmp(q->text, flower, qlen) == 0) {
            if (SCORE_METADATA_PREFIX > best) best = SCORE_METADATA_PREFIX;
            continue;
        }

        /* Substring match */
        const wchar_t *pos = wcsstr(flower, q->text);
        if (pos != NULL) {
            int offset = (int)(pos - flower);
            int score = SCORE_METADATA_SUBSTR + (100 - offset);
            if (score < SCORE_METADATA_SUBSTR) score = SCORE_METADATA_SUBSTR;
            if (score > best) best = score;
        }
    }
    return best;
}

static int score_full_key(const QueryKey *q, const SearchKey *k)
{
    int qlen = q->len;
    int nlen = k->name_len;

    /* Best-of name vs metadata (Issue 4): a weak name subsequence must not
     * shadow a strong metadata signal (e.g. an exact-prefix company match).
     * Metadata tiers cap below the substring tier, so taking the max of the
     * two never inverts a higher name tier. */
    int name_score = score_name_key(q, k);
    int meta_score = score_metadata_key(q, k);
    int best = name_score > meta_score ? name_score : meta_score;
    if (best > 0) return best;

    /* Typo matching (only if query length >= 3 and nothing matched above) */
    if (qlen >= 3) {
        /* Cheap prefilter: a query char absent from the name needs at least one
         * edit to fix, so more than 2*max_dist (max_dist = 2) missing chars
         * can't be within reach. The mask is a 64-bit bloom, so a false
         * "present" only skips less. */
        int missing = 0;
        for (int i = 0; i < qlen; i++)
            if (!((k->char_mask >> (q->text[i] & 63)) & 1)) missing++;
        if (missing > 4) return 0;

        /* Typo prefix: compare query against first min(qlen+2, nlen) chars of name */
        int check_len = qlen + 2;
        if (check_len > nlen) check_len = nlen;

        int dist = 3;
        if (abs(check_len - qlen) <= 2)   /* length gate: can't be within 2 edits otherwise */
            dist = edit_distance(q->text, qlen, k->name, check_len, 2);
        if (dist <= 1) return SCORE_TYPO_PREFIX;
        if (dist <= 2) return SCORE_TYPO_PREFIX - 15;

        /* Typo substring: check each word in name */
        const wchar_t *name_ptr = k->name;
        while (*name_ptr) {
            const wchar_t *word_start = name_ptr;

            /* Skip separators */
            while (*name_ptr && *name_ptr != L' ' && *name_ptr != L'-' && *name_ptr != L'_')
                name_ptr++;

            int wlen = (int)(name_ptr - word_start);
            if (wlen > 0 && abs(wlen - qlen) <= 1) {
                dist = edit_distance(q->text, qlen, word_start, wlen, 1);
                if (dist <= 1) return SCORE_TYPO_SUBSTRING;
            }

            /* Skip separator chars */
            while (*name_ptr == L' ' || *name_ptr == L'-' || *name_ptr == L'_')
                name_ptr++;
        }
    }

    return 0;
}

/* Public wrappers (tests, window.c): build throwaway keys. */
int search_score(const wchar_t *query, const wchar_t *name)
{
    QueryKey q;
    SearchKey k;
    query_key_build(query, &q);
    key_build_from_strings(name, NULL, NULL, &k);
    return score_name_key(&q, &k);
}

int search_score_full(const wchar_t *query, const IndexEntry *entry)
{
    QueryKey q;
    SearchKey k;
    query_key_build(query, &q);
    search_key_build(entry, &k);
    return score_full_key(&q, &k);
}

/* True if `a` ranks ahead of `b`: score desc, then shorter name, then
 * alphabetical. */
static bool result_better(const SearchResult *a, const SearchResult *b,
                          const IndexEntry *entries, const SearchKey *keys)
{
    if (a->score != b->score) return a->score > b->score;
    int la = keys[a->index].name_len, lb = keys[b->index].name_len;
    if (la != lb) return la < lb;
    return _wcsicmp(entries[a->index].name, entries[b->index].name) < 0;
}

/* Bounded sorted insert: keeps the best `k` results seen so far in `top`. */
static void topk_insert(SearchResult *top, int *n, int k, const SearchResult *r,
                        const IndexEntry *entries, const SearchKey *keys)
{
    int pos = *n;
    if (*n == k) {
        if (!result_better(r, &top[k - 1], entries, keys)) return;
        pos = k - 1;
    } else {
        (*n)++;
    }
    while (pos > 0 && result_better(r, &top[pos - 1], entries, keys)) {
        top[pos] = top[pos - 1];
        pos--;
    }
    top[pos] = *r;
}

/* ------------------------------------------------------------------ */
/*  Path map: case-insensitive path -> entry index                    */
/* ------------------------------------------------------------------ */

void pathmap_build(const IndexEntry *entries, int count, int *slots, int *size_out)
{
    int size = 16;
    while (size < count * 2) size <<= 1;
    memset(slots, 0, sizeof(int) * (size_t)size);
    for (int i = 0; i < count; i++) {
        unsigned p = path_hash_i(entries[i].path) & (unsigned)(size - 1);
        bool dup = false;
        while (slots[p]) {
            if (_wcsicmp(entries[slots[p] - 1].path, entries[i].path) == 0) { dup = true; break; }
            p = (p + 1) & (unsigned)(size - 1);
        }
        if (!dup) slots[p] = i + 1;   /* first entry with a given path wins */
    }
    *size_out = size;
}

static int pathmap_find(const IndexEntry *entries, int count,
                        const int *slots, int size, const wchar_t *path)
{
    if (slots == NULL || size <= 0) {   /* no map (tests): linear fallback */
        for (int j = 0; j < count; j++)
            if (_wcsicmp(entries[j].path, path) == 0) return j;
        return -1;
    }
    unsigned p = path_hash_i(path) & (unsigned)(size - 1);
    while (slots[p]) {
        if (_wcsicmp(entries[slots[p] - 1].path, path) == 0) return slots[p] - 1;
        p = (p + 1) & (unsigned)(size - 1);
    }
    return -1;
}

/* Once-per-query alias lookup against the case-folded query, or NULL. */
static const Alias *query_alias(const AliasData *aliases, const wchar_t *query)
{
    if (aliases == NULL) return NULL;
    int qn = (int)wcslen(query);
    if (qn >= ALIAS_KEY_MAX) return NULL;
    wchar_t qlow[ALIAS_KEY_MAX];
    for (int k = 0; k < qn; k++) qlow[k] = (wchar_t)towlower(query[k]);
    qlow[qn] = L'\0';
    return alias_lookup(aliases, qlow);
}

/* Rank one entry into out->base_score/score. Returns false when the entry
 * doesn't qualify as a candidate at all. */
static bool score_entry(const QueryKey *q, const IndexEntry *e, const SearchKey *key,
                        const UsageData *usage, const Alias *active_alias,
                        SearchResult *out)
{
    int raw_score = score_full_key(q, key);
    bool alias_hit = (active_alias != NULL && alias_matches_entry(active_alias, e));

    /* Drop entries below threshold UNLESS an alias points at them — alias
     * matches are a strong intent signal and should surface even when the
     * fuzzy match against the entry name is weak. */
    if (raw_score < SCORE_MIN_THRESHOLD && !alias_hit) return false;

    /* Source-provenance confidence. The Program Files catch-all indexes exes
     * that never declared themselves launchable, so an uncorroborated
     * speculative entry is second-class. Corroboration = a prior launch or an
     * alias hit (query-memory pins corroborate separately via the pin-step
     * resurrection path in collect_pins). An uncorroborated speculative entry
     * is hidden unless the query is an intentional (word-boundary+) match, and
     * demoted by CONFIDENCE_SPECULATIVE when it does appear. Trust and recency
     * are orthogonal: this is independent of the frecency boost. */
    bool speculative  = (e->source == ENTRY_SOURCE_SPECULATIVE);
    /* Only speculative entries consult corroboration, so skip the usage
     * lookup (lock + binary search) for everything else. */
    bool corroborated = speculative &&
                        (alias_hit || (usage != NULL && usage_get_count(usage, e->path) > 0));
    if (speculative && !corroborated && raw_score < SCORE_WORD_BOUNDARY)
        return false;   /* visibility gate */
    double confidence = (speculative && !corroborated) ? CONFIDENCE_SPECULATIVE : 1.0;

    int score = raw_score - path_depth_penalty(e->path);

    /* For an ambiguous query the user almost always wants the app, so give
     * apps a small additive nudge. It breaks ties (an app and a same-named
     * file) toward the app without distorting strong matches — far smaller
     * than any tier gap, so it never reorders across tiers. Folded in before
     * the clamp so it can't resurrect an entry the depth penalty zeroed. */
    if (e->type == INDEX_TYPE_APP) score += SCORE_TYPE_APP_BONUS;

    if (score < 0) score = 0;
    if (alias_hit) score += SCORE_ALIAS_BONUS;

    /* High-intent matches floor the cold multiplier to 1.0 so a brand-new
     * app surfaced by a strong match (exact, prefix, or word-boundary
     * initials like "vsc" -> Visual Studio Code) isn't buried for being
     * cold. Word-boundary is the floor: typing an app's acronym is one of
     * the strongest intent signals a launcher gets. */
    bool high_intent = (raw_score >= SCORE_WORD_BOUNDARY) || alias_hit;

    out->base_score = score;
    if (usage != NULL) {
        double boost = usage_get_boost(usage, e->path);
        if (high_intent && boost < 1.0) boost = 1.0;
        out->score = (int)(score * boost * confidence);
    } else {
        out->score = (int)(score * confidence);
    }
    return true;
}

/* A query-memory pin resolved against the index before the scan. */
typedef struct {
    int          index;      /* entry index */
    double       strength;
    bool         scored;     /* the scan produced a real SearchResult for it */
    SearchResult sr;
} PinSlot;

/* Resolve each pin for `query` to an entry index up front (via the path map),
 * dropping stale or user-blocked ones, so the scan can route a pinned entry
 * straight to the pin list instead of the top-K. */
static int resolve_pins(const wchar_t *query,
                        const IndexEntry *entries, int entry_count,
                        const int *path_slots, int path_size,
                        const QueryMemory *query_memory,
                        const BlockList *blocklist,
                        PinSlot *slots)
{
    if (query_memory == NULL) return 0;

    QueryPin pins[MAX_QUERY_PINS];
    ULONGLONG now = (ULONGLONG)time(NULL);
    int n_pins = query_memory_lookup(query_memory, query, now, pins, MAX_QUERY_PINS);

    int n = 0;
    for (int p = 0; p < n_pins; p++) {
        int idx = pathmap_find(entries, entry_count, path_slots, path_size, pins[p].path);
        if (idx < 0) continue;
        /* A stale pin must not bring back an entry the user blocked. */
        if (blocklist != NULL && blocklist_contains(blocklist, entries[idx].path)) continue;
        bool dup = false;
        for (int s = 0; s < n; s++) if (slots[s].index == idx) { dup = true; break; }
        if (dup) continue;
        slots[n].index = idx;
        slots[n].strength = pins[p].strength;
        slots[n].scored = false;
        n++;
    }
    return n;
}

int search_query(const wchar_t *query,
                 const IndexEntry *entries, const SearchKey *keys,
                 const int *path_slots, int path_size, int entry_count,
                 const UsageData *usage,
                 const QueryMemory *query_memory,
                 const AliasData *aliases,
                 const BlockList *blocklist,
                 SearchResult *results)
{
    if (wcslen(query) == 0) return 0;

    const Alias *active_alias = query_alias(aliases, query);
    QueryKey qkey;
    query_key_build(query, &qkey);

    PinSlot pins[MAX_QUERY_PINS];
    int n_pins = resolve_pins(query, entries, entry_count, path_slots, path_size,
                              query_memory, blocklist, pins);

    enum { TOPK = MAX_RESULTS + MAX_QUERY_PINS };
    SearchResult top[TOPK];
    int n_top = 0;

    for (int i = 0; i < entry_count; i++) {
        SearchResult r;
        if (!score_entry(&qkey, &entries[i], &keys[i], usage, active_alias, &r))
            continue;
        /* User-hidden entries never make the results. Checked after scoring so
         * only actual matches pay for the (O(1)) blocklist lookup. */
        if (blocklist != NULL && blocklist_contains(blocklist, entries[i].path))
            continue;
        r.index = i;

        bool pinned = false;
        for (int s = 0; s < n_pins; s++) {
            if (pins[s].index == i) {
                pins[s].sr = r;
                pins[s].scored = true;
                pinned = true;
                break;
            }
        }
        if (!pinned) topk_insert(top, &n_top, TOPK, &r, entries, keys);
    }

    /* A pin whose entry didn't score is resurrected with score 1. */
    for (int s = 0; s < n_pins; s++) {
        if (pins[s].scored) continue;
        pins[s].sr.index = pins[s].index;
        pins[s].sr.base_score = 1;
        pins[s].sr.score = 1;
    }

    /* Insertion sort, N <= MAX_QUERY_PINS: strength desc, then score desc. */
    for (int a = 1; a < n_pins; a++) {
        PinSlot cur = pins[a];
        int b = a - 1;
        while (b >= 0 &&
               (pins[b].strength < cur.strength ||
                (pins[b].strength == cur.strength && pins[b].sr.score < cur.sr.score))) {
            pins[b + 1] = pins[b];
            b--;
        }
        pins[b + 1] = cur;
    }

    /* Pinned first, then the ranked rest in order. */
    int count = 0;
    for (int j = 0; j < n_pins && count < MAX_RESULTS; j++)
        results[count++] = pins[j].sr;
    for (int j = 0; j < n_top && count < MAX_RESULTS; j++)
        results[count++] = top[j];
    return count;
}
