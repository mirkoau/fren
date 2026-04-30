#include "icon_util.h"

#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <commoncontrols.h>

#ifndef SHIL_EXTRALARGE
#define SHIL_EXTRALARGE 2
#endif

/* Pull a 48x48 HICON for `path` from the shell image list.
 * Falls back to the 32x32 large icon. */
HICON icon_get_for_path(const wchar_t *path)
{
    SHFILEINFOW sfi = {0};
    if (!SHGetFileInfoW(path, 0, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX))
        return NULL;

    IImageList *piml = NULL;
    HRESULT hr = SHGetImageList(SHIL_EXTRALARGE, &IID_IImageList, (void **)&piml);
    if (SUCCEEDED(hr) && piml) {
        HICON icon = NULL;
        piml->lpVtbl->GetIcon(piml, sfi.iIcon, ILD_TRANSPARENT, &icon);
        piml->lpVtbl->Release(piml);
        if (icon) return icon;
    }

    sfi.hIcon = NULL;
    SHGetFileInfoW(path, 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_LARGEICON);
    return sfi.hIcon;
}
