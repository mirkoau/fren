#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "content_result.h"
#include "sqlite3.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { printf("  FAIL: %s (line %d)\n", msg, __LINE__); fails++; } \
} while(0)

static sqlite3 *g_db;
static ContentMatch g_m[CONTENT_MATCH_MAX];
static bool g_capped;

static int find_n(const wchar_t *query, const char *text, size_t len)
{
    static ContentQuery q;
    if (!content_query_parse(query, 1, &q)) return -2;
    return content_find_matches(g_db, &q, text, len, g_m, &g_capped);
}

/* The matches as "off+len" pairs. */
static bool finds(const wchar_t *query, const char *text, const char *want)
{
    char got[256] = "";
    int n = find_n(query, text, strlen(text));
    for (int i = 0; i < n; i++) sprintf_s(got + strlen(got), sizeof got - strlen(got), "%s%u+%u", i ? " " : "", g_m[i].off, g_m[i].len);
    if (n >= 0 && !strcmp(got, want)) return true;
    printf("    %ls: %d \"%s\"\n", query, n, got);
    return false;
}

static int test_find(void)
{
    int fails = 0;
    printf("  test_find...\n");
    ASSERT(finds(L"cafe", "Le Caf\xC3\xA9 bleu", "3+5"), "accents and case are ignored");
    ASSERT(finds(L"caf\x00C9", "cafe", "0+4"), "in the query too");
    ASSERT(finds(L"inv", "Invoice inv. reinvent", "0+7 8+3"), "a prefix gives the whole word");
    ASSERT(finds(L"\"inv\"", "Invoice inv.", "8+3"), "a phrase is exact");
    ASSERT(finds(L"window_show", "a window_show(x) window show_now window", "2+11 17+11"), "an identifier is a phrase");
    ASSERT(finds(L"\"annual report\"", "Annual\n  report annual  annual report", "0+15 24+13"), "a phrase is one match");
    ASSERT(finds(L"\"a b a\"", "a b a b a", "0+5"), "matches don't overlap");
    ASSERT(finds(L"in invoice", "invoice in", "0+7 8+2"), "two terms on one word are one match");
    ASSERT(finds(L"b a", "a b c", "0+1 2+1") && g_m[0].term == 1 && g_m[1].term == 0, "terms are told apart");
    ASSERT(finds(L"zebra", "a b c", ""), "none");
    ASSERT(find_n(L"x", "", 0) == 0, "empty text");
    ASSERT(finds(L"x", "\xF0\x9F\x98\x80x\xCC\x81y x", "4+4 9+1"), "beside an emoji and with a combining accent");

    char *many = (char *)malloc(4004);
    if (!many) return fails + 1;
    for (int i = 0; i < 1001; i++) memcpy(many + i * 4, "word ", 4), many[i * 4 + 3] = ' ';
    ASSERT(find_n(L"wor", many, 4000) == 1000 && !g_capped, "a thousand");
    ASSERT(find_n(L"wor", many, 4004) == 1000 && g_capped, "one more");
    free(many);

    static const ContentMatch M[] = { { 0, 3, 0 }, { 500, 3, 0 }, { 600, 3, 1 }, { 700, 3, 2 }, { 710, 3, 0 }, { 720, 3, 1 } };
    ASSERT(content_best_match(M, 6) == 1 && content_best_match(M, 2) == 0 && content_best_match(M, 1) == 0, "best");
    ASSERT(content_best_match(NULL, 0) == 0, "best of none");
    return fails;
}

/* The snippet with [current] and (other) matches. */
static bool shows(const wchar_t *query, const char *text, int current, int before, int after, const wchar_t *want)
{
    static ContentRow r;
    ContentDoc d = { .path = L"C:\\d\\a.txt", .name = L"a.txt", .current = current };
    d.doc.text = (char *)text;
    d.doc.len = strlen(text);
    d.match_count = find_n(query, text, d.doc.len);
    d.matches = g_m;
    if (d.match_count < 0) return false;
    content_row_build(&d, before, after, &r);
    wchar_t got[1200] = L"";
    int n = 0, len = (int)wcslen(r.preview);
    for (int i = 0; i <= len; i++) {
        for (int k = 0; k < r.hl_count; k++) if (r.hl[k].start + r.hl[k].len == i) got[n++] = r.hl[k].current ? L']' : L')';
        for (int k = 0; k < r.hl_count; k++) if (r.hl[k].start == i) got[n++] = r.hl[k].current ? L'[' : L'(';
        got[n++] = r.preview[i];
    }
    if (!wcscmp(got, want) && r.match == current && r.match_count == d.match_count && !wcscmp(r.name, L"a.txt")) return true;
    printf("    got ");
    for (int i = 0; got[i]; i++) printf(got[i] < 127 ? "%c" : "<%x>", got[i]);
    printf("\n");
    return false;
}

static int test_snippets(void)
{
    int fails = 0;
    printf("  test_snippets...\n");
    static const char T[] = "The quick brown fox jumps over the lazy dog near the river";
    ASSERT(shows(L"fox", T, 0, 10, 12, L"\x2026" L"brown [fox] jumps over\x2026"), "cut at words");
    ASSERT(shows(L"fox", T, 0, 100, 100, L"The quick brown [fox] jumps over the lazy dog near the river"), "the whole text");
    ASSERT(shows(L"the", T, 0, 10, 15, L"[The] quick brown\x2026"), "at the start");
    ASSERT(shows(L"river", T, 0, 9, 10, L"\x2026near the [river]"), "at the end");
    ASSERT(shows(L"the", T, 1, 6, 28, L"\x2026" L"over [the] lazy dog near (the) river"), "other matches nearby are weak");
    ASSERT(shows(L"\"b c\"", "a\n\n\tb \n c   d", 0, 9, 9, L"a [b c] d"), "whitespace collapses");
    ASSERT(shows(L"xx", "aaaaaaaaaaaaaaaaaaaa-xx-bbbbbbbbbbbbbbbbbbbb", 0, 5, 5, L"\x2026" L"aaaa-[xx]-bbbb\x2026"), "no spaces to cut at");
    ASSERT(shows(L"xx", "\xF0\x9F\x98\x80\xF0\x9F\x98\x80\xF0\x9F\x98\x80xx\xF0\x9F\x98\x80\xF0\x9F\x98\x80\xF0\x9F\x98\x80", 0, 3, 3,
                 L"\x2026\xD83D\xDE00[xx]\xD83D\xDE00\x2026"), "surrogate pairs stay whole");
    ASSERT(shows(L"xx", "aae\xCC\x81-xx", 0, 2, 9, L"\x2026-[xx]"), "a cut doesn't strand an accent");

    size_t n = 4u << 20;
    char *line = (char *)malloc(n + 1);
    if (!line) return fails + 1;
    memset(line, 'y', n);
    line[n] = 0;
    memcpy(line + n / 2, " needle ", 8);
    LARGE_INTEGER f, a, b;
    static ContentRow r;
    ContentDoc d = { .doc.text = line, .doc.len = n };
    d.match_count = find_n(L"needle", line, n);
    d.matches = g_m;
    ASSERT(d.match_count == 1 && g_m[0].off == n / 2 + 1, "found in one 4 MB line");
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&a);
    content_row_build(&d, 300, 300, &r);
    QueryPerformanceCounter(&b);
    ASSERT((b.QuadPart - a.QuadPart) * 1000 / f.QuadPart < 5, "its snippet is quick");
    ASSERT(r.hl_count == 1 && !wcsncmp(r.preview + r.hl[0].start, L"needle", 6), "and right");
    free(line);

    char *dense = (char *)malloc(2001);
    if (!dense) return fails + 1;
    for (int i = 0; i < 1000; i++) memcpy(dense + i * 2, "x ", 2);
    dense[2000] = 0;
    d.doc.text = dense;
    d.doc.len = 2000;
    d.match_count = find_n(L"x", dense, 2000);
    d.current = 500;
    content_row_build(&d, 300, 300, &r);
    int cur = 0;
    for (int i = 0; i < r.hl_count; i++) cur += r.hl[i].current;
    ASSERT(r.hl_count == 32 && cur == 1, "the current match is among the 32 highlights");
    free(dense);
    return fails;
}

static int test_labels(void)
{
    int fails = 0;
    wchar_t s[64];
    printf("  test_labels...\n");
    ASSERT(content_browse(0, 3, 1) == 1 && content_browse(2, 3, 1) == 0 && content_browse(0, 3, -1) == 2, "browsing wraps");
    ASSERT(content_browse(1, 3, -5) == 2 && content_browse(0, 1, 1) == 0 && content_browse(0, 0, 1) == 0, "by any number");
    ContentRow r = { .match = 2, .match_count = 17 };
    content_counter_text(&r, s, 64);
    ASSERT(!wcscmp(s, L"3 / 17"), "counter");
    r.match = 0; r.match_count = 1;
    content_counter_text(&r, s, 64);
    ASSERT(!wcscmp(s, L"1 match"), "one match");
    r.match_count = 1000; r.match_capped = true;
    content_counter_text(&r, s, 64);
    ASSERT(!wcscmp(s, L"1 / 1000+"), "capped");
    content_progress_text(1240, 5000, s, 64);
    ASSERT(!wcscmp(s, L"\x00B7 indexing 1,240 of 5,000"), "progress");
    content_progress_text(7, 1234567, s, 64);
    ASSERT(!wcscmp(s, L"\x00B7 indexing 7 of 1,234,567"), "large numbers");
    content_progress_text(0, 0, s, 64);
    ASSERT(!wcscmp(s, L"\x00B7 looking for documents"), "before the number is known");
    content_stats_text(4812, 96, 41 * 1048576LL + 300000, s, 64);
    ASSERT(!wcscmp(s, L"4,812 files indexed, 96 skipped, index 41 MB"), "statistics");
    content_stats_text(1, 0, 20000, s, 64);
    ASSERT(!wcscmp(s, L"1 file indexed, index under 1 MB"), "small statistics");
    return fails;
}

int test_content_match_run(void)
{
    int fails = 0;
    printf("[content_match]\n");
    ASSERT(sqlite3_open(":memory:", &g_db) == SQLITE_OK, "sqlite");
    fails += test_find();
    fails += test_snippets();
    fails += test_labels();
    sqlite3_close(g_db);
    printf("[content_match] %d failures\n\n", fails);
    return fails;
}
