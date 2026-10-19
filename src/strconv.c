#include "strconv.h"

#include <windows.h>
#include <stdlib.h>

char *utf8_from_wide(const wchar_t *w)
{
    int len = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    if (len <= 0) return NULL;
    char *buf = (char *)malloc(len);
    if (!buf) return NULL;
    WideCharToMultiByte(CP_UTF8, 0, w, -1, buf, len, NULL, NULL);
    return buf;
}

bool wide_from_utf8_exact(const char *s, wchar_t *out, int cch)
{
    if (cch <= 0) return false;
    if (s && MultiByteToWideChar(CP_UTF8, 0, s, -1, out, cch) > 0) return true;
    out[0] = L'\0';   /* the failed call may have left partial output */
    return false;
}

void wide_from_utf8_buf(const char *s, wchar_t *out, int cch)
{
    /* exact() empties `out` on any failure, so the bail-outs below are safe. */
    if (cch <= 0 || wide_from_utf8_exact(s, out, cch) || !s) return;

    /* Too long for `out`: convert in full, then keep what fits. */
    int len = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (len <= 0) return;
    wchar_t *tmp = (wchar_t *)malloc(len * sizeof(wchar_t));
    if (!tmp) return;
    MultiByteToWideChar(CP_UTF8, 0, s, -1, tmp, len);

    int n = cch - 1;
    if (n > 0 && IS_HIGH_SURROGATE(tmp[n - 1])) n--;
    wmemcpy(out, tmp, n);
    out[n] = L'\0';
    free(tmp);
}
