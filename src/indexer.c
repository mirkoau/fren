#include "indexer.h"
#include "steam.h"
#include "icon_util.h"
#include "dir_scan.h"
#include "dedup.h"
#include "installed_apps.h"
#include "uwp_apps.h"
#include "pe_metadata.h"
#include "program_files.h"
#include "lnk_parse.h"
#include "index_cache.h"
#include "segments.h"
#include "system_shortcuts.h"
#include "steam_appinfo.h"
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <objbase.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    Segment  *seg;
    DedupSet *dedup;
} ScanCtx;

static void index_add_entry(Segment *idx, const wchar_t *name,
                            const wchar_t *path, int type, DedupSet *dedup)
{
    /* Apps collapse on display name (within a source here, across sources in
       merge_segments); files keep path-only dedup so same-named files in
       different dirs remain distinct. */
    bool ok = (type == INDEX_TYPE_APP)
        ? dedup_try_insert_named(dedup, path, name)
        : dedup_try_insert(dedup, path);
    if (!ok) return;
    IndexEntry *e = segment_push(idx);
    if (!e) return;
    wcsncpy(e->name, name, 259);
    e->name[259] = L'\0';
    wcsncpy(e->path, path, MAX_PATH - 1);
    e->path[MAX_PATH - 1] = L'\0';
    e->type = type;
}

static void scan_lnk_file(const wchar_t *lnk_path, Segment *idx, DedupSet *dedup)
{
    IShellLinkW *psl = NULL;
    IPersistFile *ppf = NULL;
    HRESULT hr;

    hr = CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER,
                          &IID_IShellLinkW, (void **)&psl);
    if (FAILED(hr)) return;

    hr = psl->lpVtbl->QueryInterface(psl, &IID_IPersistFile, (void **)&ppf);
    if (FAILED(hr)) { psl->lpVtbl->Release(psl); return; }

    hr = ppf->lpVtbl->Load(ppf, lnk_path, STGM_READ);
    if (FAILED(hr)) goto cleanup;

    wchar_t target[MAX_PATH];
    hr = psl->lpVtbl->GetPath(psl, target, MAX_PATH, NULL, SLGP_UNCPRIORITY);
    if (FAILED(hr) || target[0] == L'\0') goto cleanup;

    /* Squirrel apps point GetPath at Update.exe; the real exe lives at
       <workdir>\<exe-from-args>. Capture both so we can pull richer PE
       metadata from the real binary below. INFOTIPSIZE (1024) matches the
       max length the shell uses for shortcut argument strings. */
    wchar_t args[1024]      = L"";
    wchar_t workdir[MAX_PATH] = L"";
    psl->lpVtbl->GetArguments(psl, args, 1024);
    psl->lpVtbl->GetWorkingDirectory(psl, workdir, MAX_PATH);

    const wchar_t *filename = wcsrchr(lnk_path, L'\\');
    filename = filename ? filename + 1 : lnk_path;

    wchar_t display_name[260];
    wcsncpy(display_name, filename, 259);
    display_name[259] = L'\0';

    wchar_t *dot = wcsrchr(display_name, L'.');
    if (dot && _wcsicmp(dot, L".lnk") == 0) *dot = L'\0';

    /* Store the .lnk itself as the launch unit (matching how Windows Start
       Menu / Search activates shortcuts): ShellExecuteW on a .lnk lets the
       shell resolve target + args + working dir + runas. Squirrel-installed
       apps (Discord, GitHub Desktop, classic Slack/Teams, Atom) require this
       — their .lnks invoke Update.exe with --processStart args that get
       dropped if we resolve to the target. Icon comes from the .lnk so
       IconLocation overrides (e.g. Discord's app.ico) are honored too. */
    int count_before = idx->count;

    index_add_entry(idx, display_name, lnk_path, INDEX_TYPE_APP, dedup);

    /* For PE metadata, prefer the real exe over the launch target: Squirrel
       stubs (Update.exe) carry "Squirrel"/"Update" branding instead of the
       app's own CompanyName/FileDescription, which would otherwise pollute
       metadata-string matching. Falls back to the .lnk target if we can't
       resolve a real exe via workdir + args. */
    if (idx->count > count_before) {
        IndexEntry *e = &idx->entries[idx->count - 1];
        wchar_t real_exe[MAX_PATH];
        const wchar_t *meta_path = target;
        if (lnk_parse_arg_exe(args, workdir, real_exe, MAX_PATH)
            && PathFileExistsW(real_exe)) {
            meta_path = real_exe;
        }
        extract_pe_metadata(meta_path, e->company, 128, e->description, 256);
    }

cleanup:
    ppf->lpVtbl->Release(ppf);
    psl->lpVtbl->Release(psl);
}

static void lnk_scan_cb(const wchar_t *full_path, void *user)
{
    ScanCtx *ctx = (ScanCtx *)user;
    const wchar_t *ext = PathFindExtensionW(full_path);
    if (_wcsicmp(ext, L".lnk") == 0) scan_lnk_file(full_path, ctx->seg, ctx->dedup);
}

static void file_scan_cb(const wchar_t *full_path, void *user)
{
    ScanCtx *ctx = (ScanCtx *)user;
    const wchar_t *name = PathFindFileNameW(full_path);
    int count_before = ctx->seg->count;
    index_add_entry(ctx->seg, name, full_path, INDEX_TYPE_FILE, ctx->dedup);

    if (ctx->seg->count > count_before) {
        IndexEntry *e = &ctx->seg->entries[ctx->seg->count - 1];
        extract_pe_metadata(full_path, e->company, 128, e->description, 256);
    }
}

/* Rescan one source into its segment (the segment is emptied first). A
 * disabled source ends up empty. Scanners dedupe within their own source only;
 * cross-source dedup and priority happen in merge_segments. */
static void scan_source(ScanSource src, const FrenConfig *cfg, Segment *seg)
{
    segment_clear(seg);

    DedupSet *dedup = dedup_create();
    if (!dedup) return;
    ScanCtx ctx = { .seg = seg, .dedup = dedup };

    switch (src) {
    case SRC_START_MENU: {
        /* Curated by installers/users: canonical names. */
        wchar_t start_menu[MAX_PATH];
        if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_COMMON_PROGRAMS, NULL, 0, start_menu)))
            dir_scan_recursive(start_menu, -1, lnk_scan_cb, &ctx);
        if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_PROGRAMS, NULL, 0, start_menu)))
            dir_scan_recursive(start_menu, -1, lnk_scan_cb, &ctx);
        break;
    }
    case SRC_INDEXED_DIRS:
        /* User-configured files (file namespace, path-only dedup). */
        for (int i = 0; i < cfg->indexed_dir_count; i++)
            dir_scan_recursive(cfg->indexed_directories[i], -1, file_scan_cb, &ctx);
        break;
    case SRC_STEAM:
        if (cfg->index_steam) {
            wchar_t steam_install_path[MAX_PATH];
            if (steam_detect(steam_install_path, MAX_PATH))
                steam_scan_games(seg, steam_install_path, dedup);
        }
        break;
    case SRC_UWP:
        uwp_apps_scan(seg, dedup);   /* modern Store/system apps, clean names */
        break;
    case SRC_APP_PATHS:
        break;                       /* filled in by task 1.4 */
    case SRC_UNINSTALL:
        installed_apps_scan(seg, dedup);   /* authoritative but noisy */
        break;
    case SRC_PROGRAM_FILES:
        if (cfg->index_program_files) program_files_scan(seg, dedup);   /* catch-all */
        break;
    case SRC_SYSTEM_SHORTCUTS:
        if (cfg->index_system_shortcuts) system_shortcuts_scan(seg, dedup);
        break;
    default:
        break;
    }

    dedup_destroy(dedup);
}

/* Rescan every source, merge by priority, swap the result in. */
static void build_index(Indexer *idx, const FrenConfig *cfg, Segment segs[SRC_COUNT])
{
    if (cfg->index_steam) steam_appinfo_prewarm();

    for (int s = 0; s < SRC_COUNT; s++)
        scan_source((ScanSource)s, cfg, &segs[s]);

    Index *new_index = merge_segments(segs);
    if (!new_index) return;

    /* Quit arrived mid-build: indexer_stop may already have given up waiting
       and be tearing down, so don't swap into shared state. */
    if (!idx->running) {
        free(new_index);
        return;
    }

    /* Invariant: a reader only obtains an Index* via indexer_lock_read and must
       not keep it past indexer_unlock_read, so once the exclusive lock is
       released `old` is unreachable and can be freed without the lock. */
    AcquireSRWLockExclusive(&idx->lock);
    Index *old = idx->index;
    idx->index = new_index;
    HWND notify_hwnd = idx->notify_hwnd;
    UINT notify_msg  = idx->notify_msg;
    ReleaseSRWLockExclusive(&idx->lock);

    free(old);

    if (notify_hwnd) PostMessageW(notify_hwnd, notify_msg, 0, 0);
}

static DWORD WINAPI indexer_thread_proc(LPVOID param)
{
    Indexer *idx = (Indexer *)param;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    /* Private per-build snapshot so a Settings change mid-build can't tear the
     * directory list under the scanners. Heap: FrenConfig is ~33KB. */
    FrenConfig *cfg = (FrenConfig *)malloc(sizeof(FrenConfig));
    if (!cfg) { CoUninitialize(); return 0; }

    /* Per-source results live across builds so a single source can later be
     * rescanned without touching the others. */
    Segment segs[SRC_COUNT];
    for (int s = 0; s < SRC_COUNT; s++) segment_init(&segs[s]);

    while (idx->running) {
        AcquireSRWLockShared(&idx->config_lock);
        *cfg = idx->config;
        ReleaseSRWLockShared(&idx->config_lock);

        build_index(idx, cfg, segs);
        if (!idx->running) break;
        /* Persist the freshly-swapped index so the next cold start has full
           results before this rebuild finishes. Reads idx->index between
           builds on this thread only (no concurrent writer), so no lock. */
        index_cache_save(idx->index);

        DWORD interval = config_frequency_to_ms(cfg->index_frequency);
        if (interval == 0) {
            WaitForSingleObject(idx->wake_event, INFINITE);
        } else {
            WaitForSingleObject(idx->wake_event, interval);
        }
        ResetEvent(idx->wake_event);
    }

    for (int s = 0; s < SRC_COUNT; s++) segment_free(&segs[s]);
    free(cfg);
    CoUninitialize();
    return 0;
}

void indexer_init(Indexer *idx)
{
    memset(idx, 0, sizeof(Indexer));
    idx->index = (Index *)calloc(1, sizeof(Index));
    InitializeSRWLock(&idx->lock);
    InitializeSRWLock(&idx->config_lock);
    idx->wake_event = CreateEventW(NULL, TRUE, FALSE, NULL);
}

void indexer_start(Indexer *idx, const FrenConfig *cfg)
{
    idx->config = *cfg;
    /* Load last session's snapshot synchronously (the UI extracts icons
       lazily) so the first Alt+Space searches real data before the
       background thread's first build lands. Safe without the lock: the thread
       isn't running yet. Fail-soft to an empty index on missing/corrupt. */
    index_cache_load(idx->index);
    idx->running = TRUE;
    idx->thread = CreateThread(NULL, 0, indexer_thread_proc, idx, 0, NULL);
}

void indexer_reindex(Indexer *idx) { SetEvent(idx->wake_event); }

void indexer_update_config(Indexer *idx, const FrenConfig *cfg)
{
    AcquireSRWLockExclusive(&idx->config_lock);
    idx->config = *cfg;
    ReleaseSRWLockExclusive(&idx->config_lock);
    SetEvent(idx->wake_event);
}

void indexer_set_notify(Indexer *idx, HWND hwnd, UINT msg)
{
    AcquireSRWLockExclusive(&idx->lock);
    idx->notify_hwnd = hwnd;
    idx->notify_msg  = msg;
    ReleaseSRWLockExclusive(&idx->lock);
}

void indexer_stop(Indexer *idx)
{
    idx->running = FALSE;
    SetEvent(idx->wake_event);
    if (idx->thread) {
        DWORD wait = WaitForSingleObject(idx->thread, 5000);
        CloseHandle(idx->thread);
        idx->thread = NULL;
        /* A build that outlives the timeout still touches the wake event and the
           index; leave both for process exit to reclaim rather than freeing them
           out from under the running thread. */
        if (wait != WAIT_OBJECT_0) return;
    }
    CloseHandle(idx->wake_event);
    free(idx->index);
    idx->index = NULL;
}

const Index *indexer_lock_read(Indexer *idx)
{
    AcquireSRWLockShared(&idx->lock);
    return idx->index;
}

void indexer_unlock_read(Indexer *idx)
{
    ReleaseSRWLockShared(&idx->lock);
}
