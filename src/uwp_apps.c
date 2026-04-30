#include "uwp_apps.h"
#include "dedup.h"
#include <string.h>
#include <wchar.h>

#include <shlobj.h>
#include <shobjidl.h>
#include <objbase.h>
#include <initguid.h>
#include <knownfolders.h>

bool uwp_is_parsing_name(const wchar_t *parsing_name)
{
    if (!parsing_name || !*parsing_name) return false;
    return wcschr(parsing_name, L'!') != NULL;
}

void uwp_build_launch_uri(const wchar_t *parsing_name,
                          wchar_t *out, size_t out_cap)
{
    if (!out || out_cap == 0) return;
    out[0] = L'\0';
    if (!parsing_name) return;
    _snwprintf(out, out_cap, L"shell:AppsFolder\\%s", parsing_name);
    out[out_cap - 1] = L'\0';
}

static HICON hbitmap_to_hicon(HBITMAP hbm)
{
    if (!hbm) return NULL;
    BITMAP bm;
    if (!GetObjectW(hbm, sizeof(bm), &bm)) return NULL;

    HBITMAP mask = CreateBitmap(bm.bmWidth, bm.bmHeight, 1, 1, NULL);
    if (!mask) return NULL;

    ICONINFO ii = {
        .fIcon    = TRUE,
        .xHotspot = 0,
        .yHotspot = 0,
        .hbmMask  = mask,
        .hbmColor = hbm,
    };
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(mask);
    return icon;
}

static void add_uwp_entry(Index *idx, const wchar_t *display_name,
                          const wchar_t *parsing_name, HICON icon,
                          DedupSet *dedup)
{
    if (idx->count >= MAX_INDEX_ENTRIES) {
        if (icon) DestroyIcon(icon);
        return;
    }

    wchar_t uri[MAX_PATH];
    uwp_build_launch_uri(parsing_name, uri, MAX_PATH);

    if (!dedup_try_insert_named(dedup, uri, display_name)) {
        if (icon) DestroyIcon(icon);
        return;
    }

    IndexEntry *e = &idx->entries[idx->count];
    memset(e, 0, sizeof(*e));
    wcsncpy(e->name, display_name, 259);
    e->name[259] = L'\0';
    wcsncpy(e->path, uri, MAX_PATH - 1);
    e->path[MAX_PATH - 1] = L'\0';
    e->type = INDEX_TYPE_APP;
    e->icon = icon;
    idx->count++;
}

void uwp_apps_scan(Index *idx, struct DedupSet *dedup)
{
    IShellItem *apps_folder = NULL;
    IEnumShellItems *enumer = NULL;

    HRESULT hr = SHGetKnownFolderItem(&FOLDERID_AppsFolder, KF_FLAG_DEFAULT,
                                      NULL, &IID_IShellItem,
                                      (void **)&apps_folder);
    if (FAILED(hr)) return;

    hr = apps_folder->lpVtbl->BindToHandler(apps_folder, NULL, &BHID_EnumItems,
                                            &IID_IEnumShellItems,
                                            (void **)&enumer);
    if (FAILED(hr)) goto cleanup_apps;

    IShellItem *child = NULL;
    while (enumer->lpVtbl->Next(enumer, 1, &child, NULL) == S_OK) {
        LPWSTR parsing = NULL, display = NULL;
        SFGAOF attrs = 0;
        HICON icon = NULL;
        IShellItemImageFactory *fac = NULL;

        hr = child->lpVtbl->GetAttributes(child, SFGAO_HIDDEN, &attrs);
        if (SUCCEEDED(hr) && (attrs & SFGAO_HIDDEN)) goto next;

        hr = child->lpVtbl->GetDisplayName(child,
                                           SIGDN_PARENTRELATIVEPARSING,
                                           &parsing);
        if (FAILED(hr) || !parsing) goto next;
        if (!uwp_is_parsing_name(parsing)) goto next;

        hr = child->lpVtbl->GetDisplayName(child, SIGDN_NORMALDISPLAY, &display);
        if (FAILED(hr) || !display) goto next;

        hr = child->lpVtbl->QueryInterface(child, &IID_IShellItemImageFactory,
                                           (void **)&fac);
        if (SUCCEEDED(hr) && fac) {
            HBITMAP hbmp = NULL;
            SIZE size = { 48, 48 };
            hr = fac->lpVtbl->GetImage(fac, size,
                                       SIIGBF_BIGGERSIZEOK | SIIGBF_ICONONLY,
                                       &hbmp);
            if (SUCCEEDED(hr) && hbmp) {
                icon = hbitmap_to_hicon(hbmp);
                DeleteObject(hbmp);
            }
            fac->lpVtbl->Release(fac);
        }

        add_uwp_entry(idx, display, parsing, icon, dedup);

    next:
        if (parsing) CoTaskMemFree(parsing);
        if (display) CoTaskMemFree(display);
        child->lpVtbl->Release(child);
        child = NULL;
    }

    enumer->lpVtbl->Release(enumer);

cleanup_apps:
    apps_folder->lpVtbl->Release(apps_folder);
}
