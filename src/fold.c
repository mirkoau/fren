#include "fold.h"
#include <wctype.h>

/* Fold a character to a lowercase, accent-stripped base so accent-insensitive
 * queries match. Covers the Latin-1 Supplement accented letters; everything else
 * falls back to towlower. Code points are numeric so this is independent of the
 * source file's encoding. AE/sharp-s fold to a single cell (a/s) rather than
 * expanding, which would change string length. */
wchar_t fold_char(wchar_t c)
{
    switch (c) {
        case 0x00C0: case 0x00C1: case 0x00C2: case 0x00C3: case 0x00C4: case 0x00C5: case 0x00C6:
        case 0x00E0: case 0x00E1: case 0x00E2: case 0x00E3: case 0x00E4: case 0x00E5: case 0x00E6:
            return L'a';
        case 0x00C7: case 0x00E7:
            return L'c';
        case 0x00C8: case 0x00C9: case 0x00CA: case 0x00CB:
        case 0x00E8: case 0x00E9: case 0x00EA: case 0x00EB:
            return L'e';
        case 0x00CC: case 0x00CD: case 0x00CE: case 0x00CF:
        case 0x00EC: case 0x00ED: case 0x00EE: case 0x00EF:
            return L'i';
        case 0x00D0: case 0x00F0:
            return L'd';
        case 0x00D1: case 0x00F1:
            return L'n';
        case 0x00D2: case 0x00D3: case 0x00D4: case 0x00D5: case 0x00D6: case 0x00D8:
        case 0x00F2: case 0x00F3: case 0x00F4: case 0x00F5: case 0x00F6: case 0x00F8:
            return L'o';
        case 0x00D9: case 0x00DA: case 0x00DB: case 0x00DC:
        case 0x00F9: case 0x00FA: case 0x00FB: case 0x00FC:
            return L'u';
        case 0x00DD: case 0x00FD: case 0x00FF:
            return L'y';
        case 0x00DF:
            return L's';
        default:
            return (wchar_t)towlower(c);
    }
}

void fold_chars(wchar_t *dst, const wchar_t *src, int len)
{
    for (int i = 0; i < len; i++) dst[i] = fold_char(src[i]);
}
