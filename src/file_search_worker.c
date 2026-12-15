#include "file_search_worker.h"
#include "file_indexer.h"
#include "everything_ipc.h"
#include "svc_client.h"
#include "file_search.h"
#include "usage.h"
#include "search.h"
#include <stdlib.h>
#include <string.h>

#define MAX_FILE_QUERY   256
#define POOL_MAX         8
#define CHUNK_K          FILE_SEARCH_ADJUST_TOP
#define PARALLEL_MIN_DEFAULT 100000   /* records; below this a single scan beats the dispatch */
#define HIDDEN_SCORE     (-1000000)

volatile LONG g_file_query_gen = 0;

typedef struct ScanTask {
    HANDLE         go, done;
    const FileStore *fs;
    const wchar_t *query;
    uint32_t       begin, end;
    LONG           gen;
    FileHit        hits[CHUNK_K];
    int            n;               /* -1 = aborted */
    FileMatchList  matches;
} ScanTask;

static struct {
    HWND            hwnd;
    UINT            msg;
    const UsageData *usage;
    HANDLE          thread, wake;
    CRITICAL_SECTION cs;
    bool            started;
    wchar_t         pending_q[MAX_FILE_QUERY];
    uint32_t        pending_gen;
    LONG            pending_internal;
    bool            has_pending;
    volatile LONG   quit;
    volatile LONG   include_hidden;
    int             pool_n;
    HANDLE          pool_threads[POOL_MAX];
    ScanTask        tasks[POOL_MAX];
    /* previous full/refined scan, kept for incremental refinement */
    wchar_t         prev_q[MAX_FILE_QUERY];
    FileMatchList   prev;
    uint32_t        prev_epoch, prev_gen;
    bool            prev_valid;
} w;

static volatile LONG g_parallel_min = PARALLEL_MIN_DEFAULT;

static DWORD WINAPI pool_proc(LPVOID p)
{
    ScanTask *t = (ScanTask *)p;
    for (;;) {
        WaitForSingleObject(t->go, INFINITE);
        if (w.quit) return 0;
        FileSearchOpts o = { .gen_ptr = &g_file_query_gen, .gen = t->gen,
                             .begin = t->begin, .end = t->end, .matches_out = &t->matches };
        t->n = file_search_run(t->fs, t->query, t->hits, CHUNK_K, &o);
        SetEvent(t->done);
    }
}

typedef struct AdjustCtx {
    const UsageData *usage;
    bool include_hidden;
} AdjustCtx;

static int adjust_score(void *vctx, const FileStore *fs, uint32_t rec, int score)
{
    AdjustCtx *c = (AdjustCtx *)vctx;
    if (!c->include_hidden && (fs->recs[rec].flags & (FILE_REC_HIDDEN | FILE_REC_SYSTEM)))
        return HIDDEN_SCORE;
    if (c->usage && score > 0) {
        wchar_t path[MAX_PATH];
        if (fs_full_path(fs, rec, path, MAX_PATH) > 0) {
            double b = usage_get_boost(c->usage, path);
            if (b > 1.0) score = (int)(score * b);   /* cold (< 1) stays neutral among files */
        }
    }
    return score;
}

static void prev_set(const wchar_t *q, FileMatchList *list, uint32_t epoch, uint32_t gen)
{
    file_match_list_free(&w.prev);
    w.prev = *list;
    memset(list, 0, sizeof(*list));
    wcsncpy(w.prev_q, q, MAX_FILE_QUERY - 1);
    w.prev_q[MAX_FILE_QUERY - 1] = L'\0';
    w.prev_epoch = epoch;
    w.prev_gen = gen;
    w.prev_valid = true;
}

static void list_append(FileMatchList *dst, const FileMatchList *src)
{
    if (dst->overflow) return;
    if (src->overflow || dst->n + src->n > FILE_SEARCH_MATCH_CAP) { dst->overflow = true; return; }
    if (dst->n + src->n > dst->cap) {
        uint32_t ncap = dst->n + src->n;
        uint32_t *ni = (uint32_t *)realloc(dst->ids, (size_t)ncap * sizeof(uint32_t));
        if (!ni) { dst->overflow = true; return; }
        dst->ids = ni;
        dst->cap = ncap;
    }
    if (src->n) memcpy(dst->ids + dst->n, src->ids, (size_t)src->n * sizeof(uint32_t));
    dst->n += src->n;
}

/* Returns best-first hits (<= CHUNK_K) in out, or -1 if aborted; *list gets the match ids. */
static int scan(const FileStore *fs, const wchar_t *q, LONG internal, uint32_t epoch,
                FileHit *out, FileMatchList *list)
{
    bool refine = w.prev_valid && !w.prev.overflow && w.prev_epoch == epoch &&
                  w.prev_gen == fs->generation && file_query_is_refinement(w.prev_q, q);
    FileSearchOpts o = { .gen_ptr = &g_file_query_gen, .gen = internal, .matches_out = list };

    if (refine) {
        o.candidates = &w.prev;
        return file_search_run(fs, q, out, CHUNK_K, &o);
    }
    if (fs->count < (uint32_t)g_parallel_min || w.pool_n < 2)
        return file_search_run(fs, q, out, CHUNK_K, &o);

    int n = w.pool_n;
    HANDLE done[POOL_MAX];
    for (int i = 0; i < n; i++) {
        ScanTask *t = &w.tasks[i];
        t->fs = fs;
        t->query = q;
        t->gen = internal;
        t->begin = (uint32_t)((uint64_t)fs->count * i / n);
        t->end = (uint32_t)((uint64_t)fs->count * (i + 1) / n);
        t->n = 0;
        done[i] = t->done;
        SetEvent(t->go);
    }
    WaitForMultipleObjects((DWORD)n, done, TRUE, INFINITE);

    FileHit bufa[CHUNK_K], bufb[CHUNK_K];
    FileHit *acc = bufa, *tmp = bufb;
    int na = 0;
    int result = 0;
    for (int i = 0; i < n; i++) {
        ScanTask *t = &w.tasks[i];
        if (t->n < 0) result = -1;
        else if (result >= 0) {
            int nn = file_search_merge(acc, na, t->hits, t->n, tmp, CHUNK_K);
            FileHit *sw = acc; acc = tmp; tmp = sw;
            na = nn;
        }
        list_append(list, &t->matches);   /* chunk order == scan order */
        file_match_list_free(&t->matches);
    }
    if (result < 0) return -1;
    memcpy(out, acc, (size_t)na * sizeof(FileHit));
    return na;
}

/* Result rows for scored hits (best first); hidden-penalty sentinels are dropped. */
static FileResultSet *make_set(const FileStore *fs, const FileHit *hits, int n)
{
    FileResultSet *set = (FileResultSet *)calloc(1, sizeof(FileResultSet));
    for (int i = 0; set && i < n && set->count < FILE_RESULT_MAX; i++) {
        if (hits[i].score <= HIDDEN_SCORE / 2) continue;
        FileResult *r = &set->rows[set->count];
        const FileRec *fr = &fs->recs[hits[i].rec];
        if (fs_full_path(fs, hits[i].rec, r->path, MAX_PATH) < 0) continue;
        int nl = fr->name_len < 259 ? fr->name_len : 259;
        memcpy(r->name, fs_name(fs, hits[i].rec), (size_t)nl * sizeof(wchar_t));
        r->name[nl] = L'\0';
        r->score = hits[i].score;
        r->is_dir = (fr->flags & FILE_REC_DIR) != 0;
        set->count++;
    }
    return set;
}

static bool post_set(FileResultSet *set, uint32_t ui_gen, LONG internal)
{
    if (!set) return false;
    set->gen = ui_gen;
    if (internal != g_file_query_gen ||
        !PostMessageW(w.hwnd, w.msg, (WPARAM)ui_gen, (LPARAM)set))
        free(set);
    return true;
}

/* Everything returned `n` hits for q. Re-scores them with fren's own file scorer by
 * replaying the paths into a scratch FileStore, so ranking matches the local index
 * (name tiers, depth, hidden penalty, frecency). Hits fren's scorer rejects keep a
 * low flat score in Everything's order. */
static void rescore_everything(const wchar_t *q, const EverythingHit *eh, int n,
                               uint32_t ui_gen, LONG internal)
{
    FileStore sc;
    uint32_t leaf[EVERYTHING_MAX_RESULTS];
    FileHit all[EVERYTHING_MAX_RESULTS], scored[FILE_SEARCH_MAX_K];
    int na = 0;

    fs_init(&sc);
    for (int i = 0; i < n; i++) {
        const wchar_t *p = eh[i].path;
        leaf[i] = FS_NONE;
        if (!iswalpha(p[0]) || p[1] != L':') continue;   /* fixed-drive paths only */

        wchar_t rootname[4] = { p[0], L':', L'\\', L'\0' };
        uint32_t cur = FS_NONE;
        for (uint32_t r = 0; r < sc.count; r++)
            if (sc.recs[r].parent == FS_NONE && _wcsnicmp(fs_name(&sc, r), rootname, 3) == 0) cur = r;
        if (cur == FS_NONE) cur = fs_add(&sc, FS_NONE, rootname, 3, FILE_REC_DIR);

        const wchar_t *c = p + 2;
        while (cur != FS_NONE && *c) {
            while (*c == L'\\') c++;
            if (!*c) break;
            const wchar_t *s = c;
            while (*c && *c != L'\\') c++;
            bool last = (*c == L'\0');
            uint16_t fl = last ? eh[i].flags : (uint16_t)FILE_REC_DIR;
            uint32_t next = fs_find_child(&sc, cur, s, (int)(c - s));
            cur = next != FS_NONE ? next : fs_add(&sc, cur, s, (int)(c - s), fl);
        }
        leaf[i] = cur;
    }

    int ns = file_search_run(&sc, q, scored, FILE_SEARCH_MAX_K, NULL);
    for (int i = 0; i < n; i++) {
        if (leaf[i] == FS_NONE) continue;
        int score = 100;
        for (int j = 0; j < ns; j++)
            if (scored[j].rec == leaf[i]) { score = scored[j].score; break; }
        all[na++] = (FileHit){ leaf[i], score };
    }
    /* best first, ties keep Everything's order (rec ids grow in that order) */
    for (int i = 1; i < na; i++) {
        FileHit h = all[i];
        int j = i;
        while (j > 0 && (all[j - 1].score < h.score)) { all[j] = all[j - 1]; j--; }
        all[j] = h;
    }
    AdjustCtx ctx = { w.usage, w.include_hidden != 0 };
    na = file_search_adjust(&sc, all, na, EVERYTHING_MAX_RESULTS, adjust_score, &ctx);
    FileResultSet *set = make_set(&sc, all, na);
    fs_free(&sc);
    post_set(set, ui_gen, internal);
}

/* Optional fren service (USN-journal index, rows already filtered to what this user may
 * open). Returns true when it answered with rows or the query was superseded while
 * waiting; false means "nothing usable" and the caller falls back to the local index. Its rows go through
 * the same re-scoring as Everything's, so ranking, frecency and the hidden filter match. */
static bool run_service_query(const wchar_t *q, uint32_t ui_gen, LONG internal)
{
    if (!svc_client_pipe_exists()) return false;
    SvcRow *rows = (SvcRow *)malloc(sizeof(SvcRow) * SVC_MAX_ROWS);
    EverythingHit *eh = (EverythingHit *)malloc(sizeof(EverythingHit) * SVC_MAX_ROWS);
    bool handled = false;
    if (rows && eh) {
        int n = svc_client_query(q, ui_gen, rows, SVC_MAX_ROWS, &g_file_query_gen, internal);
        /* 0 rows (still enumerating, journal absent, nothing the user may see, or a
         * non-NTFS drive) falls through to the local index rather than showing nothing. */
        if (n > 0) {
            for (int i = 0; i < n; i++) {
                wcsncpy(eh[i].path, rows[i].path, MAX_PATH - 1);
                eh[i].path[MAX_PATH - 1] = L'\0';
                eh[i].flags = rows[i].flags;
            }
            w.prev_valid = false;
            rescore_everything(q, eh, n, ui_gen, internal);
            handled = true;
        } else if (internal != g_file_query_gen) {
            handled = true;   /* superseded while waiting */
        }
    }
    free(rows);
    free(eh);
    return handled;
}

static void run_query(const wchar_t *q, uint32_t ui_gen, LONG internal)
{
    if (everything_active()) {
        EverythingHit *eh = (EverythingHit *)malloc(sizeof(EverythingHit) * EVERYTHING_MAX_RESULTS);
        int n = eh ? everything_query(q, eh, EVERYTHING_MAX_RESULTS, &g_file_query_gen, internal) : -1;
        if (n >= 0) {
            w.prev_valid = false;
            rescore_everything(q, eh, n, ui_gen, internal);
            free(eh);
            return;
        }
        free(eh);
        if (internal != g_file_query_gen) return;   /* superseded while waiting */
        /* no usable reply: fall through to the local index */
    }

    if (run_service_query(q, ui_gen, internal)) return;

    uint32_t epoch;
    const FileStore *fs = file_indexer_lock_read(&epoch);
    FileHit hits[CHUNK_K];
    FileMatchList list = { 0 };
    FileResultSet *set = NULL;
    uint32_t store_gen = fs->generation;

    int n = scan(fs, q, internal, epoch, hits, &list);
    if (n >= 0) {
        AdjustCtx ctx = { w.usage, w.include_hidden != 0 };
        n = file_search_adjust(fs, hits, n, CHUNK_K, adjust_score, &ctx);
        set = make_set(fs, hits, n);
    }
    file_indexer_unlock_read();

    if (n < 0) {
        w.prev_valid = false;
        file_match_list_free(&list);
        return;
    }
    prev_set(q, &list, epoch, store_gen);
    file_match_list_free(&list);

    post_set(set, ui_gen, internal);
}

static DWORD WINAPI worker_proc(LPVOID unused)
{
    (void)unused;
    for (;;) {
        WaitForSingleObject(w.wake, INFINITE);
        if (w.quit) return 0;
        wchar_t q[MAX_FILE_QUERY];
        uint32_t gen;
        LONG internal;
        EnterCriticalSection(&w.cs);
        bool have = w.has_pending;
        wcscpy(q, w.pending_q);
        gen = w.pending_gen;
        internal = w.pending_internal;
        w.has_pending = false;
        LeaveCriticalSection(&w.cs);
        if (have) run_query(q, gen, internal);
    }
}

void file_search_worker_start(HWND hwnd, UINT msg, const UsageData *usage)
{
    if (w.started) return;
    memset(&w, 0, sizeof(w));
    w.hwnd = hwnd;
    w.msg = msg;
    w.usage = usage;
    InitializeCriticalSection(&w.cs);
    w.wake = CreateEventW(NULL, FALSE, FALSE, NULL);

    SYSTEM_INFO si;
    GetSystemInfo(&si);
    int cores = (int)si.dwNumberOfProcessors;
    if (cores > POOL_MAX) cores = POOL_MAX;
    for (int i = 0; i < cores && cores > 1; i++) {
        w.tasks[i].go = CreateEventW(NULL, FALSE, FALSE, NULL);
        w.tasks[i].done = CreateEventW(NULL, FALSE, FALSE, NULL);
        w.pool_threads[i] = CreateThread(NULL, 0, pool_proc, &w.tasks[i], 0, NULL);
        if (!w.pool_threads[i]) { w.pool_n = i; break; }
        w.pool_n = i + 1;
    }
    w.started = true;
    w.thread = CreateThread(NULL, 0, worker_proc, NULL, 0, NULL);
}

void file_search_worker_stop(void)
{
    if (!w.started) return;
    InterlockedExchange(&w.quit, 1);
    InterlockedIncrement(&g_file_query_gen);   /* abort a running scan */
    SetEvent(w.wake);
    WaitForSingleObject(w.thread, INFINITE);
    CloseHandle(w.thread);
    for (int i = 0; i < w.pool_n; i++) {
        SetEvent(w.tasks[i].go);
        WaitForSingleObject(w.pool_threads[i], INFINITE);
        CloseHandle(w.pool_threads[i]);
        CloseHandle(w.tasks[i].go);
        CloseHandle(w.tasks[i].done);
    }
    CloseHandle(w.wake);
    DeleteCriticalSection(&w.cs);
    file_match_list_free(&w.prev);
    w.started = false;
}

void file_search_submit(const wchar_t *query, uint32_t gen)
{
    if (!w.started) return;
    EnterCriticalSection(&w.cs);
    wcsncpy(w.pending_q, query, MAX_FILE_QUERY - 1);
    w.pending_q[MAX_FILE_QUERY - 1] = L'\0';
    w.pending_gen = gen;
    w.pending_internal = InterlockedIncrement(&g_file_query_gen);
    w.has_pending = true;
    LeaveCriticalSection(&w.cs);
    SetEvent(w.wake);
}

void file_search_worker_set_parallel_min(uint32_t records)
{
    InterlockedExchange(&g_parallel_min, (LONG)records);
}

void file_search_set_include_hidden(bool include)
{
    InterlockedExchange(&w.include_hidden, include ? 1 : 0);
}
