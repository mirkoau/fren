#include "file_crawl.h"
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define CRAWL_MAX_PATH 32000
#define PROGRESS_BATCH 256

typedef struct StackItem {
    uint32_t  rec;
    wchar_t  *path;     /* absolute, no \\?\ prefix, no trailing backslash */
} StackItem;

typedef struct Job {
    wchar_t   *path;
    wchar_t    name[MAX_PATH];
    uint16_t   flags;
    FileStore  store;
    bool       ok;
} Job;

typedef struct Pool {
    Job                 *jobs;
    int                  n_jobs;
    volatile LONG        next;
    const FileCrawlOpts *opts;
} Pool;

bool file_crawl_skip_name(const wchar_t *name, const wchar_t *parent_name)
{
    if (_wcsicmp(name, L"$Recycle.Bin") == 0) return true;
    if (_wcsicmp(name, L"System Volume Information") == 0) return true;
    if (_wcsicmp(name, L"node_modules") == 0) return true;   /* packages, not the user's files */
    if (parent_name && _wcsicmp(parent_name, L"Windows") == 0 &&
        (_wcsicmp(name, L"WinSxS") == 0 || _wcsicmp(name, L"Installer") == 0))
        return true;
    return false;
}

bool file_crawl_skip_path(const wchar_t *path)
{
    for (const wchar_t *p = wcschr(path, L'\\'); p; p = wcschr(p, L'\\')) {
        p++;
        if (_wcsnicmp(p, L"node_modules", 12) == 0 && (p[12] == L'\\' || p[12] == L'\0')) return true;
    }
    return false;
}

static bool is_cancelled(const FileCrawlOpts *o)
{
    return o && o->cancel && *o->cancel != 0;
}

static bool is_excluded(const FileCrawlOpts *o, const wchar_t *path)
{
    if (!o) return false;
    size_t plen = wcslen(path);
    for (int i = 0; i < o->n_exclude; i++) {
        size_t elen = wcslen(o->exclude[i]);
        while (elen > 0 && o->exclude[i][elen - 1] == L'\\') elen--;
        if (elen == plen && _wcsnicmp(o->exclude[i], path, plen) == 0) return true;
    }
    return false;
}

/* \\?\C:\dir\* for C:\dir; \\?\UNC\srv\share\* for \\srv\share. */
static wchar_t *make_pattern(const wchar_t *path)
{
    size_t n = wcslen(path);
    wchar_t *p = (wchar_t *)malloc((n + 16) * sizeof(wchar_t));
    if (!p) return NULL;
    if (path[0] == L'\\' && path[1] == L'\\')
        swprintf(p, n + 16, L"\\\\?\\UNC\\%ls\\*", path + 2);
    else
        swprintf(p, n + 16, L"\\\\?\\%ls\\*", path);
    return p;
}

static bool is_descendable_dir(const WIN32_FIND_DATAW *fd)
{
    if (!(fd->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
    if (fd->dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
        /* Only junctions/symlinks risk cycles; cloud placeholders are real trees. */
        if (fd->dwReserved0 == IO_REPARSE_TAG_MOUNT_POINT ||
            fd->dwReserved0 == IO_REPARSE_TAG_SYMLINK)
            return false;
    }
    return true;
}

static uint16_t flags_from_attrs(DWORD a)
{
    uint16_t f = 0;
    if (a & FILE_ATTRIBUTE_DIRECTORY) f |= FILE_REC_DIR;
    if (a & FILE_ATTRIBUTE_HIDDEN)    f |= FILE_REC_HIDDEN;
    if (a & FILE_ATTRIBUTE_SYSTEM)    f |= FILE_REC_SYSTEM;
    return f;
}

typedef struct Progress {
    const FileCrawlOpts *opts;
    LONG                 pending;
} Progress;

static void progress_bump(Progress *p)
{
    if (!p->opts || !p->opts->files_seen) return;
    if (++p->pending >= PROGRESS_BATCH) {
        InterlockedAdd(p->opts->files_seen, p->pending);
        p->pending = 0;
    }
}

static void progress_flush(Progress *p)
{
    if (p->opts && p->opts->files_seen && p->pending) {
        InterlockedAdd(p->opts->files_seen, p->pending);
        p->pending = 0;
    }
}

/* Enumerates one directory. Files are added to the store; sub-directories are added
 * and (if descendable) pushed on the stack. */
static bool crawl_dir(FileStore *fs, uint32_t rec, const wchar_t *path, const FileCrawlOpts *opts,
                      Progress *prog, StackItem **stack, int *sp, int *scap,
                      void (*on_subdir)(void *, const WIN32_FIND_DATAW *, const wchar_t *), void *ctx)
{
    wchar_t *pattern = make_pattern(path);
    if (!pattern) return false;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW(pattern, FindExInfoBasic, &fd, FindExSearchNameMatch, NULL,
                                FIND_FIRST_EX_LARGE_FETCH);
    free(pattern);
    if (h == INVALID_HANDLE_VALUE) return false;

    size_t plen = wcslen(path);
    wchar_t pname[MAX_PATH];
    fs_name(fs, rec, pname, MAX_PATH);

    do {
        const wchar_t *nm = fd.cFileName;
        if (nm[0] == L'.' && (nm[1] == L'\0' || (nm[1] == L'.' && nm[2] == L'\0'))) continue;
        int nlen = (int)wcslen(nm);
        bool dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;

        wchar_t *child_path = NULL;
        if (dir) {
            if (file_crawl_skip_name(nm, pname)) continue;
            if (plen + 1 + (size_t)nlen > CRAWL_MAX_PATH) continue;
            child_path = (wchar_t *)malloc((plen + 2 + (size_t)nlen) * sizeof(wchar_t));
            if (!child_path) continue;
            memcpy(child_path, path, plen * sizeof(wchar_t));
            child_path[plen] = L'\\';
            memcpy(child_path + plen + 1, nm, ((size_t)nlen + 1) * sizeof(wchar_t));
            if (is_excluded(opts, child_path)) { free(child_path); continue; }
        }

        bool descend = dir && is_descendable_dir(&fd);
        if (on_subdir && descend) {
            /* Top level: hand the dir to a job instead of descending here. */
            on_subdir(ctx, &fd, child_path);
            child_path = NULL;
            progress_bump(prog);
            continue;
        }

        uint32_t id = fs_add(fs, rec, nm, nlen, flags_from_attrs(fd.dwFileAttributes));
        progress_bump(prog);
        if (id == FS_NONE) { free(child_path); continue; }
        if (descend) {
            if (*sp == *scap) {
                int ncap = *scap ? *scap * 2 : 64;
                StackItem *ns = (StackItem *)realloc(*stack, (size_t)ncap * sizeof(StackItem));
                if (!ns) { free(child_path); continue; }
                *stack = ns;
                *scap = ncap;
            }
            (*stack)[(*sp)++] = (StackItem){ id, child_path };
        } else {
            free(child_path);
        }
    } while (FindNextFileW(h, &fd) && !is_cancelled(opts));

    FindClose(h);
    return true;
}

static bool crawl_tree(FileStore *fs, uint32_t rec, const wchar_t *path, const FileCrawlOpts *opts,
                       Progress *prog)
{
    StackItem *stack = NULL;
    int sp = 0, scap = 0;
    wchar_t *first = _wcsdup(path);
    if (!first) return false;
    stack = (StackItem *)malloc(64 * sizeof(StackItem));
    if (!stack) { free(first); return false; }
    scap = 64;
    stack[sp++] = (StackItem){ rec, first };

    bool cancelled = false;
    while (sp > 0) {
        StackItem it = stack[--sp];
        if (is_cancelled(opts)) { cancelled = true; free(it.path); continue; }
        crawl_dir(fs, it.rec, it.path, opts, prog, &stack, &sp, &scap, NULL, NULL);
        free(it.path);
    }
    free(stack);
    progress_flush(prog);
    return !cancelled;
}

bool file_crawl_subtree(FileStore *store, uint32_t dir_rec, const wchar_t *dir_path,
                        const FileCrawlOpts *opts)
{
    if (dir_rec >= store->count) return false;
    Progress prog = { opts, 0 };
    return crawl_tree(store, dir_rec, dir_path, opts, &prog);
}

static DWORD WINAPI job_thread(LPVOID arg)
{
    Pool *pool = (Pool *)arg;
    Progress prog = { pool->opts, 0 };
    for (;;) {
        LONG i = InterlockedIncrement(&pool->next) - 1;
        if (i >= pool->n_jobs || is_cancelled(pool->opts)) break;
        Job *j = &pool->jobs[i];
        fs_init(&j->store);
        uint32_t r = fs_add(&j->store, FS_NONE, j->name, (int)wcslen(j->name), j->flags);
        j->ok = r != FS_NONE && crawl_tree(&j->store, r, j->path, pool->opts, &prog);
    }
    progress_flush(&prog);
    return 0;
}

typedef struct TopCtx {
    Job *jobs;
    int  n, cap;
} TopCtx;

static void on_top_subdir(void *vctx, const WIN32_FIND_DATAW *fd, const wchar_t *path)
{
    TopCtx *c = (TopCtx *)vctx;
    if (c->n == c->cap) {
        int ncap = c->cap ? c->cap * 2 : 32;
        Job *nj = (Job *)realloc(c->jobs, (size_t)ncap * sizeof(Job));
        if (!nj) { free((void *)path); return; }
        c->jobs = nj;
        c->cap = ncap;
    }
    Job *j = &c->jobs[c->n++];
    memset(j, 0, sizeof(*j));
    j->path = (wchar_t *)path;   /* ownership transferred */
    wcsncpy(j->name, fd->cFileName, MAX_PATH - 1);
    j->flags = flags_from_attrs(fd->dwFileAttributes);
}

static wchar_t *normalize_root(const wchar_t *root, wchar_t **base_out)
{
    const wchar_t *r = root;
    wchar_t *name;
    if (wcsncmp(r, L"\\\\?\\UNC\\", 8) == 0) {
        size_t n = wcslen(r + 8);
        name = (wchar_t *)malloc((n + 4) * sizeof(wchar_t));
        if (!name) return NULL;
        swprintf(name, n + 4, L"\\\\%ls", r + 8);
    } else {
        if (wcsncmp(r, L"\\\\?\\", 4) == 0) r += 4;
        name = _wcsdup(r);
        if (!name) return NULL;
    }
    size_t n = wcslen(name);
    while (n > 0 && name[n - 1] == L'\\') name[--n] = L'\0';
    wchar_t *base = _wcsdup(name);
    if (!base) { free(name); return NULL; }
    if (n == 2 && name[1] == L':') {      /* drive root keeps its trailing backslash */
        wchar_t *grown = (wchar_t *)realloc(name, 4 * sizeof(wchar_t));
        if (!grown) { free(name); free(base); return NULL; }
        name = grown;
        name[2] = L'\\';
        name[3] = L'\0';
    }
    *base_out = base;
    return name;
}

bool file_crawl_root(FileStore *store, const wchar_t *root, const FileCrawlOpts *opts,
                     uint32_t *root_rec_out)
{
    bool ok = false;
    wchar_t *base = NULL;
    wchar_t *name = normalize_root(root, &base);
    TopCtx top = { 0 };
    Pool pool = { 0 };
    HANDLE threads[8] = { 0 };
    int nthreads = 0;
    Progress prog = { opts, 0 };

    if (!name) return false;

    uint32_t root_rec = fs_add(store, FS_NONE, name, (int)wcslen(name), FILE_REC_DIR);
    if (root_rec == FS_NONE) goto cleanup;
    if (root_rec_out) *root_rec_out = root_rec;

    StackItem *dummy = NULL;
    int dsp = 0, dcap = 0;
    if (!crawl_dir(store, root_rec, base, opts, &prog, &dummy, &dsp, &dcap, on_top_subdir, &top))
        goto cleanup;
    free(dummy);
    progress_flush(&prog);

    pool.jobs = top.jobs;
    pool.n_jobs = top.n;
    pool.opts = opts;
    {
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        int want = (opts && opts->threads > 0) ? opts->threads : 4;
        if (!(opts && opts->threads > 0) && (int)si.dwNumberOfProcessors < want)
            want = (int)si.dwNumberOfProcessors;
        if (want > 8) want = 8;
        if (want > top.n) want = top.n;
        for (int i = 0; i < want; i++) {
            threads[nthreads] = CreateThread(NULL, 0, job_thread, &pool, 0, NULL);
            if (threads[nthreads]) nthreads++;
        }
        if (nthreads == 0 && top.n > 0) job_thread(&pool);   /* thread creation failed */
        if (nthreads > 0) WaitForMultipleObjects((DWORD)nthreads, threads, TRUE, INFINITE);
        for (int i = 0; i < nthreads; i++) CloseHandle(threads[i]);
    }

    ok = !is_cancelled(opts);
    for (int i = 0; i < top.n; i++) {
        Job *j = &top.jobs[i];
        if (ok && j->ok) fs_append_store(store, &j->store, root_rec);
        fs_free(&j->store);   /* now, or everything is in memory twice */
    }
    fs_trim(store);

cleanup:
    for (int i = 0; i < top.n; i++) {
        fs_free(&top.jobs[i].store);
        free(top.jobs[i].path);
    }
    free(top.jobs);
    free(name);
    free(base);
    return ok;
}
