#include "fuzz.h"
#include "steam.h"
#include "strconv.h"

#define MAX_LIBS 16

/* Writes `s` as a quoted VDF string (backslash and quote escaped). */
static size_t put_quoted(char *out, const char *s)
{
    size_t n = 0;
    out[n++] = '"';
    for (; *s; s++) {
        if (*s == '\\' || *s == '"') out[n++] = '\\';
        out[n++] = *s;
    }
    out[n++] = '"';
    return n;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static SteamLibrary libs[MAX_LIBS], again[MAX_LIBS];
    int n = steam_parse_library_folders((const char *)data, size, libs, MAX_LIBS);
    CHECK(n >= 0 && n <= MAX_LIBS);

    static char text[MAX_LIBS * (MAX_PATH * 6 + 16)];
    size_t len = 0;
    for (int i = 0; i < n; i++) {
        size_t l = wcsnlen(libs[i].path, MAX_PATH);
        CHECK(l > 0 && l < MAX_PATH && libs[i].path[l - 1] != L'\\');
        for (int k = 0; k < i; k++) CHECK(_wcsicmp(libs[i].path, libs[k].path) != 0);
        char *u = utf8_from_wide(libs[i].path);
        CHECK(u != NULL);
        memcpy(text + len, "\"path\" ", 7);
        len += 7;
        len += put_quoted(text + len, u);
        text[len++] = '\n';
        free(u);
    }
    CHECK(steam_parse_library_folders(text, len, again, MAX_LIBS) == n);
    for (int i = 0; i < n; i++) CHECK(wcscmp(libs[i].path, again[i].path) == 0);

    unsigned appid;
    wchar_t name[260], dir[MAX_PATH];
    bool ok = steam_parse_manifest((const char *)data, size, &appid, name, 260, dir, MAX_PATH);
    CHECK(wcsnlen(name, 260) < 260 && wcsnlen(dir, MAX_PATH) < MAX_PATH);
    if (ok) CHECK(appid != 0 && name[0]);
    return 0;
}
