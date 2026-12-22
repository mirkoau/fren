#include "content_search.h"
#include <stdlib.h>
#include <string.h>
#include "content_db.h"
#include "content_indexer.h"
#include "sqlite3.h"
#include "usage.h"

#define CANDIDATES 50
#define QUERY_CCH  256
#define IDLE_MS    2000    /* then the database is closed, so the indexer can replace it */

static struct {
    HWND hwnd;
    UINT msg;
    const UsageData *usage;
    HANDLE thread, wake;
    SRWLOCK lock;              /* the pending query */
    wchar_t query[QUERY_CCH];
    uint32_t gen;
    int limit, min_alnum;
    bool pending;
    volatile LONG latest, quit;
    ContentDb *db;             /* the search thread's own */
#ifdef FREN_TESTS
    HANDLE hold;
#endif
} s = { .lock = SRWLOCK_INIT };

typedef struct { ContentMeta meta; double score; wchar_t path[MAX_PATH]; } Candidate;

static bool outdated(LONG id) { return s.latest != id; }

static int on_progress(void *id) { return outdated((LONG)(INT_PTR)id); }

static int by_score(const void *a, const void *b)
{
    const Candidate *x = (const Candidate *)a, *y = (const Candidate *)b;
    if (x->score != y->score) return x->score > y->score ? -1 : 1;
    return x->meta.mtime == y->meta.mtime ? 0 : x->meta.mtime > y->meta.mtime ? -1 : 1;
}

/* The best documents by bm25 whose folder is available. -1 on a database error. */
static int candidates(const ContentQuery *q, Candidate *out)
{
    static const char SQL[] = "SELECT id,size,mtime,extractor,status,path,rank FROM fts JOIN docs ON docs.id=fts.rowid"
                              " WHERE fts MATCH ?1 ORDER BY rank";
    sqlite3_stmt *st = NULL;
    int n = 0, rc = sqlite3_prepare_v2(content_db_handle(s.db), SQL, -1, &st, NULL);
    if (rc == SQLITE_OK) sqlite3_bind_text(st, 1, q->fts, -1, SQLITE_STATIC);
    /* No LIMIT: documents on an unplugged drive mustn't use up the places. */
    while (rc == SQLITE_OK && n < CANDIDATES) {
        int step = sqlite3_step(st);
        if (step == SQLITE_DONE) break;
        if (step != SQLITE_ROW) { rc = step; break; }
        const wchar_t *path = (const wchar_t *)sqlite3_column_text16(st, 5);
        if (!path || wcslen(path) >= MAX_PATH || !content_indexer_path_available(path)) continue;
        Candidate *c = &out[n++];
        c->meta = (ContentMeta){ sqlite3_column_int64(st, 0), sqlite3_column_int64(st, 1), sqlite3_column_int64(st, 2),
                                 sqlite3_column_int(st, 3), sqlite3_column_int(st, 4) };
        wcscpy_s(c->path, MAX_PATH, path);
        c->score = -sqlite3_column_double(st, 6) * usage_get_boost(s.usage, path);   /* bm25: lower is better */
    }
    sqlite3_finalize(st);
    return rc == SQLITE_OK || rc == SQLITE_INTERRUPT ? n : -1;
}

static bool load_doc(const Candidate *c, const ContentQuery *q, ContentDoc *d)
{
    static ContentMatch found[CONTENT_MATCH_MAX];
    if (!content_db_get_text(s.db, c->meta.id, &d->doc)) return false;
    int n = content_find_matches(content_db_handle(s.db), q, d->doc.text, d->doc.len, found, &d->capped);
    if (n > 0) d->matches = (ContentMatch *)malloc((size_t)n * sizeof(*found));
    if (!d->matches) { content_doc_free(d); return false; }
    memcpy(d->matches, found, (size_t)n * sizeof(*found));
    d->match_count = n;
    d->current = content_best_match(found, n);
    d->format = doc_format_for_path(c->path);
    wcscpy_s(d->path, MAX_PATH, c->path);
    const wchar_t *slash = wcsrchr(c->path, L'\\');
    wcsncpy_s(d->name, ARRAYSIZE(d->name), slash ? slash + 1 : c->path, _TRUNCATE);
    return true;
}

static void close_db(void)
{
    content_db_close(s.db);
    s.db = NULL;
}

static bool open_db(void)
{
    wchar_t path[MAX_PATH];
    if (!s.db && content_indexer_db_path(path, MAX_PATH)) s.db = content_db_open(path, false);
    return s.db != NULL;
}

static void run_query(const wchar_t *text, int limit, int min_alnum, LONG id, ContentResultSet *set)
{
    static ContentQuery q;
    static Candidate found[CANDIDATES];
    if (!content_query_parse(text, min_alnum, &q) || !open_db()) return;
    sqlite3_progress_handler(content_db_handle(s.db), 1000, on_progress, (void *)(INT_PTR)id);
    int n = candidates(&q, found);
    if (n < 0) {   /* a file that was replaced or damaged: once more with a new connection */
        close_db();
        if (open_db()) n = candidates(&q, found);
        if (n < 0) { close_db(); set->failed = true; return; }
    }
    sqlite3_progress_handler(content_db_handle(s.db), 0, NULL, NULL);
    qsort(found, (size_t)n, sizeof(*found), by_score);
    for (int i = 0; i < n && set->count < limit && !outdated(id); i++) {
        if (GetFileAttributesW(found[i].path) == INVALID_FILE_ATTRIBUTES) {
            DWORD e = GetLastError();
            if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) content_indexer_queue_check(found[i].path);
            continue;
        }
        if (load_doc(&found[i], &q, &set->docs[set->count])) set->count++;
    }
}

static DWORD WINAPI search_proc(LPVOID unused)
{
    (void)unused;
    for (;;) {
        if (WaitForSingleObject(s.wake, s.db ? IDLE_MS : INFINITE) == WAIT_TIMEOUT) { close_db(); continue; }
        if (s.quit) break;
        wchar_t query[QUERY_CCH];
        AcquireSRWLockExclusive(&s.lock);
        bool have = s.pending;
        uint32_t gen = s.gen;
        int limit = s.limit, min_alnum = s.min_alnum;
        LONG id = s.latest;
        wcscpy_s(query, QUERY_CCH, s.query);
        s.pending = false;
        ReleaseSRWLockExclusive(&s.lock);
        ContentResultSet *set = have ? (ContentResultSet *)calloc(1, sizeof(*set)) : NULL;
        if (!set) continue;
#ifdef FREN_TESTS
        if (s.hold) WaitForSingleObject(s.hold, 5000);
#endif
        set->gen = gen;
        run_query(query, limit, min_alnum, id, set);
        if (outdated(id) || !PostMessageW(s.hwnd, s.msg, gen, (LPARAM)set)) content_result_free(set);
    }
    close_db();
    return 0;
}

void content_search_start(HWND hwnd, UINT msg, const UsageData *usage)
{
    if (s.thread) return;
    s.hwnd = hwnd;
    s.msg = msg;
    s.usage = usage;
    s.quit = 0;
    s.pending = false;
    if (!s.wake) s.wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (s.wake) s.thread = CreateThread(NULL, 0, search_proc, NULL, 0, NULL);
}

void content_search_stop(void)
{
    if (!s.thread) return;
    InterlockedExchange(&s.quit, 1);
    InterlockedIncrement(&s.latest);
    SetEvent(s.wake);
    WaitForSingleObject(s.thread, INFINITE);
    CloseHandle(s.thread);
    s.thread = NULL;
}

void content_search_submit(const wchar_t *rest, uint32_t gen, int limit, int min_alnum)
{
    if (!s.thread) return;
    AcquireSRWLockExclusive(&s.lock);
    wcsncpy_s(s.query, QUERY_CCH, rest, _TRUNCATE);
    s.gen = gen;
    s.limit = limit < MAX_RESULTS ? limit : MAX_RESULTS;
    s.min_alnum = min_alnum;
    s.pending = true;
    InterlockedIncrement(&s.latest);
    ReleaseSRWLockExclusive(&s.lock);
    SetEvent(s.wake);
}

#ifdef FREN_TESTS
void content_search_hold(HANDLE until) { s.hold = until; }
#endif
