#include <stdio.h>
#include <string.h>
#include "content_query.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { printf("  FAIL: %s (line %d)\n", msg, __LINE__); fails++; } \
} while(0)

static bool gives(const wchar_t *in, const char *fts)
{
    static ContentQuery q;
    bool ok = content_query_parse(in, 2, &q);
    if (ok && !strcmp(q.fts, fts)) return true;
    printf("    %ls -> %d %s\n", in, ok, q.fts);
    return false;
}

int test_content_query_run(void)
{
    int fails = 0;
    static ContentQuery q;
    const wchar_t *rest = NULL;
    printf("[content_query]\n");
    ASSERT(content_query_prefixed(L"?inv", &rest) && !wcscmp(rest, L"inv"), "prefix");
    ASSERT(content_query_prefixed(L"  ? inv", &rest) && !wcscmp(rest, L" inv"), "spaces before it");
    ASSERT(!content_query_prefixed(L"inv?", &rest) && !content_query_prefixed(L"", &rest), "elsewhere or absent");

    ASSERT(gives(L"invoice 2024", "\"invoice\"* AND \"2024\"*"), "words");
    ASSERT(gives(L"  invoice\t ", "\"invoice\"*"), "spaces");
    ASSERT(gives(L"\"annual report\"", "\"annual report\""), "phrase");
    ASSERT(gives(L"\"annual rep", "\"annual rep\"*"), "a phrase being typed");
    ASSERT(gives(L"tax \"annual report\" x", "\"tax\"* AND \"annual report\" AND \"x\"*"), "both");
    ASSERT(gives(L"\"annual report\"tax", "\"annual report\" AND \"tax\"*"), "no space after a phrase");
    ASSERT(gives(L"a OR b", "\"a\"* AND \"OR\"* AND \"b\"*"), "OR is a word");
    ASSERT(gives(L"NEAR(a b)", "\"NEAR(a\"* AND \"b)\"*"), "NEAR");
    ASSERT(gives(L"ab\"c", "\"ab\"\"c\"*"), "a quote inside a word");
    ASSERT(gives(L"-xy body:z* ^q", "\"-xy\"* AND \"body:z*\"* AND \"^q\"*"), "operators");
    ASSERT(gives(L"caf\x00E9", "\"caf\xC3\xA9\"*"), "UTF-8");
    ASSERT(gives(L"foo -- \"...\" bar", "\"foo\"* AND \"bar\"*"), "punctuation alone is dropped");
    ASSERT(gives(L"foo \xD83D\xDE00", "\"foo\"*"), "so are emoji, which aren't indexed");
    ASSERT(gives(L"\"\" foo \"", "\"foo\"*"), "empty phrases");

    ASSERT(!content_query_parse(L"", 2, &q) && !content_query_parse(L" a ", 2, &q) && !content_query_parse(L"a!?", 2, &q) &&
           !content_query_parse(L"--..", 2, &q), "too short");
    ASSERT(content_query_parse(L"a b", 2, &q) && !content_query_parse(L"a b", 3, &q), "the minimum counts all words");

    wchar_t big[300];
    for (int i = 0; i < 299; i++) big[i] = L'\x00E9';
    big[299] = 0;
    ASSERT(content_query_parse(big, 2, &q) && q.count == 1 && strlen(q.terms[0].text) <= 255 &&
           strlen(q.terms[0].text) % 2 == 0 && q.terms[0].prefix, "a long word is cut between characters");
    for (int i = 0; i < 298; i++) big[i] = i % 2 ? L' ' : L'x';
    ASSERT(content_query_parse(big, 2, &q) && q.count == CONTENT_TERMS_MAX, "at most 16 words");
    for (int i = 0; i < 299; i++) big[i] = i ? L'"' : L'x';
    ASSERT(content_query_parse(big, 1, &q) && strlen(q.fts) < sizeof q.fts, "nothing but quotes");
    printf("[content_query] %d failures\n\n", fails);
    return fails;
}
