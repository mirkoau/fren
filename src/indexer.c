#include "indexer.h"
#include "steam.h"
#include "icon_util.h"
#include "dir_scan.h"
#include "dedup.h"
#include "installed_apps.h"
#include "uwp_apps.h"
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <objbase.h>
#include <stdio.h>
#include <string.h>

#pragma comment(lib, "version.lib")

static void extract_pe_metadata(const wchar_t *exe_path,
                                wchar_t *company, int company_len,
                                wchar_t *desc, int desc_len)
{
    company[0] = L'\0';
    desc[0] = L'\0';

    const wchar_t *ext = PathFindExtensionW(exe_path);
    if (_wcsicmp(ext, L".exe") != 0 && _wcsicmp(ext, L".dll") != 0 &&
        _wcsicmp(ext, L".msi") != 0)
        return;

    DWORD dummy;
    DWORD size = GetFileVersionInfoSizeW(exe_path, &dummy);
    if (size == 0) return;

    void *buf = malloc(size);
    if (!buf) return;

    if (!GetFileVersionInfoW(exe_path, 0, size, buf)) {
        free(buf);
        return;
    }

    /* Get translation table */
    struct { WORD lang; WORD codepage; } *trans = NULL;
    UINT trans_len = 0;
    VerQueryValueW(buf, L"\\VarFileInfo\\Translation", (void **)&trans, &trans_len);

    /* Try translations, then common fallbacks */
    WORD langs[][2] = { {0, 0}, {0x0409, 0x04B0}, {0x0409, 0x04E4} };
    int nlang = 1;
    if (trans && trans_len >= sizeof(*trans)) {
        langs[0][0] = trans[0].lang;
        langs[0][1] = trans[0].codepage;
    } else {
        nlang = 3;
        langs[0][0] = 0x0409; langs[0][1] = 0x04B0;
    }

    for (int i = 0; i < nlang; i++) {
        wchar_t sub[128];
        void *val = NULL;
        UINT vlen = 0;

        if (company[0] == L'\0') {
            _snwprintf(sub, 128, L"\\StringFileInfo\\%04x%04x\\CompanyName",
                       langs[i][0], langs[i][1]);
            if (VerQueryValueW(buf, sub, &val, &vlen) && vlen > 0)
                wcsncpy(company, (wchar_t *)val, company_len - 1);
        }

        if (desc[0] == L'\0') {
            _snwprintf(sub, 128, L"\\StringFileInfo\\%04x%04x\\FileDescription",
                       langs[i][0], langs[i][1]);
            if (VerQueryValueW(buf, sub, &val, &vlen) && vlen > 0)
                wcsncpy(desc, (wchar_t *)val, desc_len - 1);
        }

        if (company[0] != L'\0' && desc[0] != L'\0') break;
    }

    company[company_len - 1] = L'\0';
    desc[desc_len - 1] = L'\0';
    free(buf);
}

typedef struct {
    Index    *idx;
    DedupSet *dedup;
} ScanCtx;

static void index_add_entry(Index *idx, const wchar_t *name,
                            const wchar_t *path, int type, HICON icon,
                            DedupSet *dedup)
{
    if (idx->count >= MAX_INDEX_ENTRIES) {
        if (icon) DestroyIcon(icon);
        return;
    }
    if (!dedup_try_insert(dedup, path)) {
        if (icon) DestroyIcon(icon);
        return;
    }
    IndexEntry *e = &idx->entries[idx->count];
    memset(e, 0, sizeof(*e));
    wcsncpy(e->name, name, 259);
    e->name[259] = L'\0';
    wcsncpy(e->path, path, MAX_PATH - 1);
    e->path[MAX_PATH - 1] = L'\0';
    e->type = type;
    e->icon = icon;
    idx->count++;
}

static void scan_lnk_file(const wchar_t *lnk_path, Index *idx, DedupSet *dedup)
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

    const wchar_t *filename = wcsrchr(lnk_path, L'\\');
    filename = filename ? filename + 1 : lnk_path;

    wchar_t display_name[260];
    wcsncpy(display_name, filename, 259);
    display_name[259] = L'\0';

    wchar_t *dot = wcsrchr(display_name, L'.');
    if (dot && _wcsicmp(dot, L".lnk") == 0) *dot = L'\0';

    HICON icon = icon_get_for_path(target);
    int count_before = idx->count;

    index_add_entry(idx, display_name, target, INDEX_TYPE_APP, icon, dedup);

    /* Extract PE metadata into the entry we just added (only if one was added). */
    if (idx->count > count_before) {
        IndexEntry *e = &idx->entries[idx->count - 1];
        extract_pe_metadata(target, e->company, 128, e->description, 256);
    }

cleanup:
    ppf->lpVtbl->Release(ppf);
    psl->lpVtbl->Release(psl);
}

static void lnk_scan_cb(const wchar_t *full_path, void *user)
{
    ScanCtx *ctx = (ScanCtx *)user;
    const wchar_t *ext = PathFindExtensionW(full_path);
    if (_wcsicmp(ext, L".lnk") == 0) scan_lnk_file(full_path, ctx->idx, ctx->dedup);
}

static void file_scan_cb(const wchar_t *full_path, void *user)
{
    ScanCtx *ctx = (ScanCtx *)user;
    const wchar_t *name = PathFindFileNameW(full_path);
    HICON icon = icon_get_for_path(full_path);
    int count_before = ctx->idx->count;
    index_add_entry(ctx->idx, name, full_path, INDEX_TYPE_FILE, icon, ctx->dedup);

    if (ctx->idx->count > count_before) {
        IndexEntry *e = &ctx->idx->entries[ctx->idx->count - 1];
        extract_pe_metadata(full_path, e->company, 128, e->description, 256);
    }
}

static void build_index(Indexer *idx)
{
    /* Index is ~17MB — must be heap-allocated, not stack */
    Index *new_index = (Index *)calloc(1, sizeof(Index));
    if (!new_index) return;

    DedupSet *dedup = dedup_create();
    ScanCtx ctx = { .idx = new_index, .dedup = dedup };

    wchar_t start_menu[MAX_PATH];

    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_COMMON_PROGRAMS, NULL, 0, start_menu)))
        dir_scan_recursive(start_menu, -1, lnk_scan_cb, &ctx);

    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_PROGRAMS, NULL, 0, start_menu)))
        dir_scan_recursive(start_menu, -1, lnk_scan_cb, &ctx);

    for (int i = 0; i < idx->config.indexed_dir_count; i++) {
        dir_scan_recursive(idx->config.indexed_directories[i], -1,
                           file_scan_cb, &ctx);
    }

    /* Steam games — auto-indexed when Steam is installed. */
    if (idx->config.index_steam) {
        wchar_t steam_install_path[MAX_PATH];
        if (steam_detect(steam_install_path, MAX_PATH))
            steam_scan_games(new_index, steam_install_path, dedup);
    }

    installed_apps_scan(new_index, dedup);
    uwp_apps_scan(new_index, dedup);

    dedup_destroy(dedup);

    AcquireSRWLockExclusive(&idx->lock);
    for (int i = 0; i < idx->index.count; i++) {
        if (idx->index.entries[i].icon) DestroyIcon(idx->index.entries[i].icon);
    }
    idx->index = *new_index;
    ReleaseSRWLockExclusive(&idx->lock);

    free(new_index);
}

static DWORD WINAPI indexer_thread_proc(LPVOID param)
{
    Indexer *idx = (Indexer *)param;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    while (idx->running) {
        build_index(idx);

        DWORD interval = config_frequency_to_ms(idx->config.index_frequency);
        if (interval == 0) {
            WaitForSingleObject(idx->wake_event, INFINITE);
        } else {
            WaitForSingleObject(idx->wake_event, interval);
        }
        ResetEvent(idx->wake_event);
    }

    CoUninitialize();
    return 0;
}

void indexer_init(Indexer *idx)
{
    memset(idx, 0, sizeof(Indexer));
    InitializeSRWLock(&idx->lock);
    idx->wake_event = CreateEventW(NULL, TRUE, FALSE, NULL);
}

void indexer_start(Indexer *idx, const FrenConfig *cfg)
{
    idx->config = *cfg;
    idx->running = TRUE;
    idx->thread = CreateThread(NULL, 0, indexer_thread_proc, idx, 0, NULL);
}

void indexer_reindex(Indexer *idx) { SetEvent(idx->wake_event); }

void indexer_update_config(Indexer *idx, const FrenConfig *cfg)
{
    idx->config = *cfg;
    SetEvent(idx->wake_event);
}

void indexer_stop(Indexer *idx)
{
    idx->running = FALSE;
    SetEvent(idx->wake_event);
    if (idx->thread) {
        WaitForSingleObject(idx->thread, 5000);
        CloseHandle(idx->thread);
        idx->thread = NULL;
    }
    CloseHandle(idx->wake_event);

    for (int i = 0; i < idx->index.count; i++) {
        if (idx->index.entries[i].icon) DestroyIcon(idx->index.entries[i].icon);
    }
}

const Index *indexer_lock_read(Indexer *idx)
{
    AcquireSRWLockShared(&idx->lock);
    return &idx->index;
}

void indexer_unlock_read(Indexer *idx)
{
    ReleaseSRWLockShared(&idx->lock);
}
