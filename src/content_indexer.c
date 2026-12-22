#include "content_indexer.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "content_scan.h"
#include "extract_client.h"
#include "file_util.h"
#include "file_watch.h"
#include "sqlite3.h"
#ifdef FREN_TESTS
#include "extract_worker.h"
#endif

#define DB_FILE          L"content.db"
#define EXTRACT_MS       30000
#define COMMIT_DOCS      200
#define COMMIT_MS        5000
#define MAX_TRIES        3        /* extra attempts at a file that can't be opened */
#define MAX_PENDING      4096     /* more changes than this: scan instead */
#define MAX_INBOX        64
#define RESCAN_FAILED_MS (10 * 60 * 1000)
#define WATCH_FILTER     (FILE_WATCH_NAMES | FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE)

typedef struct { wchar_t **v; int n, cap; } Paths;

typedef struct { wchar_t *path; int tries; } Job;

/* A path to look at once it has been quiet for a while. */
typedef struct {
    wchar_t  *path;
    ULONGLONG first, due;
    int       tries;
    bool      appeared;   /* if it is a folder, its contents are new */
} Pending;

typedef struct {
    wchar_t   path[MAX_PATH];
    bool      available;      /* under g.lock */
    bool      watching, no_watch;
    ULONGLONG scan_at;        /* 0 = no scan due */
    FileWatch w;
} Root;

static struct {
    SRWLOCK lock;             /* status, Root.available, root count, inbox, compacting */
    ContentStatus status;
    Paths   inbox;
    sqlite3 *compacting;      /* interruptible by stop */

    HANDLE  thread, stop_ev, wake_ev;
    volatile LONG cancel, rebuild;
    DWORD   quiet_ms, max_ms, retry_ms;

    /* The indexer thread's own. */
    Root    roots[MAX_CONTENT_ROOTS];
    int     n_roots;
    wchar_t root_paths[MAX_CONTENT_ROOTS][MAX_PATH];
    wchar_t excludes[MAX_FILE_EXCLUDES][MAX_PATH];
    ContentScope scope;
    ContentDb *db;
    ExtractClient *client;
    Pending *pending;
    int      n_pending, cap_pending;
    Job     *queue;           /* files to read, from queue_head on */
    int      queue_head, queue_end, queue_cap;
    int      done, total;
    int      uncommitted;
    ULONGLONG commit_at, poll_at;
    bool     compact_due, first_run, pdf_missing;
#ifdef FREN_TESTS
    volatile LONG extractions, lose_events;
#endif
} g = { .lock = SRWLOCK_INIT, .quiet_ms = 2000, .max_ms = 30000, .retry_ms = 30000 };

/* ---- lists ---------------------------------------------------------------- */

static bool paths_push(Paths *l, const wchar_t *path)
{
    if (l->n == l->cap) {
        int cap = l->cap ? l->cap * 2 : 64;
        wchar_t **v = (wchar_t **)realloc(l->v, (size_t)cap * sizeof(*v));
        if (!v) return false;
        l->v = v;
        l->cap = cap;
    }
    if (!(l->v[l->n] = _wcsdup(path))) return false;
    l->n++;
    return true;
}

static void paths_free(Paths *l)
{
    for (int i = 0; i < l->n; i++) free(l->v[i]);
    free(l->v);
    memset(l, 0, sizeof(*l));
}

static int compare_paths(const void *a, const void *b)
{
    return CompareStringOrdinal(*(wchar_t *const *)a, -1, *(wchar_t *const *)b, -1, TRUE) - CSTR_EQUAL;
}

static void clear_pending(void)
{
    for (int i = 0; i < g.n_pending; i++) free(g.pending[i].path);
    g.n_pending = 0;
}

static void clear_queue(void)
{
    for (int i = g.queue_head; i < g.queue_end; i++) free(g.queue[i].path);
    free(g.queue);
    g.queue = NULL;
    g.queue_head = g.queue_end = g.queue_cap = g.done = g.total = 0;
}

static bool queue_empty(void) { return g.queue_head == g.queue_end; }

static void enqueue(const wchar_t *path, bool front, int tries)
{
    if (queue_empty()) clear_queue();
    front = front && g.queue_head > 0;
    if (!front && g.queue_end == g.queue_cap) {
        int cap = g.queue_cap ? g.queue_cap * 2 : 64;
        Job *v = (Job *)realloc(g.queue, (size_t)cap * sizeof(*v));
        if (!v) return;
        g.queue = v;
        g.queue_cap = cap;
    }
    Job j = { _wcsdup(path), tries };
    if (!j.path) return;
    if (front) g.queue[--g.queue_head] = j;
    else g.queue[g.queue_end++] = j;
    g.total++;
}

/* ---- status ---------------------------------------------------------------- */

static void set_state(ContentState st)
{
    AcquireSRWLockExclusive(&g.lock);
    g.status.state = st;
    g.status.done = g.done;
    g.status.total = g.total;
    g.status.first_run = g.first_run;
    g.status.pdf_missing = g.pdf_missing;
    ReleaseSRWLockExclusive(&g.lock);
}

static void publish_stats(void)
{
    ContentStats s;
    if (!g.db || !content_db_stats(g.db, &s)) return;
    AcquireSRWLockExclusive(&g.lock);
    g.status.stats = s;
    ReleaseSRWLockExclusive(&g.lock);
}

static Root *root_of(const wchar_t *path)
{
    for (int i = 0; i < g.n_roots; i++)
        if (content_path_under(path, g.roots[i].path)) return &g.roots[i];
    return NULL;
}

static void scan_all_at(ULONGLONG when)
{
    for (int i = 0; i < g.n_roots; i++) g.roots[i].scan_at = when;
}

/* ---- changes ---------------------------------------------------------------- */

static void note_change(const wchar_t *path, DWORD delay, bool appeared, int tries)
{
    ULONGLONG now = GetTickCount64();
    for (int i = 0; i < g.n_pending; i++) {
        Pending *p = &g.pending[i];
        if (CompareStringOrdinal(p->path, -1, path, -1, TRUE) != CSTR_EQUAL) continue;
        ULONGLONG latest = p->first + g.max_ms;
        p->due = now + delay < latest ? now + delay : latest;
        p->appeared |= appeared;
        return;
    }
    if (g.n_pending == MAX_PENDING) {
        clear_pending();
        scan_all_at(now + g.quiet_ms);
        return;
    }
    if (g.n_pending == g.cap_pending) {
        int cap = g.cap_pending ? g.cap_pending * 2 : 32;
        Pending *v = (Pending *)realloc(g.pending, (size_t)cap * sizeof(*v));
        if (!v) return;
        g.pending = v;
        g.cap_pending = cap;
    }
    wchar_t *copy = _wcsdup(path);
    if (copy) g.pending[g.n_pending++] = (Pending){ copy, now, now + delay, tries, appeared };
}

static void on_watch_event(void *ctx, DWORD action, const wchar_t *rel)
{
    const Root *r = (const Root *)ctx;
    wchar_t path[MAX_PATH];
    size_t n = wcslen(r->path);
#ifdef FREN_TESTS
    if (g.lose_events) return;
#endif
    int w = _snwprintf(path, MAX_PATH, r->path[n - 1] == L'\\' ? L"%s%s" : L"%s\\%s", r->path, rel);
    if (w < 0 || w >= MAX_PATH) return;
    /* A folder reports MODIFIED whenever something in it changes. */
    if (action == FILE_ACTION_MODIFIED && doc_format_for_path(path) == DOC_NONE) return;
    note_change(path, g.quiet_ms, action == FILE_ACTION_ADDED || action == FILE_ACTION_RENAMED_NEW_NAME, 0);
}

static void close_watch(Root *r)
{
    if (r->watching) file_watch_close(&r->w);
    r->watching = false;
}

/* Delivers what has arrived and re-arms the watch. False if it stopped working. */
static bool drain_watch(Root *r)
{
    for (;;) {
        int n = file_watch_wait(&r->w, 0, on_watch_event, r);
#ifdef FREN_TESTS
        if (n > 0 && InterlockedExchange(&g.lose_events, 0)) n = FILE_WATCH_OVERFLOW;
#endif
        if (n > 0) continue;
        if (n == FILE_WATCH_OVERFLOW) { r->scan_at = GetTickCount64() + g.quiet_ms; continue; }
        if (n == 0) return true;
        close_watch(r);
        return false;
    }
}

static bool root_present(const Root *r)
{
    DWORD a = GetFileAttributesW(r->path);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

static void set_available(Root *r, bool available)
{
    AcquireSRWLockExclusive(&g.lock);
    r->available = available;
    ReleaseSRWLockExclusive(&g.lock);
}

/* Notices folders that went away or came back. A renamed folder's watch stays valid, so this
 * has to look. */
static void check_roots(void)
{
    ULONGLONG now = GetTickCount64();
    g.poll_at = now + g.retry_ms;
    for (int i = 0; i < g.n_roots; i++) {
        Root *r = &g.roots[i];
        if (!root_present(r)) {
            close_watch(r);
            r->scan_at = 0;
            if (r->available) set_available(r, false);
            continue;
        }
        if (!r->watching && !r->no_watch) {
            /* Watch before scanning, so nothing falls between the two. */
            r->watching = file_watch_open(&r->w, r->path, WATCH_FILTER);
            if (!r->watching || !drain_watch(r)) r->no_watch = true;   /* some network drives can't */
            r->scan_at = now;
        }
        if (!r->available) {
            set_available(r, true);
            r->scan_at = now;
        }
    }
}

/* ---- database ---------------------------------------------------------------- */

bool content_indexer_db_path(wchar_t *out, size_t cch) { return file_local_data_path(DB_FILE, out, cch); }

/* Opens the database, or starts a new one when `fresh`. Retries while the search thread
 * still has the old file open. */
static bool open_db(bool fresh)
{
    wchar_t path[MAX_PATH];
    if (!content_indexer_db_path(path, MAX_PATH)) return false;
    content_db_close(g.db);
    g.db = NULL;
    while (!g.cancel) {
        if (!fresh || content_db_remove_files(path)) g.db = content_db_open(path, true);
        if (g.db) break;
        WaitForSingleObject(g.stop_ev, g.retry_ms < 500 ? g.retry_ms : 500);
    }
    if (!g.db) return false;
    clear_queue();
    clear_pending();
    g.uncommitted = 0;
    g.compact_due = content_db_needs_compact(g.db);
    publish_stats();
    g.first_run = g.status.stats.indexed + g.status.stats.skipped == 0;
    for (int i = 0; i < g.n_roots; i++) g.roots[i].scan_at = g.roots[i].available ? GetTickCount64() : 0;
    return true;
}

static void commit(void)
{
    bool ok = content_db_commit(g.db);
    g.uncommitted = 0;
    if (!ok && !content_db_corrupt(g.db)) scan_all_at(GetTickCount64() + RESCAN_FAILED_MS);   /* disk full, say */
    publish_stats();
}

static void changed_db(bool ok)
{
    if (!ok) { commit(); scan_all_at(GetTickCount64() + RESCAN_FAILED_MS); return; }
    if (g.uncommitted++ == 0) g.commit_at = GetTickCount64() + COMMIT_MS;
    if (g.uncommitted >= COMMIT_DOCS || GetTickCount64() >= g.commit_at) commit();
}

static void forget(const wchar_t *path)
{
    ContentMeta m;
    if (content_db_lookup(g.db, path, &m)) changed_db(content_db_delete(g.db, path));
}

static bool collect_outside(void *ctx, const wchar_t *path, const ContentMeta *m)
{
    (void)m;
    return root_of(path) || paths_push((Paths *)ctx, path);
}

/* Documents of folders the user removed. */
static void forget_removed_roots(void)
{
    Paths out = {0};
    content_db_each(g.db, collect_outside, &out);
    if (out.n && content_db_want_compact(g.db)) {
        for (int i = 0; i < out.n && !g.cancel; i++) content_db_delete(g.db, out.v[i]);
        commit();
        g.compact_due = true;
    }
    paths_free(&out);
}

static void compact(void)
{
    AcquireSRWLockExclusive(&g.lock);
    g.compacting = content_db_handle(g.db);
    ReleaseSRWLockExclusive(&g.lock);
    if (!g.cancel) content_db_compact(g.db);   /* if interrupted, the database remembers */
    AcquireSRWLockExclusive(&g.lock);
    g.compacting = NULL;
    ReleaseSRWLockExclusive(&g.lock);
    g.compact_due = false;
    publish_stats();
}

/* ---- scanning ---------------------------------------------------------------- */

static bool up_to_date(const wchar_t *path, uint64_t size, int64_t mtime)
{
    ContentMeta m;
    return content_db_lookup(g.db, path, &m) && m.size == (int64_t)size && m.mtime == mtime &&
           m.extractor == doc_format_version(doc_format_for_path(path));
}

static bool readable_format(const wchar_t *path)
{
    return !g.pdf_missing || doc_format_for_path(path) != DOC_PDF;
}

static bool on_scanned(void *ctx, const wchar_t *path, uint64_t size, int64_t mtime)
{
    Paths *seen = (Paths *)ctx;
    if (seen && !paths_push(seen, path)) return false;
    if (readable_format(path) && !up_to_date(path, size, mtime)) enqueue(path, false, 0);
    return true;
}

typedef struct { const Root *root; const Paths *seen; Paths missing; } Unseen;

static bool collect_unseen(void *ctx, const wchar_t *path, const ContentMeta *m)
{
    Unseen *u = (Unseen *)ctx;
    (void)m;
    if (!content_path_under(path, u->root->path) ||
        (u->seen->n && bsearch(&path, u->seen->v, (size_t)u->seen->n, sizeof(path), compare_paths))) return true;
    return paths_push(&u->missing, path);
}

static bool is_missing(DWORD error) { return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND; }

static void scan_root(Root *r)
{
    Paths seen = {0};
    r->scan_at = 0;
    set_state(CI_SCANNING);
    bool complete = content_scan(r->path, &g.scope, &g.cancel, on_scanned, &seen);
    if (seen.n) qsort(seen.v, (size_t)seen.n, sizeof(*seen.v), compare_paths);

    /* A folder that went away meanwhile must not look like one that was emptied. */
    Unseen u = { r, &seen, {0} };
    if (!g.cancel && root_present(r) && content_db_each(g.db, collect_unseen, &u)) {
        for (int i = 0; i < u.missing.n; i++) {
            const wchar_t *path = u.missing.v[i];
            bool drop = complete;
            if (!drop) {
                DWORD a = GetFileAttributesW(path);
                drop = a == INVALID_FILE_ATTRIBUTES ? is_missing(GetLastError())
                                                    : !content_file_wanted(path, a, 0) || !content_path_in_scope(path, &g.scope);
            }
            if (drop) changed_db(content_db_delete(g.db, path));
        }
    }
    paths_free(&u.missing);
    paths_free(&seen);
}

/* In use, or its drive is busy. */
static void retry(const wchar_t *path, bool appeared, int tries)
{
    if (tries < MAX_TRIES) note_change(path, g.retry_ms, appeared, tries + 1);
}

static void look_at(const Pending *p)
{
    const wchar_t *path = p->path;
    Root *r = root_of(path);
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (!r || !r->available) return;
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &fa)) {
        if (!is_missing(GetLastError())) {
            retry(path, p->appeared, p->tries);
        } else if (!root_present(r)) {
            check_roots();
        } else {
            forget(path);
            changed_db(content_db_delete_under(g.db, path));
        }
        return;
    }
    bool in_scope = content_path_in_scope(path, &g.scope);
    if (fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
        if (p->appeared && in_scope && content_dir_wanted(path, fa.dwFileAttributes, &g.scope))
            content_scan(path, &g.scope, &g.cancel, on_scanned, NULL);
        return;
    }
    uint64_t size = (uint64_t)fa.nFileSizeHigh << 32 | fa.nFileSizeLow;
    if (!in_scope || !content_file_wanted(path, fa.dwFileAttributes, size)) forget(path);
    else if (readable_format(path)) enqueue(path, true, p->tries);
}

/* ---- reading ---------------------------------------------------------------- */

static void read_next(void)
{
    Job job = g.queue[g.queue_head];
    wchar_t *path = job.path;
    Root *r = root_of(path);
    BY_HANDLE_FILE_INFORMATION fi;
    HANDLE h = INVALID_HANDLE_VALUE;
    bool finished = true;
    if (!r || !r->available) goto done;

    /* NO_RECALL: never download a cloud-only file, even if it became one just now. */
    h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                    FILE_FLAG_OPEN_NO_RECALL | FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (h == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(h, &fi)) {
        if (is_missing(GetLastError())) note_change(path, 0, false, job.tries);
        else retry(path, false, job.tries);
        goto done;
    }
    uint64_t size = (uint64_t)fi.nFileSizeHigh << 32 | fi.nFileSizeLow;
    int64_t mtime = (int64_t)((uint64_t)fi.ftLastWriteTime.dwHighDateTime << 32 | fi.ftLastWriteTime.dwLowDateTime);
    if (!content_file_wanted(path, fi.dwFileAttributes, size)) { forget(path); goto done; }
    if (up_to_date(path, size, mtime)) goto done;

    DocFormat f = doc_format_for_path(path);
    ContentMeta m = { 0, (int64_t)size, mtime, doc_format_version(f), EX_FAILED };
#ifdef FREN_TESTS
    InterlockedIncrement(&g.extractions);
    if (wcsstr(path, L".hang.")) f = (DocFormat)DOC_TEST_HANG;
#endif
    DocText t = {0};
    ExtractStatus st = extract_client_run(g.client, f, h, size, EXTRACT_MS, g.stop_ev, &t);
    m.status = st;
    if (st == EX_NOT_RUN) finished = false;
    else changed_db(content_db_put(g.db, path, &m, st == EX_OK || st == EX_TRUNCATED ? &t : NULL));
    doc_text_free(&t);
done:
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    if (!finished) return;   /* it stays first in the queue */
    free(path);
    g.queue_head++;
    g.done++;
}

/* ---- thread ---------------------------------------------------------------- */

static void take_inbox(void)
{
    AcquireSRWLockExclusive(&g.lock);
    Paths in = g.inbox;
    memset(&g.inbox, 0, sizeof(g.inbox));
    ReleaseSRWLockExclusive(&g.lock);
    for (int i = 0; i < in.n; i++) note_change(in.v[i], 0, false, 0);
    paths_free(&in);
}

static void look_at_due(ULONGLONG now)
{
    for (int i = 0; i < g.n_pending && !g.cancel; ) {
        if (g.pending[i].due > now) { i++; continue; }
        Pending p = g.pending[i];
        g.pending[i] = g.pending[--g.n_pending];
        look_at(&p);   /* may add entries, or clear them all */
        free(p.path);
    }
}

static DWORD wait_ms(ULONGLONG now)
{
    if (g.status.state != CI_IDLE && g.status.state != CI_PAUSED) return 0;   /* the last file isn't committed yet */
    if (!queue_empty() && !extract_client_paused(g.client)) return 0;
    ULONGLONG at = g.poll_at;
    for (int i = 0; i < g.n_pending; i++) if (g.pending[i].due < at) at = g.pending[i].due;
    for (int i = 0; i < g.n_roots; i++) if (g.roots[i].scan_at && g.roots[i].scan_at < at) at = g.roots[i].scan_at;
    return at > now ? (DWORD)(at - now) : 0;
}

static DWORD WINAPI indexer_proc(LPVOID unused)
{
    (void)unused;
    SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
    g.pdf_missing = !extract_pdf_available();
    set_state(CI_SCANNING);
    check_roots();
    if (!open_db(false)) return 0;
    forget_removed_roots();

    while (!g.cancel) {
        if (InterlockedExchange(&g.rebuild, 0) || content_db_corrupt(g.db)) {
            set_state(CI_SCANNING);
            if (!open_db(true)) break;
        }
        ULONGLONG now = GetTickCount64();
        if (now >= g.poll_at) check_roots();
        take_inbox();
        look_at_due(now);
        for (int i = 0; i < g.n_roots && !g.cancel; i++) {
            Root *r = &g.roots[i];
            if (r->available && r->scan_at && now >= r->scan_at) scan_root(r);
        }
        bool paused = extract_client_paused(g.client);
        if (queue_empty()) {
            if (g.uncommitted) commit();
            if (g.compact_due) compact();
            bool scans_left = false;
            for (int i = 0; i < g.n_roots; i++) scans_left |= g.roots[i].available && g.roots[i].scan_at;
            if (!scans_left) g.first_run = false;
            set_state(CI_IDLE);
        } else if (!paused) {
            set_state(CI_INDEXING);
            read_next();
        } else {
            if (g.uncommitted) commit();
            set_state(CI_PAUSED);
        }
        extract_client_idle(g.client);
        if (g.cancel) break;

        HANDLE wait[2 + MAX_CONTENT_ROOTS] = { g.stop_ev, g.wake_ev };
        DWORD n = 2;
        for (int i = 0; i < g.n_roots; i++) if (g.roots[i].watching) wait[n++] = g.roots[i].w.event;
        DWORD w = WaitForMultipleObjects(n, wait, FALSE, wait_ms(GetTickCount64()));
        if (w == WAIT_FAILED) Sleep(100);
        for (int i = 0; i < g.n_roots; i++)
            if (g.roots[i].watching && WaitForSingleObject(g.roots[i].w.event, 0) == WAIT_OBJECT_0 && !drain_watch(&g.roots[i]))
                g.poll_at = 0;
    }
    return 0;
}

/* ---- interface ---------------------------------------------------------------- */

void content_indexer_start(const FrenConfig *cfg)
{
    if (g.thread) return;
    AcquireSRWLockExclusive(&g.lock);
    g.n_roots = content_collapse_roots(cfg, g.root_paths);
    memset(g.roots, 0, sizeof(g.roots));
    for (int i = 0; i < g.n_roots; i++) wcscpy_s(g.roots[i].path, MAX_PATH, g.root_paths[i]);
    memcpy(g.excludes, cfg->file_excludes, sizeof(g.excludes));
    g.scope = (ContentScope){ g.root_paths, g.n_roots, g.excludes, cfg->file_exclude_count };
    g.cancel = g.rebuild = 0;
    g.stop_ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    g.wake_ev = CreateEventW(NULL, FALSE, FALSE, NULL);
    ReleaseSRWLockExclusive(&g.lock);
    g.client = extract_client_create();
    if (g.stop_ev && g.wake_ev && g.client) {
        set_state(CI_SCANNING);
        g.thread = CreateThread(NULL, 0, indexer_proc, NULL, 0, NULL);
    }
    if (!g.thread) content_indexer_stop();
}

void content_indexer_stop(void)
{
    if (g.thread) {
        InterlockedExchange(&g.cancel, 1);
        SetEvent(g.stop_ev);
        AcquireSRWLockShared(&g.lock);
        if (g.compacting) sqlite3_interrupt(g.compacting);
        ReleaseSRWLockShared(&g.lock);
        WaitForSingleObject(g.thread, INFINITE);
        CloseHandle(g.thread);
        g.thread = NULL;
    }
    content_db_close(g.db);
    g.db = NULL;
    extract_client_destroy(g.client);
    g.client = NULL;
    for (int i = 0; i < g.n_roots; i++) close_watch(&g.roots[i]);
    clear_queue();
    clear_pending();
    AcquireSRWLockExclusive(&g.lock);
    if (g.stop_ev) CloseHandle(g.stop_ev);
    if (g.wake_ev) CloseHandle(g.wake_ev);
    g.stop_ev = g.wake_ev = NULL;
    g.n_roots = 0;
    paths_free(&g.inbox);
    memset(&g.status, 0, sizeof(g.status));
    ReleaseSRWLockExclusive(&g.lock);
}

void content_indexer_status(ContentStatus *out)
{
    AcquireSRWLockShared(&g.lock);
    *out = g.status;
    ReleaseSRWLockShared(&g.lock);
}

void content_indexer_rebuild(void)
{
    if (!g.thread) return;
    InterlockedExchange(&g.rebuild, 1);
    SetEvent(g.wake_ev);
}

bool content_indexer_delete_index(void)
{
    wchar_t path[MAX_PATH];
    return !g.thread && content_indexer_db_path(path, MAX_PATH) && content_db_remove_files(path);
}

bool content_indexer_path_available(const wchar_t *path)
{
    AcquireSRWLockShared(&g.lock);
    const Root *r = root_of(path);
    bool ok = r && r->available;
    ReleaseSRWLockShared(&g.lock);
    return ok;
}

void content_indexer_queue_check(const wchar_t *path)
{
    AcquireSRWLockExclusive(&g.lock);
    if (g.n_roots && g.inbox.n < MAX_INBOX) paths_push(&g.inbox, path);
    if (g.wake_ev) SetEvent(g.wake_ev);
    ReleaseSRWLockExclusive(&g.lock);
}

#ifdef FREN_TESTS
void content_indexer_set_timing(DWORD quiet_ms, DWORD max_ms, DWORD retry_ms)
{
    g.quiet_ms = quiet_ms;
    g.max_ms = max_ms;
    g.retry_ms = retry_ms;
}
int  content_indexer_extractions(void) { return (int)g.extractions; }
void content_indexer_lose_events(void) { InterlockedExchange(&g.lose_events, 1); }
#endif
