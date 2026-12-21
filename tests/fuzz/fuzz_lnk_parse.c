#include "fuzz.h"
#include "lnk_parse.h"
#include <wchar.h>

/* Input: UTF-16 text, split at the first '|' into two exact-size heap strings. */
static wchar_t *dup_n(const uint8_t *p, size_t chars)
{
    wchar_t *s = (wchar_t *)malloc((chars + 1) * sizeof(wchar_t));
    CHECK(s != NULL);
    if (chars) memcpy(s, p, chars * sizeof(wchar_t));
    s[chars] = L'\0';
    return s;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    size_t chars = size / 2, cut = 0;
    while (cut < chars && !(data[cut * 2] == '|' && data[cut * 2 + 1] == 0)) cut++;
    wchar_t *a = dup_n(data, cut);
    wchar_t *b = cut < chars ? dup_n(data + (cut + 1) * 2, chars - cut - 1) : dup_n(data, 0);

    static const size_t caps[] = { 1, 2, 12, 260 };
    for (size_t i = 0; i < sizeof(caps) / sizeof(caps[0]); i++) {
        size_t cap = caps[i];
        wchar_t *out = (wchar_t *)malloc(cap * sizeof(wchar_t));   /* exact, so ASan sees any overrun */
        CHECK(out != NULL);

        bool ok = lnk_parse_arg_exe(a, b, out, cap);
        size_t n = wcsnlen(out, cap);
        CHECK(n < cap && ok == (n > 0));
        if (ok) {
            /* <workdir>\<bare name>.exe, the name taken from the arguments */
            size_t wd = wcslen(b);
            CHECK(n >= wd + 6 && wcsncmp(out, b, wd) == 0 && out[wd] == L'\\');
            CHECK(_wcsicmp(out + n - 4, L".exe") == 0);
            CHECK(!wcspbrk(out + wd + 1, L"\\/") && wcsstr(a, out + wd + 1));
        }

        ok = lnk_alt_name(a, b, out, cap);
        n = wcsnlen(out, cap);
        CHECK(n < cap && ok == (n > 0));
        if (ok) CHECK(!wcschr(out, L'\\') && _wcsicmp(out, b) != 0 && wcsstr(a, out));
        free(out);
    }
    free(a);
    free(b);
    return 0;
}
