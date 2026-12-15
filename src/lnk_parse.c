#include "lnk_parse.h"

#include <stdio.h>
#include <string.h>
#include <wchar.h>

bool lnk_parse_arg_exe(const wchar_t *args,
                       const wchar_t *workdir,
                       wchar_t *out, size_t out_cap)
{
    if (out && out_cap > 0) out[0] = L'\0';
    if (!args || !*args || !workdir || !*workdir) return false;
    if (!out || out_cap < 2) return false;

    const wchar_t *p = args;
    while (*p) {
        while (*p == L' ' || *p == L'\t') p++;
        if (!*p) break;

        const wchar_t *tok = p;
        while (*p && *p != L' ' && *p != L'\t') p++;
        size_t tok_len = (size_t)(p - tok);

        /* Strip a single pair of surrounding double-quotes. */
        if (tok_len >= 2 && tok[0] == L'"' && tok[tok_len - 1] == L'"') {
            tok++;
            tok_len -= 2;
        }
        if (tok_len < 5) continue;  /* min: "x.exe" */

        /* Reject tokens with path separators — we only resolve bare names
           against workdir; anything qualified should be left alone. */
        bool has_sep = false;
        for (size_t i = 0; i < tok_len; i++) {
            if (tok[i] == L'\\' || tok[i] == L'/') { has_sep = true; break; }
        }
        if (has_sep) continue;

        const wchar_t *ext = tok + tok_len - 4;
        if (_wcsnicmp(ext, L".exe", 4) != 0) continue;

        int n = _snwprintf(out, out_cap, L"%s\\%.*s",
                           workdir, (int)tok_len, tok);
        if (n <= 0 || (size_t)n >= out_cap) {
            out[0] = L'\0';
            return false;
        }
        return true;
    }
    return false;
}

bool lnk_alt_name(const wchar_t *exe_path, const wchar_t *display_name,
                  wchar_t *out, size_t out_cap)
{
    if (out_cap == 0) return false;
    out[0] = L'\0';
    if (!exe_path || !*exe_path) return false;

    const wchar_t *base = wcsrchr(exe_path, L'\\');
    base = base ? base + 1 : exe_path;
    size_t len = wcslen(base);
    if (len < 5 || _wcsicmp(base + len - 4, L".exe") != 0) return false;
    len -= 4;
    if (len >= out_cap) return false;

    wmemcpy(out, base, len);
    out[len] = L'\0';
    if (display_name && _wcsicmp(out, display_name) == 0) {
        out[0] = L'\0';
        return false;
    }
    return true;
}
