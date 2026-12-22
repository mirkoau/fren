#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "extract.h"
#include "markup.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { printf("  FAIL: %s (line %d)\n", msg, __LINE__); fails++; } \
} while(0)

static bool text_is(const DocText *t, const char *want)
{
    bool ok = t->len == strlen(want) && !memcmp(t->text ? t->text : "", want, t->len);
    if (!ok) printf("    got (%d): \"%.*s\"\n", (int)t->len, (int)t->len, t->text ? t->text : "");
    return ok;
}

static bool extracts_n(DocFormat f, const void *data, size_t n, ExtractStatus st, const char *want)
{
    DocText t = {0};
    ExtractStatus got = extract_document(f, (const uint8_t *)data, n, &t);
    bool ok = got == st && (!want || text_is(&t, want));
    if (got != st) printf("    status %d\n", got);
    doc_text_free(&t);
    return ok;
}

static bool extracts(DocFormat f, const char *data, ExtractStatus st, const char *want)
{
    return extracts_n(f, data, strlen(data), st, want);
}

static int test_formats(void)
{
    int fails = 0;
    printf("  test_formats...\n");
    static const struct { DocFormat f; const wchar_t *exts; } T[] = {
        { DOC_TEXT, L"txt rst log tex srt" }, { DOC_MARKDOWN, L"md markdown" },
        { DOC_DELIMITED, L"csv tsv" },
        { DOC_CODE, L"c h cc cpp cxx hpp cs java kt go rs py pyw rb php pl lua r swift dart js jsx mjs"
                    L" cjs ts tsx vue svelte css scss less sql sh bash ps1 psm1 bat cmd cmake gradle json"
                    L" jsonc yaml yml toml ini cfg conf xml xaml props csproj vcxproj" },
        { DOC_HTML, L"html htm xhtml" }, { DOC_WORD, L"docx docm" }, { DOC_EXCEL, L"xlsx xlsm" },
        { DOC_PPT, L"pptx pptm" }, { DOC_EPUB, L"epub" }, { DOC_PDF, L"pdf" },
        { DOC_NONE, L"env pem key exe doc zip mobi" },
    };
    for (int i = 0; i < ARRAYSIZE(T); i++) {
        wchar_t list[512], *ctx = NULL;
        wcscpy_s(list, 512, T[i].exts);
        for (wchar_t *e = wcstok_s(list, L" ", &ctx); e; e = wcstok_s(NULL, L" ", &ctx)) {
            wchar_t p[64];
            swprintf(p, 64, L"C:\\a.b\\name.%s", e);
            if (doc_format_for_path(p) != T[i].f) { printf("    %ls\n", e); ASSERT(false, "extension maps"); }
        }
    }
    ASSERT(doc_format_for_path(L"C:\\x\\README.MD") == DOC_MARKDOWN, "any case");
    ASSERT(doc_format_for_path(L"C:\\x.txt\\Makefile") == DOC_NONE, "a dot in the folder isn't an extension");
    ASSERT(doc_format_for_path(L"C:\\x\\.env") == DOC_NONE, "dotfile");
    ASSERT(doc_format_for_path(L"C:\\x\\a.min.js") == DOC_NONE &&
           doc_format_for_path(L"C:\\x\\a.MIN.css") == DOC_NONE, "minified");
    ASSERT(doc_format_for_path(L"C:\\x\\~$report.docx") == DOC_NONE, "Office lock file");
    ASSERT(doc_format_max_bytes(DOC_CODE) == 5u << 20 && doc_format_max_bytes(DOC_HTML) == 5u << 20 &&
           doc_format_max_bytes(DOC_WORD) == 50u << 20 && doc_format_max_bytes(DOC_PDF) == 50u << 20, "sizes");
    ASSERT(doc_format_version(DOC_TEXT) >= 1 && doc_format_version(DOC_PDF) >= 1, "versions");
    return fails;
}

static int test_encodings(void)
{
    int fails = 0;
    printf("  test_encodings...\n");
    ASSERT(extracts(DOC_TEXT, "Caf\xC3\xA9\r\nx\ry", EX_OK, "Caf\xC3\xA9\nx\ny"), "UTF-8; line ends become \\n");
    ASSERT(extracts(DOC_TEXT, "\xEF\xBB\xBF" "abc", EX_OK, "abc"), "UTF-8 byte-order mark dropped");
    ASSERT(extracts_n(DOC_TEXT, L"\xFEFF" L"h\x00E9\xD83D\xDE00", 10, EX_OK, "h\xC3\xA9\xF0\x9F\x98\x80"),
           "UTF-16 LE");
    ASSERT(extracts_n(DOC_TEXT, "\xFE\xFF\0h\0\xE9", 6, EX_OK, "h\xC3\xA9"), "UTF-16 BE");
    if (GetACP() == 1252)
        ASSERT(extracts(DOC_TEXT, "Caf\xE9", EX_OK, "Caf\xC3\xA9"), "falls back to the code page");
    ASSERT(extracts_n(DOC_TEXT, "ab\0cd", 5, EX_FAILED, NULL), "a NUL means binary");
    ASSERT(extracts(DOC_TEXT, " \r\n\t ", EX_EMPTY, NULL), "whitespace only");
    ASSERT(extracts_n(DOC_TEXT, "", 0, EX_EMPTY, NULL), "empty file");
    ASSERT(extracts_n(DOC_TEXT, "\xFF\xFE" "a", 3, EX_EMPTY, NULL), "half a UTF-16 unit");

    char *late = (char *)malloc(10000);
    if (!late) return fails + 1;
    memset(late, 'x', 10000);
    late[9000] = '\0';
    DocText t = {0};
    ASSERT(extract_document(DOC_CODE, (uint8_t *)late, 10000, &t) == EX_OK && t.len == 10000 &&
           t.text[9000] == ' ', "a late NUL is tolerated");
    doc_text_free(&t);
    free(late);

    char *big = (char *)malloc(5u << 20);
    if (!big) return fails + 1;
    memset(big, 'x', 5u << 20);
    ASSERT(extract_document(DOC_TEXT, (uint8_t *)big, 5u << 20, &t) == EX_TRUNCATED && t.len == DOC_TEXT_MAX,
           "long text is truncated");
    doc_text_free(&t);
    free(big);
    return fails;
}

static int test_delimited(void)
{
    int fails = 0;
    printf("  test_delimited...\n");
    ASSERT(extracts(DOC_DELIMITED, "a,b\n\"x, y\",\"say \"\"hi\"\"\"\n", EX_OK, "a\tb\nx, y\tsay \"hi\"\n"), "quotes");
    ASSERT(extracts(DOC_DELIMITED, "a;b;c\n1,5;2;3", EX_OK, "a\tb\tc\n1,5\t2\t3"), "semicolons");
    ASSERT(extracts(DOC_DELIMITED, "a\tb, c\nd\te", EX_OK, "a\tb, c\nd\te"), "tabs");
    ASSERT(extracts(DOC_DELIMITED, "\"two\nlines\",b\nc", EX_OK, "two lines\tb\nc"), "a line break inside a cell");
    ASSERT(extracts(DOC_DELIMITED, "\"open,b\nc", EX_OK, "open,b c"), "an unclosed quote ends with the file");
    return fails;
}

static int test_markup(void)
{
    int fails = 0;
    printf("  test_markup...\n");
    static const char X[] = "<?xml version='1.0'?><!DOCTYPE d [<!ENTITY e \"boom\"> ]><!-- <no> -->"
                            "<w:p w:val=\"a&amp;b\" x='1>2'>T&e;<![CDATA[<&amp;]]><w:br/></w:p>";
    Markup m;
    char v[16];
    markup_init(&m, X, sizeof X - 1, false);
    ASSERT(markup_next(&m) == MK_OPEN && markup_is(&m, "p") && !m.self_close, "prefix ignored");
    ASSERT(markup_attr(&m, "val", v, sizeof v) && !strcmp(v, "a&b"), "attribute decoded");
    ASSERT(markup_attr(&m, "x", v, sizeof v) && !strcmp(v, "1>2"), "'>' inside a value");
    ASSERT(!markup_attr(&m, "al", v, sizeof v) && !markup_attr(&m, "val", v, 3), "absent; too long");
    DocText t = {0};
    ASSERT(markup_next(&m) == MK_TEXT && markup_append_text(&m, &t) && text_is(&t, "T&e;"),
           "a declared entity isn't expanded");
    ASSERT(markup_next(&m) == MK_TEXT && m.cdata && markup_append_text(&m, &t) && text_is(&t, "T&e;<&amp;"),
           "CDATA is literal");
    doc_text_free(&t);
    ASSERT(markup_next(&m) == MK_OPEN && markup_is(&m, "br") && m.self_close, "self-closing");
    ASSERT(markup_next(&m) == MK_CLOSE && markup_is(&m, "p"), "close");
    ASSERT(markup_next(&m) == MK_END && markup_next(&m) == MK_END, "end stays end");

    static const char *const BAD[] = { "<", "<a", "<a b='", "<!--", "<![CDATA[x", "</", "<!DOCTYPE [", "<?x", "a&", "&#;" };
    for (int i = 0; i < ARRAYSIZE(BAD); i++) {
        int n = 0;
        markup_init(&m, BAD[i], strlen(BAD[i]), i & 1);
        while (markup_next(&m) != MK_END && ++n < 10) {}
        ASSERT(n < 10, "unterminated input ends");
    }
    char out[64];
    static const char ENT[] = "&lt;&#65;&#x42;&eacute;&mdash;&bogus;&#xD800;&#x110000;&";
    size_t n = markup_decode(ENT, sizeof ENT - 1, out);
    ASSERT(n == strlen("<AB\xC3\xA9\xE2\x80\x94&bogus;\xEF\xBF\xBD\xEF\xBF\xBD&") &&
           !memcmp(out, "<AB\xC3\xA9\xE2\x80\x94&bogus;\xEF\xBF\xBD\xEF\xBF\xBD&", n), "entities");
    return fails;
}

static int test_html(void)
{
    int fails = 0;
    printf("  test_html...\n");
    ASSERT(extracts(DOC_HTML, "<html><head><title>T</title><style>p{}</style><script>if(a<b)x('</p>')</script></head>"
                    "<body><p>One  <b>two</b>\n three</p><div>Four<br>five</div></body>",
                    EX_OK, "T\nOne two three\nFour\nfive\n"), "blocks, whitespace, no script or style");
    ASSERT(extracts(DOC_HTML, "x<SCRIPT>a</Script>y", EX_OK, "xy\n") ||
           extracts(DOC_HTML, "x<SCRIPT>a</Script>y", EX_OK, "xy"), "any case");
    ASSERT(extracts(DOC_HTML, "<p>a&nbsp;b &#233;</p>", EX_OK, "a b \xC3\xA9\n"), "entities");
    ASSERT(extracts(DOC_HTML, "<script>only", EX_EMPTY, NULL), "nothing visible");
    ASSERT(extracts(DOC_HTML, "<table><tr><td>a</td><td>b</td></tr><tr><td>c</td></tr></table>",
                    EX_OK, "a\tb\nc\n"), "table cells");

    DocText t = {0};
    static const char H[] = "<h2>Head</h2><ul><li>item</li></ul>";
    ASSERT(extract_document(DOC_HTML, (const uint8_t *)H, sizeof H - 1, &t) == EX_OK &&
           text_is(&t, "Head\nitem\n"), "text");
    ASSERT(t.mark_count == 2 && t.marks[0].kind == MARK_HEADING && t.marks[0].value == 2 && t.marks[0].off == 0 &&
           t.marks[1].kind == MARK_BULLET && t.marks[1].off == 5, "marks");
    doc_text_free(&t);
    return fails;
}

int test_extract_run(void)
{
    int fails = 0;
    printf("[extract]\n");
    fails += test_formats();
    fails += test_encodings();
    fails += test_delimited();
    fails += test_markup();
    fails += test_html();
    printf("[extract] %d failures\n\n", fails);
    return fails;
}
