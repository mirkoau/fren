#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>
#include <windows.h>
#include "file_search.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { printf("  FAIL: %s (line %d)\n", msg, __LINE__); fails++; } \
} while(0)

static uint32_t add(FileStore *fs, uint32_t parent, const wchar_t *name, uint16_t flags)
{
    return fs_add(fs, parent, name, (int)wcslen(name), flags);
}

typedef struct Fixture {
    FileStore fs;
    uint32_t  docs, report, report_final, archive, myreport, pagefile, deep_report, cafe, gone;
} Fixture;

static void fixture_build(Fixture *x)
{
    FileStore *fs = &x->fs;
    fs_init(fs);
    uint32_t c = add(fs, FS_NONE, L"C:\\", FILE_REC_DIR);
    uint32_t users = add(fs, c, L"Users", FILE_REC_DIR);
    uint32_t me = add(fs, users, L"me", FILE_REC_DIR);
    x->docs = add(fs, me, L"docs", FILE_REC_DIR);
    x->report = add(fs, x->docs, L"report.txt", 0);
    x->report_final = add(fs, x->docs, L"Report Final.docx", 0);
    add(fs, x->docs, L"notes.md", 0);
    x->archive = add(fs, x->docs, L"archive_report.zip", 0);
    x->myreport = add(fs, x->docs, L"myreport", 0);
    x->cafe = add(fs, me, L"Caf\x00e9 menu.txt", 0);
    x->pagefile = add(fs, c, L"pagefile.sys", FILE_REC_HIDDEN | FILE_REC_SYSTEM);
    x->gone = add(fs, c, L"reportgone.txt", 0);
    fs_mark_deleted(fs, x->gone);

    uint32_t d = c;
    for (int i = 0; i < 40; i++) {
        wchar_t n[16];
        swprintf(n, 16, L"lvl%d", i);
        d = add(fs, d, n, FILE_REC_DIR);
    }
    x->deep_report = add(fs, d, L"report.txt", 0);
}

static int find_hit(const FileHit *h, int n, uint32_t rec)
{
    for (int i = 0; i < n; i++)
        if (h[i].rec == rec) return i;
    return -1;
}

static int test_name_tiers(void)
{
    int fails = 0;
    printf("  test_name_tiers...\n");
    Fixture x;
    fixture_build(&x);
    FileHit h[32];

    int n = file_search_run(&x.fs, L"report.txt", h, 32, NULL);
    ASSERT(n >= 2 && h[0].rec == x.report, "exact name wins over the deep duplicate");
    ASSERT(n >= 1 && h[0].score == FILE_SCORE_EXACT - 2 * 4, "exact score minus depth (4 ancestors)");
    int di = find_hit(h, n, x.deep_report);
    ASSERT(di > 0 && h[di].score == FILE_SCORE_EXACT - FILE_SCORE_DEPTH_CAP, "depth penalty capped at 60");

    n = file_search_run(&x.fs, L"report", h, 32, NULL);
    int i_noext = find_hit(h, n, x.report), i_prefix = find_hit(h, n, x.report_final);
    int i_word = find_hit(h, n, x.archive), i_sub = find_hit(h, n, x.myreport);
    ASSERT(i_noext >= 0 && h[i_noext].score == FILE_SCORE_EXACT_NOEXT - 8, "exact name without extension = 950");
    ASSERT(i_prefix >= 0 && h[i_prefix].score == FILE_SCORE_PREFIX - 8, "prefix = 700");
    ASSERT(i_word >= 0 && h[i_word].score == FILE_SCORE_WORD_START - 8, "word-start substring = 500");
    ASSERT(i_sub >= 0 && h[i_sub].score == FILE_SCORE_SUBSTRING - 8, "mid-word substring = 300");
    ASSERT(i_noext < i_prefix && i_prefix < i_word && i_word < i_sub, "tiers ordered");
    ASSERT(find_hit(h, n, x.gone) < 0, "deleted record never matches");

    n = file_search_run(&x.fs, L"docs", h, 32, NULL);
    ASSERT(n >= 1 && h[0].rec == x.docs && h[0].score == FILE_SCORE_EXACT + FILE_SCORE_DIR_BONUS - 6,
           "exact directory name gets the dir bonus");

    n = file_search_run(&x.fs, L"pagefile", h, 32, NULL);
    ASSERT(n == 1 && h[0].rec == x.pagefile &&
           h[0].score == FILE_SCORE_EXACT_NOEXT - 2 - FILE_SCORE_HIDDEN_PENALTY, "hidden/system penalty");

    n = file_search_run(&x.fs, L"cafe", h, 32, NULL);
    ASSERT(n == 1 && h[0].rec == x.cafe, "accent-insensitive");
    n = file_search_run(&x.fs, L"CAFE MENU", h, 32, NULL);
    ASSERT(n == 1 && h[0].rec == x.cafe, "case-insensitive multi-term");

    n = file_search_run(&x.fs, L"r", h, 32, NULL);
    ASSERT(n == 0, "1-char query yields nothing");
    n = file_search_run(&x.fs, L"  r  ", h, 32, NULL);
    ASSERT(n == 0, "padding does not count toward min length");
    n = file_search_run(&x.fs, L"", h, 32, NULL);
    ASSERT(n == 0, "empty query yields nothing");
    n = file_search_run(&x.fs, L"zzzzqq", h, 32, NULL);
    ASSERT(n == 0, "no match");
    fs_free(&x.fs);
    return fails;
}

static int test_system_folders(void)
{
    int fails = 0;
    printf("  test_system_folders...\n");
    FileStore fs;
    FileHit h[8];
    fs_init(&fs);
    uint32_t c = add(&fs, FS_NONE, L"C:\\", FILE_REC_DIR);
    uint32_t pd = add(&fs, c, L"ProgramData", FILE_REC_DIR);
    uint32_t sys = add(&fs, pd, L"notes.dat", 0);
    uint32_t mine = add(&fs, add(&fs, c, L"Users", FILE_REC_DIR), L"notesold.pdf", 0);
    uint32_t nested = add(&fs, add(&fs, add(&fs, c, L"src", FILE_REC_DIR), L"Windows", FILE_REC_DIR), L"notes.c", 0);
    uint32_t root = add(&fs, FS_NONE, L"D:\\x", FILE_REC_DIR);
    uint32_t chosen = add(&fs, add(&fs, root, L"Windows", FILE_REC_DIR), L"notes.h", 0);

    int n = file_search_run(&fs, L"notes", h, 8, NULL);
    ASSERT(n == 4 && h[3].rec == sys && h[2].rec == mine, "exact name in ProgramData ranks below a prefix match");
    ASSERT(n == 4 && h[3].score == (FILE_SCORE_EXACT_NOEXT - 4) * FILE_SCORE_SYSTEM_PCT / 100, "system folder score");
    int i = find_hit(h, n, nested), j = find_hit(h, n, chosen);
    ASSERT(i >= 0 && h[i].score == FILE_SCORE_EXACT_NOEXT - 6, "a deeper folder called Windows is not demoted");
    ASSERT(j >= 0 && h[j].score == FILE_SCORE_EXACT_NOEXT - 4, "nor one under a chosen folder");
    n = file_search_run(&fs, L"programdata", h, 8, NULL);
    ASSERT(n == 1 && h[0].rec == pd && h[0].score > FILE_SCORE_EXACT, "the folder itself is not demoted");
    fs_free(&fs);
    return fails;
}

static int test_multi_term_and_path(void)
{
    int fails = 0;
    printf("  test_multi_term_and_path...\n");
    Fixture x;
    fixture_build(&x);
    FileHit h[32];

    int n = file_search_run(&x.fs, L"report docx", h, 32, NULL);
    ASSERT(n == 1 && h[0].rec == x.report_final, "all terms must match");
    ASSERT(n == 1 && h[0].score == FILE_SCORE_WORD_START - 8, "score is the min over terms");
    n = file_search_run(&x.fs, L"docx notes", h, 32, NULL);
    ASSERT(n == 0, "terms from different files never match");

    n = file_search_run(&x.fs, L"me\\docs report.txt", h, 32, NULL);
    ASSERT(n == 1 && h[0].rec == x.report, "path term restricts to that directory");
    ASSERT(n == 1 && h[0].score == FILE_SCORE_PATH - 8, "path term caps the score");
    n = file_search_run(&x.fs, L"me/docs/report.txt", h, 32, NULL);
    ASSERT(n == 1 && h[0].rec == x.report && h[0].score == FILE_SCORE_PATH_ENDS - 8,
           "forward slashes work, path ending at the file scores higher");
    n = file_search_run(&x.fs, L"users\\me\\", h, 32, NULL);
    ASSERT(n >= 6, "path-only term matches everything beneath the directory");
    n = file_search_run(&x.fs, L"nosuchdir\\ report", h, 32, NULL);
    ASSERT(n == 0, "path term with no match yields nothing");
    fs_free(&x.fs);
    return fails;
}

static int adjust_boost(void *ctx, const FileStore *fs, uint32_t rec, int score)
{
    (void)fs;
    return rec == *(uint32_t *)ctx ? score + 1000 : score;
}

static int test_hooks_and_cancel(void)
{
    int fails = 0;
    printf("  test_hooks_and_cancel...\n");
    Fixture x;
    fixture_build(&x);
    FileHit h[32];

    FileSearchOpts o = { 0 };
    o.adjust = adjust_boost;
    o.adjust_ctx = &x.myreport;
    int n = file_search_run(&x.fs, L"report", h, 32, &o);
    ASSERT(n >= 4 && h[0].rec == x.myreport, "frecency hook can reorder");

    volatile LONG gen = 5;
    FileSearchOpts c = { 0 };
    c.gen_ptr = &gen;
    c.gen = 4;
    FileStore big;
    fs_init(&big);
    uint32_t r = add(&big, FS_NONE, L"C:\\", FILE_REC_DIR);
    for (int i = 0; i < 9000; i++) {
        wchar_t nm[24];
        swprintf(nm, 24, L"item%d.dat", i);
        add(&big, r, nm, 0);
    }
    ASSERT(file_search_run(&big, L"item", h, 32, &c) == -1, "stale generation aborts the scan");
    c.gen = 5;
    ASSERT(file_search_run(&big, L"item", h, 32, &c) == 32, "current generation completes");
    fs_free(&big);

    /* chunked scan + merge == full scan */
    FileHit a[32], b[32], m[32], full[32];
    FileSearchOpts lo = { 0 }, hi = { 0 };
    lo.begin = 0; lo.end = x.fs.count / 2;
    hi.begin = x.fs.count / 2; hi.end = 0;
    int na = file_search_run(&x.fs, L"report", a, 32, &lo);
    int nb = file_search_run(&x.fs, L"report", b, 32, &hi);
    int nm = file_search_merge(a, na, b, nb, m, 32);
    int nf = file_search_run(&x.fs, L"report", full, 32, NULL);
    ASSERT(nm == nf && memcmp(m, full, (size_t)nf * sizeof(FileHit)) == 0, "chunk merge equals full scan");
    fs_free(&x.fs);
    return fails;
}

static uint32_t rng_state = 12345;
static uint32_t rnd(void)
{
    rng_state = rng_state * 1664525u + 1013904223u;
    return rng_state >> 8;
}

static void synth_name(wchar_t *out, int cap)
{
    static const wchar_t *syl[] = { L"ab", L"ra", L"ka", L"dab", L"ra", L"mi", L"no", L"ste", L"lar", L"qu",
                                    L"zen", L"for", L"wor", L"ld", L"te", L"xt" };
    static const wchar_t *ext[] = { L".txt", L".doc", L".png", L".cpp", L"", L".md" };
    out[0] = 0;
    int parts = 1 + (int)(rnd() % 4);
    for (int i = 0; i < parts; i++) {
        if (i && rnd() % 3 == 0) wcscat_s(out, (size_t)cap, rnd() % 2 ? L" " : L"_");
        wcscat_s(out, (size_t)cap, syl[rnd() % 16]);
    }
    wcscat_s(out, (size_t)cap, ext[rnd() % 6]);
}

static int test_refine_equivalence(void)
{
    int fails = 0;
    printf("  test_refine_equivalence...\n");
    FileStore fs;
    fs_init(&fs);
    uint32_t root = add(&fs, FS_NONE, L"C:\\", FILE_REC_DIR);
    uint32_t dirs[101];
    dirs[0] = root;
    for (int i = 1; i <= 100; i++) {
        wchar_t nm[24];
        swprintf(nm, 24, L"dir%d", i);
        dirs[i] = add(&fs, dirs[rnd() % (uint32_t)i], nm, FILE_REC_DIR);
    }
    for (int i = 0; i < 10000; i++) {
        wchar_t nm[64];
        synth_name(nm, 64);
        add(&fs, dirs[rnd() % 101], nm, (rnd() % 20 == 0) ? FILE_REC_HIDDEN : 0);
    }
    ASSERT(fs.count > 10000, "synthetic store built");

    int mismatches = 0, refined = 0, nonempty = 0;
    for (int trial = 0; trial < 20; trial++) {
        wchar_t base[8], ext[16];
        /* Extend a substring of a real name so most trials have matches. */
        for (;;) {
            uint32_t rec = 101 + rnd() % (fs.count - 101);
            const wchar_t *nm = fs_name(&fs, rec);
            int len = fs.recs[rec].name_len;
            if (len < 5) continue;
            int start = (int)(rnd() % (uint32_t)(len - 4));
            int extra = 1 + (int)(rnd() % 3);
            if (start + 2 + extra > len) continue;
            bool ok = true;
            for (int i = 0; i < 2 + extra; i++) {
                ext[i] = (wchar_t)towlower(nm[start + i]);
                if (i < 2 && ext[i] == L' ') ok = false;
            }
            if (!ok) continue;
            ext[2 + extra] = 0;
            wcsncpy(base, ext, 2);
            base[2] = 0;
            break;
        }

        FileMatchList ml = { 0 };
        FileHit base_hits[32], full[32], ref[32];
        FileSearchOpts first = { 0 };
        first.matches_out = &ml;
        file_search_run(&fs, base, base_hits, 32, &first);
        ASSERT(!ml.overflow, "match list within cap");

        int nf = file_search_run(&fs, ext, full, 32, NULL);
        FileSearchOpts second = { 0 };
        second.candidates = &ml;
        int nr = file_search_run(&fs, ext, ref, 32, &second);
        if (!file_query_is_refinement(base, ext)) {
            ASSERT(0, "extension recognised as refinement");
            mismatches++;
        } else {
            refined++;
        }
        if (nf != nr || memcmp(full, ref, (size_t)nf * sizeof(FileHit)) != 0) mismatches++;
        if (nf > 0) nonempty++;
        file_match_list_free(&ml);
    }
    ASSERT(mismatches == 0, "refined results equal full scan for 20 extensions");
    ASSERT(refined == 20, "all extensions counted as refinements");
    ASSERT(nonempty >= 5, "trials actually exercised matches");

    ASSERT(!file_query_is_refinement(L"ab", L"a"), "shortening is not a refinement");
    ASSERT(!file_query_is_refinement(L"ab", L"ac"), "diverging is not a refinement");
    ASSERT(!file_query_is_refinement(L"ab", L"ab\\x"), "introducing a path term is not a refinement");
    ASSERT(!file_query_is_refinement(L"a", L"ab"), "1-char prev has no usable match list");
    ASSERT(file_query_is_refinement(L"ab", L"ab cd"), "adding a term is a refinement");
    ASSERT(file_query_is_refinement(L"x\\ab", L"x\\abc"), "extending a path term is a refinement");

    /* a refine pass over a list built from a store that later changed must not crash */
    fs_free(&fs);
    return fails;
}

int test_file_search_run(void)
{
    int fails = 0;
    printf("[file_search]\n");
    fails += test_name_tiers();
    fails += test_system_folders();
    fails += test_multi_term_and_path();
    fails += test_hooks_and_cancel();
    fails += test_refine_equivalence();
    printf("[file_search] %d failures\n\n", fails);
    return fails;
}
