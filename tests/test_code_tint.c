#include <stdio.h>
#include <string.h>
#include "code_tint.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { printf("  FAIL: %s (line %d)\n", msg, __LINE__); fails++; } \
} while(0)

/* `want` has a letter per byte: . plain, k keyword, s string, c comment, n number, f function, v name. */
static int tint(const wchar_t *path, int *state, const char *line, const char *want)
{
    uint8_t cls[256];
    char got[257];
    int n = (int)strlen(line);
    code_tint_line(path, line, n, state, cls);
    for (int i = 0; i < n; i++) got[i] = cls[i] < 7 ? ".kscnfv"[cls[i]] : '?';
    got[n] = 0;
    if (!strcmp(got, want)) return 1;
    printf("    %s\n    %s\n    %s\n", line, got, want);
    return 0;
}

int test_code_tint_run(void)
{
    int fails = 0, st = 0;
    printf("[code_tint]\n");
    ASSERT(tint(L"a.c", &st, "return f(x, \"a\\\"b\", 0x1F); // hi",
                             "kkkkkk.f....ssssss..nnnn...ccccc"), "C");
    ASSERT(tint(L"a.c", &st, "a /* b", "..cccc") && st && tint(L"a.c", &st, "c */ int", "cccc.kkk") && !st, "a comment over lines");
    ASSERT(tint(L"b.PY", &st, "def go(n): # x", "kkk.ff.....ccc"), "Python");
    ASSERT(tint(L"b.py", &st, "VAT = 0.22", "vvv...nnnn") && tint(L"b.py", &st, "if a == 'x':", "kk......sss."), "assignment");
    ASSERT(tint(L"b.py", &st, "s = \"\"\"one", "v...ssssss") && st && tint(L"b.py", &st, "# two", "sssss") &&
           tint(L"b.py", &st, "end\"\"\" + 1", "ssssss...n") && !st, "a string over lines");
    ASSERT(tint(L"c.json", &st, "\"key\": [1, true]", "vvvvv...n..kkkk."), "JSON keys");
    ASSERT(tint(L"c.yaml", &st, "name: x # y", "vvvv....ccc") && tint(L"c.yaml", &st, "url: http://a", "vvv.........."), "YAML");
    ASSERT(tint(L"q.sql", &st, "SELECT a -- b", "kkkkkk...cccc") && tint(L"q.sql", &st, "select 'it''s'", "kkkkkk.sssssss"), "SQL");
    ASSERT(tint(L"c.c", &st, "x = \"open", "v...sssss") && !st && tint(L"c.c", &st, "y", "."), "an open string ends with its line");
    ASSERT(tint(L"c.c", &st, "a1 = b2(3)", "vv...ff.n."), "digits in names");
    ASSERT(tint(L"c.c", &st, "", "") && tint(L"c.c", &st, "\xC3\xA9 = 1", "vv...n"), "empty and accents");
    ASSERT(tint(L"x.unknown", &st, "int \"a\" // 1", "............") && tint(L"noext", &st, "int", "..."), "unknown types are plain");
    printf("[code_tint] %d failures\n\n", fails);
    return fails;
}
