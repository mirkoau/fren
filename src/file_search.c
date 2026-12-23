#include "file_search.h"
#include "fold.h"
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <wctype.h>

#define QUERY_BUF 512
#define MAX_TERMS 8
#define PATH_BUF 32768
#define NO_MATCH INT_MIN

typedef struct Term {
    const wchar_t *s;      /* folded, NUL-terminated inside Query.buf */
    int            len;
    bool           path;   /* contains a backslash: matched against the full path */
} Term;

typedef struct Query {
    wchar_t buf[QUERY_BUF];
    Term    t[MAX_TERMS];
    int     n;
    bool    has_path;
} Query;

static bool query_parse(Query *q, const wchar_t *text)
{
    memset(q, 0, sizeof(*q));
    if (!text) return false;
    while (*text == L' ' || *text == L'\t') text++;
    int len = (int)wcslen(text);
    while (len > 0 && (text[len - 1] == L' ' || text[len - 1] == L'\t')) len--;
    if (len < FILE_SEARCH_MIN_QUERY) return false;
    if (len > QUERY_BUF - 1) len = QUERY_BUF - 1;

    fold_chars(q->buf, text, len);
    q->buf[len] = L'\0';
    for (int i = 0; i < len; i++)
        if (q->buf[i] == L'/') q->buf[i] = L'\\';

    int i = 0;
    while (i < len && q->n < MAX_TERMS) {
        while (i < len && (q->buf[i] == L' ' || q->buf[i] == L'\t')) i++;
        if (i >= len) break;
        int start = i;
        bool path = false;
        while (i < len && q->buf[i] != L' ' && q->buf[i] != L'\t') {
            if (q->buf[i] == L'\\') path = true;
            i++;
        }
        Term *t = &q->t[q->n++];
        t->s = q->buf + start;
        t->len = i - start;
        t->path = path;
        if (path) q->has_path = true;
        if (i < len) q->buf[i++] = L'\0';
    }
    return q->n > 0;
}

static int name_term_score(const wchar_t *f, int n, uint16_t flags, const wchar_t *t, int m)
{
    if (m > n) return 0;
    if (m == n && wmemcmp(f, t, (size_t)m) == 0) return FILE_SCORE_EXACT;

    if (!(flags & FILE_REC_DIR)) {
        int dot = -1;
        for (int i = n - 1; i > 0; i--) {
            if (f[i] == L'.') { dot = i; break; }
        }
        if (dot == m && wmemcmp(f, t, (size_t)m) == 0) return FILE_SCORE_EXACT_NOEXT;
    }

    int best = 0;
    for (int i = 0; i + m <= n; i++) {
        if (f[i] != t[0] || wmemcmp(f + i, t, (size_t)m) != 0) continue;
        int s = (i == 0) ? FILE_SCORE_PREFIX
              : !iswalnum(f[i - 1]) ? FILE_SCORE_WORD_START
              : FILE_SCORE_SUBSTRING;
        if (s > best) best = s;
        if (best == FILE_SCORE_PREFIX) break;
    }
    return best;
}

/* Folded names of the folders at the top of a drive that hold Windows' own files. */
static bool is_system_folder(const wchar_t *f, int n)
{
    static const wchar_t *const names[] = {
        L"windows", L"windows.old", L"programdata", L"$recycle.bin", L"system volume information"
    };
    for (int i = 0; i < (int)(sizeof(names) / sizeof(names[0])); i++)
        if ((int)wcslen(names[i]) == n && wmemcmp(f, names[i], (size_t)n) == 0) return true;
    return false;
}

/* Returns the final score, or NO_MATCH. */
static int eval_rec(const FileStore *fs, uint32_t rec, const Query *q, wchar_t *pathbuf)
{
    const FileRec *r = &fs->recs[rec];
    if (r->flags & FILE_REC_DELETED) return NO_MATCH;

    const wchar_t *f = fs->folded + r->name_off;
    int min_score = 0x7FFFFFFF;
    int min_name = 0x7FFFFFFF;

    for (int i = 0; i < q->n; i++) {
        if (q->t[i].path) continue;
        int s = name_term_score(f, r->name_len, r->flags, q->t[i].s, q->t[i].len);
        if (s == 0) return NO_MATCH;
        if (s < min_name) min_name = s;
    }
    if (min_name < min_score) min_score = min_name;

    if (q->has_path) {
        /* Built lazily: only records whose name already satisfied every name term. */
        int plen = fs_full_path(fs, rec, pathbuf, PATH_BUF);
        if (plen < 0) return NO_MATCH;
        fold_chars(pathbuf, pathbuf, plen);
        for (int i = 0; i < q->n; i++) {
            if (!q->t[i].path) continue;
            const wchar_t *hit = wcsstr(pathbuf, q->t[i].s);
            if (!hit) return NO_MATCH;
            int s = (hit - pathbuf) + q->t[i].len == plen ? FILE_SCORE_PATH_ENDS : FILE_SCORE_PATH;
            if (s < min_score) min_score = s;
        }
    }

    int depth = 0;
    uint32_t root = rec, top = rec;   /* top: the ancestor (or rec) directly under the root */
    for (uint32_t p = r->parent; p != FS_NONE; p = fs->recs[p].parent) {
        depth++;
        top = root;
        root = p;
    }
    int pen = depth * FILE_SCORE_DEPTH_PENALTY;
    if (pen > FILE_SCORE_DEPTH_CAP) pen = FILE_SCORE_DEPTH_CAP;
    int score = min_score - pen;
    if ((r->flags & FILE_REC_DIR) && min_name == FILE_SCORE_EXACT) score += FILE_SCORE_DIR_BONUS;
    if (r->flags & (FILE_REC_HIDDEN | FILE_REC_SYSTEM)) score -= FILE_SCORE_HIDDEN_PENALTY;
    /* Only under a drive root: a folder the user chose to index is never demoted. */
    if (top != rec && fs->recs[root].name_len == 3 && fs_name(fs, root)[1] == L':' &&
        is_system_folder(fs_folded_name(fs, top), fs->recs[top].name_len))
        score = score * FILE_SCORE_SYSTEM_PCT / 100;
    return score;
}

static bool hit_better(const FileHit *a, const FileHit *b)
{
    return a->score > b->score || (a->score == b->score && a->rec < b->rec);
}

static void hits_insert(FileHit *hits, int *n, int keep, uint32_t rec, int score)
{
    FileHit h = { rec, score };
    if (*n == keep && !hit_better(&h, &hits[keep - 1])) return;
    int i = (*n < keep) ? (*n)++ : keep - 1;
    while (i > 0 && hit_better(&h, &hits[i - 1])) {
        hits[i] = hits[i - 1];
        i--;
    }
    hits[i] = h;
}

static void match_push(FileMatchList *m, uint32_t rec)
{
    if (m->overflow) return;
    if (m->n >= FILE_SEARCH_MATCH_CAP) {
        m->overflow = true;
        return;
    }
    if (m->n == m->cap) {
        uint32_t ncap = m->cap ? m->cap * 2 : 1024;
        uint32_t *ni = (uint32_t *)realloc(m->ids, (size_t)ncap * sizeof(uint32_t));
        if (!ni) { m->overflow = true; return; }
        m->ids = ni;
        m->cap = ncap;
    }
    m->ids[m->n++] = rec;
}

void file_match_list_free(FileMatchList *m)
{
    free(m->ids);
    memset(m, 0, sizeof(*m));
}

int file_search_adjust(const FileStore *fs, FileHit *hits, int n, int k,
                       FileScoreAdjustFn adjust, void *ctx)
{
    if (n > FILE_SEARCH_ADJUST_TOP) n = FILE_SEARCH_ADJUST_TOP;
    if (adjust) {
        for (int i = 0; i < n; i++) hits[i].score = adjust(ctx, fs, hits[i].rec, hits[i].score);
        for (int i = 1; i < n; i++) {
            FileHit h = hits[i];
            int j = i;
            while (j > 0 && hit_better(&h, &hits[j - 1])) { hits[j] = hits[j - 1]; j--; }
            hits[j] = h;
        }
    }
    return n < k ? n : k;
}

int file_search_merge(const FileHit *a, int na, const FileHit *b, int nb, FileHit *out, int k)
{
    int i = 0, j = 0, n = 0;
    while (n < k && (i < na || j < nb)) {
        if (j >= nb || (i < na && hit_better(&a[i], &b[j]))) out[n++] = a[i++];
        else out[n++] = b[j++];
    }
    return n;
}

int file_search_run(const FileStore *fs, const wchar_t *query, FileHit *out, int k,
                    const FileSearchOpts *opts)
{
    static const FileSearchOpts none = { 0 };
    if (!opts) opts = &none;
    if (k > FILE_SEARCH_MAX_K) k = FILE_SEARCH_MAX_K;
    if (k <= 0) return 0;
    if (opts->matches_out) {
        opts->matches_out->n = 0;
        opts->matches_out->overflow = false;
    }

    Query *q = (Query *)malloc(sizeof(Query));
    if (!q) return 0;
    if (!query_parse(q, query)) { free(q); return 0; }

    wchar_t *pathbuf = NULL;
    if (q->has_path) {
        pathbuf = (wchar_t *)malloc(PATH_BUF * sizeof(wchar_t));
        if (!pathbuf) { free(q); return 0; }
    }

    int keep = k;
    if (opts->adjust && keep < FILE_SEARCH_ADJUST_TOP) keep = FILE_SEARCH_ADJUST_TOP;
    FileHit hits[FILE_SEARCH_MAX_K];
    int n = 0;
    int result = 0;
    uint32_t counter = 0;

    const FileMatchList *cand = (opts->candidates && !opts->candidates->overflow) ? opts->candidates : NULL;
    uint32_t begin = 0, end = fs->count;
    if (!cand && (opts->begin || opts->end)) {
        begin = opts->begin;
        if (opts->end && opts->end < end) end = opts->end;
    }
    uint32_t total = cand ? cand->n : (end > begin ? end - begin : 0);

    for (uint32_t i = 0; i < total; i++) {
        if ((++counter % FILE_SEARCH_CHECK_INTERVAL) == 0 && opts->gen_ptr &&
            *opts->gen_ptr != opts->gen) {
            result = -1;
            goto done;
        }
        uint32_t rec = cand ? cand->ids[i] : begin + i;
        if (rec >= fs->count) continue;
        int s = eval_rec(fs, rec, q, pathbuf);
        if (s == NO_MATCH) continue;
        if (opts->matches_out) match_push(opts->matches_out, rec);
        hits_insert(hits, &n, keep, rec, s);
    }

    if (opts->adjust) n = file_search_adjust(fs, hits, n, k, opts->adjust, opts->adjust_ctx);
    else if (n > k) n = k;
    memcpy(out, hits, (size_t)n * sizeof(FileHit));
    result = n;

done:
    free(pathbuf);
    free(q);
    return result;
}

bool file_query_is_refinement(const wchar_t *prev, const wchar_t *next)
{
    if (!prev || !next) return false;
    size_t pl = wcslen(prev);
    while (pl > 0 && (prev[pl - 1] == L' ' || prev[pl - 1] == L'\t')) pl--;
    const wchar_t *ps = prev;
    while (*ps == L' ' || *ps == L'\t') { ps++; pl--; }
    if ((int)pl < FILE_SEARCH_MIN_QUERY) return false;
    size_t full_pl = wcslen(prev);
    if (wcsncmp(prev, next, full_pl) != 0) return false;
    for (const wchar_t *p = next + full_pl; *p; p++)
        if (*p == L'\\' || *p == L'/') return false;
    return true;
}
