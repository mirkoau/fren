#include "file_indexer.h"
#include "file_crawl.h"
#include "file_watch.h"
#include "file_persist.h"
#include "file_util.h"
#include "everything_ipc.h"
#include <stdlib.h>
#include <string.h>

#define FLUSH_MS       250
#define SAVE_MS        (10 * 60 * 1000)
#define EVENT_CAP      200000
#define MAX_DIR_JOBS   64

typedef struct Ev {
    int      root;
    DWORD    action;
    wchar_t *rel;
} Ev;

typedef struct EvList {
    Ev *v;
    int n, cap;
} EvList;

typedef struct Root {
    wchar_t  path[MAX_PATH];   /* normalized, as stored in the root record */
    uint32_t rec;              /* FS_NONE until a crawl/load put it in the store */
    uint64_t last_crawl;
    FileWatch w;
    bool     watching;
    bool     need_crawl;
    bool     crawling;
    EvList   replay;           /* events seen while this root re-crawls */
} Root;

typedef struct CrawlJob {
    int       root;
    wchar_t   path[MAX_PATH];
    FileStore scratch;
    uint32_t  rec;
    bool      ok;
    HANDLE    thread;
} CrawlJob;

typedef struct DirJob {
    int      root;
    wchar_t *rel;
} DirJob;

static struct {
    FileStore         store;
    SRWLOCK           lock;
    volatile LONG     epoch;
    FileIndexerOpts   opts;
    const wchar_t    *ex_ptrs[FILE_INDEXER_MAX_EXCLUDES];
    Root              roots[FILE_INDEXER_MAX_ROOTS];
    int               n_roots;
    HANDLE            thread, stop_ev, done_ev;
    volatile LONG     cancel, files_seen, crawling, crawl_new;
    CrawlJob         *job;
    EvList            pending;
    ULONGLONG         pending_since;
    bool              dirty;
    bool              paused;          /* Everything is serving queries: no crawling or watching */
    ULONGLONG         last_save;
} g = { .lock = SRWLOCK_INIT };

/* ---------- small helpers ---------- */

int file_indexer_fixed_drives(wchar_t roots[][MAX_PATH], int max)
{
    wchar_t buf[512];
    DWORD n = GetLogicalDriveStringsW(512, buf);
    int count = 0;
    if (n == 0 || n > 512) return 0;
    for (const wchar_t *p = buf; *p && count < max; p += wcslen(p) + 1) {
        if (GetDriveTypeW(p) != DRIVE_FIXED) continue;
        wcsncpy(roots[count], p, MAX_PATH - 1);
        roots[count][MAX_PATH - 1] = L'\0';
        count++;
    }
    return count;
}

/* Same normal form file_crawl_root stores: no \\?\ prefix, no trailing backslash
 * except on a drive root. */
static void norm_root(const wchar_t *in, wchar_t *out)
{
    if (wcsncmp(in, L"\\\\?\\", 4) == 0) in += 4;
    wcsncpy(out, in, MAX_PATH - 2);
    out[MAX_PATH - 2] = L'\0';
    size_t n = wcslen(out);
    while (n > 0 && out[n - 1] == L'\\') out[--n] = L'\0';
    if (n == 2 && out[1] == L':') { out[2] = L'\\'; out[3] = L'\0'; }
}

/* Returns false (with a truncated `out`) when the path doesn't fit. */
static bool join_path(const wchar_t *root, const wchar_t *rel, wchar_t *out, int cap)
{
    size_t rl = wcslen(root);
    const wchar_t *sep = (rl > 0 && root[rl - 1] == L'\\') ? L"" : L"\\";
    int n = _snwprintf(out, (size_t)cap, L"%ls%ls%ls", root, sep, rel);
    out[cap - 1] = L'\0';
    return n >= 0 && n < cap;
}

static bool is_excluded(const wchar_t *full)
{
    for (int i = 0; i < g.opts.exclude_count; i++) {
        const wchar_t *e = g.opts.excludes[i];
        size_t len = wcslen(e);
        while (len > 0 && e[len - 1] == L'\\') len--;
        if (len == 0) continue;
        if (_wcsnicmp(full, e, len) == 0 && (full[len] == L'\0' || full[len] == L'\\'))
            return true;
    }
    return false;
}

static bool evl_push(EvList *l, int root, DWORD action, const wchar_t *rel)
{
    if (l->n >= EVENT_CAP) return false;
    if (l->n == l->cap) {
        int ncap = l->cap ? l->cap * 2 : 256;
        Ev *nv = (Ev *)realloc(l->v, (size_t)ncap * sizeof(Ev));
        if (!nv) return false;
        l->v = nv;
        l->cap = ncap;
    }
    wchar_t *copy = _wcsdup(rel);
    if (!copy) return false;
    l->v[l->n++] = (Ev){ root, action, copy };
    return true;
}

static void evl_clear(EvList *l)
{
    for (int i = 0; i < l->n; i++) free(l->v[i].rel);
    l->n = 0;
}

static void evl_free(EvList *l)
{
    evl_clear(l);
    free(l->v);
    memset(l, 0, sizeof(*l));
}

/* Compaction renumbers records: re-locate each root by name. Caller holds the write lock. */
static void refind_roots(void)
{
    for (int i = 0; i < g.n_roots; i++) g.roots[i].rec = FS_NONE;
    size_t plen[FILE_INDEXER_MAX_ROOTS];
    for (int i = 0; i < g.n_roots; i++) plen[i] = wcslen(g.roots[i].path);
    for (uint32_t r = 0; r < g.store.count; r++) {
        const FileRec *fr = &g.store.recs[r];
        if (fr->parent != FS_NONE || (fr->flags & FILE_REC_DELETED)) continue;
        for (int i = 0; i < g.n_roots; i++) {
            if (fr->name_len == plen[i] &&
                _wcsnicmp(fs_name(&g.store, r), g.roots[i].path, plen[i]) == 0)
                g.roots[i].rec = r;
        }
    }
}

static void compact_if_needed(void)
{
    if (!fs_needs_compact(&g.store)) return;
    fs_compact(&g.store);
    refind_roots();
}

/* ---------- persistence ---------- */

static bool state_path(wchar_t *out)
{
    if (g.opts.state_path[0]) {
        wcsncpy(out, g.opts.state_path, MAX_PATH - 1);
        out[MAX_PATH - 1] = L'\0';
        return true;
    }
    return file_data_path(L"files.bin", out, MAX_PATH);
}

static void do_save(void)
{
    FileRootMeta metas[FILE_INDEXER_MAX_ROOTS];
    int nm = 0;
    FileStore snap = { 0 };

    /* Copy under the shared lock (memory only); serialize and write outside it. */
    AcquireSRWLockShared(&g.lock);
    snap.count = g.store.count;
    snap.names_len = g.store.names_len;
    snap.recs = (FileRec *)malloc((size_t)(snap.count ? snap.count : 1) * sizeof(FileRec));
    snap.names = (wchar_t *)malloc((size_t)(snap.names_len ? snap.names_len : 1) * sizeof(wchar_t));
    if (snap.recs && snap.names) {
        memcpy(snap.recs, g.store.recs, (size_t)snap.count * sizeof(FileRec));
        memcpy(snap.names, g.store.names, (size_t)snap.names_len * sizeof(wchar_t));
        for (int i = 0; i < g.n_roots; i++) {
            if (g.roots[i].rec == FS_NONE) continue;
            memset(&metas[nm], 0, sizeof(metas[nm]));
            wcsncpy(metas[nm].path, g.roots[i].path, FILE_ROOT_PATH_MAX - 1);
            metas[nm].last_crawl = g.roots[i].last_crawl;
            metas[nm].root_rec = g.roots[i].rec;
            nm++;
        }
    }
    ReleaseSRWLockShared(&g.lock);

    if (snap.recs && snap.names && nm > 0) {
        wchar_t path[MAX_PATH];
        for (int i = 0; i < nm; i++) metas[i].volume_serial = file_persist_volume_serial(metas[i].path);
        if (state_path(path))
            file_persist_save(path, &snap, metas, nm);
    }
    free(snap.recs);
    free(snap.names);
    g.dirty = false;
    g.last_save = GetTickCount64();
}

static void load_saved(void)
{
    wchar_t path[MAX_PATH];
    FileStore loaded;
    FileRootMeta metas[FILE_PERSIST_MAX_ROOTS];
    int nm = 0;

    fs_init(&loaded);
    if (!state_path(path) ||
        !file_persist_load(path, &loaded, metas, FILE_PERSIST_MAX_ROOTS, &nm, NULL)) {
        fs_free(&loaded);
        return;
    }

    /* Data for a root that is no longer configured can't be dropped cheaply (ids
     * are positional), so a changed root set just starts over from a crawl. */
    bool usable = nm > 0;
    for (int m = 0; m < nm && usable; m++) {
        wchar_t norm[MAX_PATH];
        bool found = false;
        norm_root(metas[m].path, norm);
        for (int i = 0; i < g.n_roots; i++)
            if (_wcsicmp(norm, g.roots[i].path) == 0) found = true;
        if (!found) usable = false;
    }
    if (!usable) {
        fs_free(&loaded);
        return;
    }
    for (int m = 0; m < nm; m++) {
        wchar_t norm[MAX_PATH];
        norm_root(metas[m].path, norm);
        for (int i = 0; i < g.n_roots; i++) {
            if (_wcsicmp(norm, g.roots[i].path) != 0) continue;
            g.roots[i].rec = metas[m].root_rec;
            g.roots[i].last_crawl = metas[m].last_crawl;
        }
    }

    AcquireSRWLockExclusive(&g.lock);
    FileStore old = g.store;
    loaded.generation = old.generation + 1;
    g.store = loaded;
    InterlockedIncrement(&g.epoch);
    ReleaseSRWLockExclusive(&g.lock);
    fs_free(&old);
}

/* ---------- applying watcher events ---------- */

/* Copies src's records (except its dummy rec 0) under dir, reusing children that exist. */
static void graft(FileStore *dst, uint32_t dir, const FileStore *src)
{
    uint32_t *map = (uint32_t *)malloc((size_t)(src->count ? src->count : 1) * sizeof(uint32_t));
    if (!map) return;
    map[0] = dir;
    for (uint32_t i = 1; i < src->count; i++) {
        const FileRec *r = &src->recs[i];
        uint32_t p = map[r->parent];
        map[i] = FS_NONE;
        if (p == FS_NONE || (r->flags & FILE_REC_DELETED)) continue;
        uint32_t ex = fs_find_child(dst, p, fs_name(src, i), r->name_len);
        map[i] = ex != FS_NONE ? ex : fs_add(dst, p, fs_name(src, i), r->name_len, r->flags);
    }
    free(map);
}

static uint32_t find_by_rel(uint32_t root_rec, const wchar_t *rel)
{
    uint32_t cur = root_rec;
    const wchar_t *p = rel;
    while (*p && cur != FS_NONE) {
        while (*p == L'\\') p++;
        if (!*p) break;
        const wchar_t *s = p;
        while (*p && *p != L'\\') p++;
        cur = fs_find_child(&g.store, cur, s, (int)(p - s));
    }
    return cur;
}

static void run_dir_job(const DirJob *j)
{
    Root *r = &g.roots[j->root];
    wchar_t full[MAX_PATH];
    FileStore s;
    FileCrawlOpts o = { .cancel = &g.cancel, .exclude = g.ex_ptrs, .n_exclude = g.opts.exclude_count, .threads = 1 };

    if (!join_path(r->path, j->rel, full, MAX_PATH)) return;   /* a cut path names another directory */
    fs_init(&s);
    if (fs_add(&s, FS_NONE, L"x", 1, FILE_REC_DIR) != FS_NONE &&
        file_crawl_subtree(&s, 0, full, &o)) {
        AcquireSRWLockExclusive(&g.lock);
        uint32_t dir = r->rec == FS_NONE ? FS_NONE : find_by_rel(r->rec, j->rel);
        if (dir != FS_NONE) {
            graft(&g.store, dir, &s);
            InterlockedIncrement(&g.epoch);
            g.dirty = true;
        }
        ReleaseSRWLockExclusive(&g.lock);
    }
    fs_free(&s);
}

/* Consumes the list. Attribute lookups happen before the write lock is taken. */
static void flush_events(EvList *l)
{
    DirJob jobs[MAX_DIR_JOBS];
    int njobs = 0;
    uint16_t *flags = (uint16_t *)calloc((size_t)(l->n ? l->n : 1), sizeof(uint16_t));
    bool *skip = (bool *)calloc((size_t)(l->n ? l->n : 1), sizeof(bool));

    if (flags && skip) {
        for (int i = 0; i < l->n; i++) {
            const Ev *e = &l->v[i];
            wchar_t full[MAX_PATH];
            bool fits = join_path(g.roots[e->root].path, e->rel, full, MAX_PATH);
            if (is_excluded(full)) { skip[i] = true; continue; }
            if (e->action == FILE_ACTION_ADDED || e->action == FILE_ACTION_RENAMED_NEW_NAME) {
                DWORD a = fits ? GetFileAttributesW(full) : INVALID_FILE_ATTRIBUTES;
                if (a == INVALID_FILE_ATTRIBUTES) skip[i] = true;   /* already gone again */
                else flags[i] = file_watch_flags_from_attrs(a);
            }
        }

        AcquireSRWLockExclusive(&g.lock);
        bool changed = false;
        for (int i = 0; i < l->n; i++) {
            const Ev *e = &l->v[i];
            uint32_t rec;
            if (skip[i] || g.roots[e->root].rec == FS_NONE) continue;
            if (fs_apply_event(&g.store, g.roots[e->root].rec, e->action, e->rel, flags[i], &rec))
                changed = true;
            if (rec != FS_NONE && (flags[i] & FILE_REC_DIR) && njobs < MAX_DIR_JOBS) {
                wchar_t *rel = _wcsdup(e->rel);
                if (rel) jobs[njobs++] = (DirJob){ e->root, rel };
            }
        }
        if (changed) {
            InterlockedIncrement(&g.epoch);
            g.dirty = true;
            compact_if_needed();
        }
        ReleaseSRWLockExclusive(&g.lock);
    }
    free(flags);
    free(skip);
    evl_clear(l);

    /* A directory that appeared (created or moved in) has no events for its contents. */
    for (int i = 0; i < njobs; i++) {
        run_dir_job(&jobs[i]);
        free(jobs[i].rel);
    }
}

static void flush_pending(void)
{
    EvList l = g.pending;
    memset(&g.pending, 0, sizeof(g.pending));
    g.pending_since = 0;
    flush_events(&l);
    evl_free(&l);
}

static void on_watch_event(void *ctx, DWORD action, const wchar_t *rel)
{
    int root = (int)(INT_PTR)ctx;
    if (g.pending.n == 0) g.pending_since = GetTickCount64();
    evl_push(&g.pending, root, action, rel);
    if (g.roots[root].crawling) evl_push(&g.roots[root].replay, root, action, rel);
}

static void drain_watch(int i)
{
    Root *r = &g.roots[i];
    for (;;) {
        int n = file_watch_wait(&r->w, 0, on_watch_event, (void *)(INT_PTR)i);
        if (n > 0) continue;       /* loop re-arms the read before returning */
        if (n == FILE_WATCH_OVERFLOW) { r->need_crawl = true; continue; }
        if (n == FILE_WATCH_ERROR) {
            file_watch_close(&r->w);
            r->watching = false;
            r->need_crawl = true;
        }
        break;
    }
}

static void open_watch(int i)
{
    Root *r = &g.roots[i];
    if (r->watching) return;
    if (file_watch_open(&r->w, r->path, FILE_WATCH_NAMES)) {
        r->watching = true;
        drain_watch(i);   /* arms the first read */
    }
}

/* ---------- crawling ---------- */

static DWORD WINAPI crawl_proc(LPVOID p)
{
    CrawlJob *j = (CrawlJob *)p;
    FileCrawlOpts o = { .cancel = &g.cancel, .files_seen = &g.files_seen,
                        .exclude = g.ex_ptrs, .n_exclude = g.opts.exclude_count };
    fs_init(&j->scratch);
    j->ok = file_crawl_root(&j->scratch, j->path, &o, &j->rec);
    SetEvent(g.done_ev);
    return 0;
}

static void start_crawl(int i)
{
    Root *r = &g.roots[i];
    CrawlJob *j = (CrawlJob *)calloc(1, sizeof(CrawlJob));
    if (!j) return;
    open_watch(i);
    j->root = i;
    wcsncpy(j->path, r->path, MAX_PATH - 1);
    r->need_crawl = false;
    r->crawling = true;
    InterlockedExchange(&g.files_seen, 0);
    InterlockedExchange(&g.crawl_new, r->rec == FS_NONE);
    InterlockedExchange(&g.crawling, 1);
    g.job = j;
    j->thread = CreateThread(NULL, 0, crawl_proc, j, 0, NULL);
    if (!j->thread) {
        r->crawling = false;
        InterlockedExchange(&g.crawling, 0);
        g.job = NULL;
        free(j);
    }
}

static void finish_crawl(void)
{
    CrawlJob *j = g.job;
    Root *r;
    EvList replay = { 0 };

    if (!j) return;
    WaitForSingleObject(j->thread, INFINITE);
    CloseHandle(j->thread);
    g.job = NULL;
    r = &g.roots[j->root];
    r->crawling = false;
    InterlockedExchange(&g.crawling, 0);

    if (j->ok) {
        FILETIME ft;
        GetSystemTimeAsFileTime(&ft);
        AcquireSRWLockExclusive(&g.lock);
        uint32_t nr = fs_append_store(&g.store, &j->scratch, FS_NONE);
        if (nr != FS_NONE) {
            if (r->rec != FS_NONE) fs_mark_subtree_deleted(&g.store, r->rec);
            r->rec = nr;
            g.store.generation++;   /* outstanding search results refer to old ids */
            InterlockedIncrement(&g.epoch);
            compact_if_needed();
        }
        ReleaseSRWLockExclusive(&g.lock);
        r->last_crawl = ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
        replay = r->replay;
        memset(&r->replay, 0, sizeof(r->replay));
        g.dirty = true;
    } else {
        evl_clear(&r->replay);
        if (g.paused) r->need_crawl = true;
    }
    fs_free(&j->scratch);
    free(j);

    if (replay.n) flush_events(&replay);
    evl_free(&replay);
    if (g.dirty) do_save();
}

/* ---------- Everything pause ---------- */

#define EVERYTHING_RECHECK_MS 60000

/* While Everything answers queries we neither crawl nor watch (it already indexes the
 * disk); the store and files.bin are kept for when it goes away. */
static void set_paused(bool paused)
{
    if (paused == g.paused) return;
    g.paused = paused;
    if (paused) {
        InterlockedExchange(&g.cancel, 1);   /* a running crawl aborts; finish_crawl re-queues it */
        for (int i = 0; i < g.n_roots; i++) {
            if (g.roots[i].watching) file_watch_close(&g.roots[i].w);
            g.roots[i].watching = false;
            g.roots[i].need_crawl = false;
        }
        evl_clear(&g.pending);
        g.pending_since = 0;
    } else {
        InterlockedExchange(&g.cancel, 0);
        for (int i = 0; i < g.n_roots; i++) g.roots[i].need_crawl = true;   /* catch up on what changed */
    }
}

/* ---------- thread ---------- */

static DWORD WINAPI indexer_proc(LPVOID unused)
{
    (void)unused;
    load_saved();
    for (int i = 0; i < g.n_roots; i++) {
        g.roots[i].need_crawl = true;
        if (g.roots[i].rec != FS_NONE) open_watch(i);   /* keep a loaded index live straight away */
    }
    g.last_save = GetTickCount64();

    for (;;) {
        set_paused(everything_active());
        if (!g.job && !g.paused) {
            for (int i = 0; i < g.n_roots; i++) {
                if (g.roots[i].need_crawl) { start_crawl(i); break; }
            }
        }

        HANDLE h[2 + FILE_INDEXER_MAX_ROOTS];
        int hr[FILE_INDEXER_MAX_ROOTS];
        int n = 2;
        h[0] = g.stop_ev;
        h[1] = g.done_ev;
        for (int i = 0; i < g.n_roots; i++) {
            if (!g.roots[i].watching) continue;
            hr[n - 2] = i;
            h[n++] = g.roots[i].w.event;
        }

        ULONGLONG now = GetTickCount64();
        DWORD timeout = EVERYTHING_RECHECK_MS;   /* also how often Everything is re-detected */
        if (g.pending.n) {
            ULONGLONG due = g.pending_since + FLUSH_MS;
            timeout = due > now ? (DWORD)(due - now) : 0;
        }
        if (g.dirty && !g.paused) {
            ULONGLONG due = g.last_save + SAVE_MS;
            DWORD t = due > now ? (DWORD)(due - now) : 0;
            if (t < timeout) timeout = t;
        }

        DWORD r = WaitForMultipleObjects((DWORD)n, h, FALSE, timeout);
        if (r == WAIT_OBJECT_0) break;
        if (r == WAIT_OBJECT_0 + 1) finish_crawl();
        else if (r > WAIT_OBJECT_0 + 1 && r < WAIT_OBJECT_0 + (DWORD)n)
            drain_watch(hr[r - WAIT_OBJECT_0 - 2]);
        else if (r == WAIT_FAILED) Sleep(100);

        now = GetTickCount64();
        if (g.pending.n && now >= g.pending_since + FLUSH_MS) flush_pending();
        if (g.dirty && !g.job && now >= g.last_save + SAVE_MS) do_save();
    }

    InterlockedExchange(&g.cancel, 1);
    if (g.job) {
        WaitForSingleObject(g.job->thread, INFINITE);
        CloseHandle(g.job->thread);
        fs_free(&g.job->scratch);
        free(g.job);
        g.job = NULL;
    }
    for (int i = 0; i < g.n_roots; i++) {
        if (g.roots[i].watching) file_watch_close(&g.roots[i].w);
        evl_free(&g.roots[i].replay);
    }
    if (g.pending.n) flush_pending();
    evl_free(&g.pending);
    if (g.dirty) do_save();
    return 0;
}

/* ---------- public API ---------- */

void file_indexer_start(const FileIndexerOpts *opts)
{
    if (g.thread) return;
    g.opts = *opts;
    if (g.opts.root_count == 0)
        g.opts.root_count = file_indexer_fixed_drives(g.opts.roots, FILE_INDEXER_MAX_ROOTS);

    memset(g.roots, 0, sizeof(g.roots));
    g.n_roots = 0;
    for (int i = 0; i < g.opts.root_count && g.n_roots < FILE_INDEXER_MAX_ROOTS; i++) {
        Root *r = &g.roots[g.n_roots];
        norm_root(g.opts.roots[i], r->path);
        if (r->path[0] == L'\0') continue;
        r->rec = FS_NONE;
        g.n_roots++;
    }
    for (int i = 0; i < g.opts.exclude_count; i++) g.ex_ptrs[i] = g.opts.excludes[i];

    AcquireSRWLockExclusive(&g.lock);
    fs_free(&g.store);
    fs_init(&g.store);
    InterlockedIncrement(&g.epoch);
    ReleaseSRWLockExclusive(&g.lock);

    memset(&g.pending, 0, sizeof(g.pending));
    g.job = NULL;
    g.dirty = false;
    InterlockedExchange(&g.cancel, 0);
    InterlockedExchange(&g.crawling, 0);
    g.stop_ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    g.done_ev = CreateEventW(NULL, FALSE, FALSE, NULL);
    g.thread = CreateThread(NULL, 0, indexer_proc, NULL, 0, NULL);
    if (!g.thread) {
        if (g.stop_ev) CloseHandle(g.stop_ev);
        if (g.done_ev) CloseHandle(g.done_ev);
    }
}

void file_indexer_stop(void)
{
    if (!g.thread) return;
    InterlockedExchange(&g.cancel, 1);
    SetEvent(g.stop_ev);
    WaitForSingleObject(g.thread, INFINITE);
    CloseHandle(g.thread);
    CloseHandle(g.stop_ev);
    CloseHandle(g.done_ev);
    g.thread = NULL;
    InterlockedExchange(&g.crawling, 0);

    AcquireSRWLockExclusive(&g.lock);
    fs_free(&g.store);
    fs_init(&g.store);
    InterlockedIncrement(&g.epoch);
    ReleaseSRWLockExclusive(&g.lock);
}

const FileStore *file_indexer_lock_read(uint32_t *epoch_out)
{
    AcquireSRWLockShared(&g.lock);
    if (epoch_out) *epoch_out = (uint32_t)g.epoch;
    return &g.store;
}

void file_indexer_unlock_read(void)
{
    ReleaseSRWLockShared(&g.lock);
}

uint32_t file_indexer_file_count(void)
{
    uint32_t n = g.store.live;
    if (g.crawling && g.crawl_new) n += (uint32_t)g.files_seen;
    return n;
}

bool file_indexer_is_crawling(void)
{
    return g.crawling != 0;
}

void file_indexer_start_from_config(const FrenConfig *cfg)
{
    FileIndexerOpts *o = (FileIndexerOpts *)calloc(1, sizeof(FileIndexerOpts));
    if (!o) return;
    for (int i = 0; i < cfg->file_root_count && i < FILE_INDEXER_MAX_ROOTS; i++)
        wcsncpy(o->roots[o->root_count++], cfg->file_roots[i], MAX_PATH - 1);
    for (int i = 0; i < cfg->file_exclude_count && i < FILE_INDEXER_MAX_EXCLUDES; i++)
        wcsncpy(o->excludes[o->exclude_count++], cfg->file_excludes[i], MAX_PATH - 1);
    file_indexer_start(o);
    free(o);
}
