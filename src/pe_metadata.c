#include "pe_metadata.h"
#include <shlwapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

#pragma comment(lib, "version.lib")

/* `val` points into the exe's version resource: a malformed one needn't be
 * NUL-terminated, so never read past the `vlen` chars it declares. */
static void copy_value(wchar_t *dst, int cap, const wchar_t *val, UINT vlen)
{
    size_t n = wcsnlen(val, vlen < (UINT)cap ? vlen : (size_t)cap - 1);
    wmemcpy(dst, val, n);
    dst[n] = L'\0';
}

void extract_pe_metadata(const wchar_t *exe_path,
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
                copy_value(company, company_len, (const wchar_t *)val, vlen);
        }

        if (desc[0] == L'\0') {
            _snwprintf(sub, 128, L"\\StringFileInfo\\%04x%04x\\FileDescription",
                       langs[i][0], langs[i][1]);
            if (VerQueryValueW(buf, sub, &val, &vlen) && vlen > 0)
                copy_value(desc, desc_len, (const wchar_t *)val, vlen);
        }

        if (company[0] != L'\0' && desc[0] != L'\0') break;
    }

    free(buf);
}
