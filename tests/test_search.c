#include <stdio.h>
#include <string.h>
#include "search.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { \
        printf("  FAIL: %s (line %d)\n", msg, __LINE__); \
        fails++; \
    } \
} while(0)

static IndexEntry make_entry(const wchar_t *name, const wchar_t *company, const wchar_t *description)
{
    IndexEntry e;
    memset(&e, 0, sizeof(e));
    wcscpy(e.name, name);
    if (company) wcscpy(e.company, company);
    if (description) wcscpy(e.description, description);
    e.type = INDEX_TYPE_APP;
    e.icon = NULL;
    return e;
}

static int test_exact_prefix(void)
{
    int fails = 0;
    printf("  test_exact_prefix...\n");

    int s = search_score(L"fire", L"Firefox");
    ASSERT(s > 0, "prefix should match");

    int s2 = search_score(L"xyz", L"Firefox");
    ASSERT(s2 == 0, "no match should return 0");

    return fails;
}

static int test_case_insensitive(void)
{
    int fails = 0;
    printf("  test_case_insensitive...\n");

    int s1 = search_score(L"FIRE", L"Firefox");
    int s2 = search_score(L"fire", L"Firefox");
    ASSERT(s1 == s2, "case should not matter");
    ASSERT(s1 > 0, "should match");

    return fails;
}

static int test_prefix_beats_substring(void)
{
    int fails = 0;
    printf("  test_prefix_beats_substring...\n");

    int prefix = search_score(L"note", L"Notepad");
    int substr = search_score(L"note", L"OneNote");
    ASSERT(prefix > substr, "prefix match should score higher than substring");

    return fails;
}

static int test_word_boundary(void)
{
    int fails = 0;
    printf("  test_word_boundary...\n");

    int s = search_score(L"ff", L"Firefox");
    ASSERT(s > 0, "ff should match Firefox via word boundary (F + f)");

    return fails;
}

static int test_subsequence(void)
{
    int fails = 0;
    printf("  test_subsequence...\n");

    int s = search_score(L"frf", L"Firefox");
    ASSERT(s > 0, "frf should match Firefox as subsequence");

    return fails;
}

static int test_no_match(void)
{
    int fails = 0;
    printf("  test_no_match...\n");

    int s = search_score(L"zzz", L"Firefox");
    ASSERT(s == 0, "zzz should not match Firefox");

    return fails;
}

static int test_query_results_ordering(void)
{
    int fails = 0;
    printf("  test_query_results_ordering...\n");

    IndexEntry entries[4];
    memset(entries, 0, sizeof(entries));
    wcscpy(entries[0].name, L"Calculator");     entries[0].type = INDEX_TYPE_APP;
    wcscpy(entries[1].name, L"Calendar");       entries[1].type = INDEX_TYPE_APP;
    wcscpy(entries[2].name, L"Recall App");     entries[2].type = INDEX_TYPE_APP;
    wcscpy(entries[3].name, L"Music Player");   entries[3].type = INDEX_TYPE_APP;

    SearchResult results[MAX_RESULTS];
    int count = search_query(L"cal", entries, 4, NULL, results);

    ASSERT(count >= 2, "should find at least 2 matches for 'cal'");
    ASSERT(count <= 3, "Music Player should not match 'cal'");

    return fails;
}

static int test_max_six_results(void)
{
    int fails = 0;
    printf("  test_max_six_results...\n");

    IndexEntry entries[10];
    memset(entries, 0, sizeof(entries));
    for (int i = 0; i < 10; i++) {
        _snwprintf(entries[i].name, 260, L"App%d", i);
        entries[i].type = INDEX_TYPE_APP;
    }

    SearchResult results[MAX_RESULTS];
    int count = search_query(L"App", entries, 10, NULL, results);
    ASSERT(count == MAX_RESULTS, "should cap at 6 results");

    return fails;
}

static int test_exact_full_match(void)
{
    int fails = 0;
    printf("  test_exact_full_match...\n");

    int s = search_score(L"Firefox", L"Firefox");
    ASSERT(s == 2000, "exact full match should return SCORE_EXACT_FULL (2000)");

    int s2 = search_score(L"firefox", L"Firefox");
    ASSERT(s2 == 2000, "case-insensitive exact full match should also return 2000");

    return fails;
}

static int test_typo_tolerance(void)
{
    int fails = 0;
    printf("  test_typo_tolerance...\n");

    IndexEntry entry = make_entry(L"Chrome", NULL, NULL);

    /* "chorme" is a transposition of "chrome" — should typo-match */
    int s = search_score_full(L"chorme", &entry);
    ASSERT(s > 0, "typo 'chorme' should match 'Chrome'");

    /* "ch" is too short for typo matching (qlen < 3) */
    int s2 = search_score_full(L"ch", &entry);
    /* "ch" does prefix-match Chrome, so it returns > 0 via normal scoring */
    /* But let's test a real typo that's too short */
    IndexEntry entry2 = make_entry(L"Zoom", NULL, NULL);
    int s3 = search_score_full(L"zo", &entry2);
    /* "zo" prefix-matches "Zoom" normally, that's fine */
    /* Test that a 2-char non-matching typo doesn't typo-match */
    int s4 = search_score_full(L"oz", &entry2);
    /* "oz" won't prefix/substring/boundary match "Zoom", and is too short for typo */
    ASSERT(s4 == 0, "2-char query should not typo-match");

    return fails;
}

static int test_metadata_search(void)
{
    int fails = 0;
    printf("  test_metadata_search...\n");

    IndexEntry entry = make_entry(L"Firefox", L"Mozilla Corporation", L"Web Browser");

    int s = search_score_full(L"mozilla", &entry);
    ASSERT(s > 0, "'mozilla' should match via company metadata");

    int s2 = search_score_full(L"browser", &entry);
    ASSERT(s2 > 0, "'browser' should match via description metadata");

    /* Name match should still work */
    int s3 = search_score_full(L"fire", &entry);
    ASSERT(s3 > 0, "'fire' should still match via name prefix");

    /* Name match should score higher than metadata */
    ASSERT(s3 > s, "name prefix should score higher than metadata match");

    return fails;
}

static int test_score_ordering(void)
{
    int fails = 0;
    printf("  test_score_ordering...\n");

    int s_chrome = search_score(L"chr", L"Chrome");
    int s_charmap = search_score(L"chr", L"Character Map");
    int s_orch = search_score(L"chr", L"Orchestrator");

    ASSERT(s_chrome > s_charmap, "prefix 'chr' on 'Chrome' should beat subsequence on 'Character Map'");
    ASSERT(s_charmap >= s_orch, "'Character Map' subsequence should be >= 'Orchestrator' subsequence");
    ASSERT(s_chrome > 0, "Chrome should match");
    ASSERT(s_charmap > 0, "Character Map should match");
    ASSERT(s_orch > 0, "Orchestrator should match");

    /* Also test a case where substring clearly beats subsequence */
    int s_substr = search_score(L"pad", L"Notepad");
    int s_subseq = search_score(L"pad", L"Packaged");
    ASSERT(s_substr > s_subseq, "substring 'pad' in 'Notepad' should beat subsequence in 'Packaged'");

    return fails;
}

static int test_minimum_threshold(void)
{
    int fails = 0;
    printf("  test_minimum_threshold...\n");

    /* Subsequence score is 100, which is above threshold 55 */
    int s = search_score(L"frf", L"Firefox");
    ASSERT(s >= 55, "subsequence match should be above minimum threshold");

    /* Verify the score is exactly SCORE_SUBSEQUENCE (100) */
    ASSERT(s == 100, "subsequence should return 100");

    return fails;
}

static int test_initials_consecutive_wins(void)
{
    int fails = 0;
    printf("  test_initials_consecutive_wins...\n");

    int tight = search_score(L"vsc", L"Visual Studio Code");
    int loose = search_score(L"vsc", L"Visual Basic Shell Creator");

    ASSERT(tight > loose, "consecutive initials must beat gapped boundary match");
    ASSERT(tight == 1230, "Visual Studio Code: 800 + 3*10 + 400 = 1230");
    ASSERT(loose == 830,  "Visual Basic Shell Creator: 800 + 3*10 = 830");

    return fails;
}

static int test_initials_skip_no_bonus(void)
{
    int fails = 0;
    printf("  test_initials_skip_no_bonus...\n");

    /* 'vc' skips the 'Studio' word, so no bonus. */
    int s = search_score(L"vc", L"Visual Studio Code");
    ASSERT(s == 820, "vc on Visual Studio Code: 800 + 2*10 = 820 (no bonus)");

    return fails;
}

static int test_initials_single_char_no_bonus(void)
{
    int fails = 0;
    printf("  test_initials_single_char_no_bonus...\n");

    /* 'c' on 'Visual Studio Code' only matches via the word-boundary scan
       (the prefix tier requires the query to match the start of the name).
       Word-boundary tier + 1 match + NO initials bonus (qlen < 2) = 810. */
    int s = search_score(L"c", L"Visual Studio Code");
    ASSERT(s == 810, "1-char word-boundary match must not get initials bonus");

    return fails;
}

static int test_initials_two_char_consecutive(void)
{
    int fails = 0;
    printf("  test_initials_two_char_consecutive...\n");

    /* qlen == 2 is the minimum that should receive the bonus.
       'vs' on 'Visual Studio Code': prefix-check fails ('vs' != first 2 of
       'visual'), so scan falls to the word-boundary tier. Both letters
       land on consecutive words (0, 1) starting from word 0 → bonus applies. */
    int s = search_score(L"vs", L"Visual Studio Code");
    ASSERT(s == 1220, "vs on Visual Studio Code: 800 + 2*10 + 400 = 1220");

    return fails;
}

static int test_path_depth_penalty_curve(void)
{
    int fails = 0;
    printf("  test_path_depth_penalty_curve...\n");

    /* Depth 1: "C:\a.exe" has one '\'. Below the 3-threshold → 0. */
    ASSERT(path_depth_penalty(L"C:\\a.exe") == 0, "depth 1 → 0");

    /* Depth 3: three backslashes, still at threshold → 0. */
    ASSERT(path_depth_penalty(L"C:\\a\\b\\c.exe") == 0, "depth 3 → 0");

    /* Depth 4: -15 per extra level beyond 3 → 15. */
    ASSERT(path_depth_penalty(L"C:\\a\\b\\c\\d.exe") == 15, "depth 4 → 15");

    /* Depth 5 → 30, Depth 6 → 45, Depth 10 → 105. */
    ASSERT(path_depth_penalty(L"C:\\a\\b\\c\\d\\e.exe") == 30, "depth 5 → 30");
    ASSERT(path_depth_penalty(L"C:\\a\\b\\c\\d\\e\\f.exe") == 45, "depth 6 → 45");
    ASSERT(path_depth_penalty(L"C:\\a\\b\\c\\d\\e\\f\\g\\h\\i\\j.exe") == 105, "depth 10 → 105");

    return fails;
}

static int test_path_depth_tiebreak_ordering(void)
{
    int fails = 0;
    printf("  test_path_depth_tiebreak_ordering...\n");

    /* Two identical-name entries scoring in the same tier; only path depth differs.
       Shallow one must rank first. */
    IndexEntry entries[2];
    memset(entries, 0, sizeof(entries));

    wcscpy(entries[0].name, L"Firefox");
    wcscpy(entries[0].path, L"C:\\a\\b\\c\\d\\e\\f\\g\\deep.exe");  /* depth 7 → -60 */
    entries[0].type = INDEX_TYPE_APP;

    wcscpy(entries[1].name, L"Firefox");
    wcscpy(entries[1].path, L"C:\\Program Files\\Firefox\\firefox.exe"); /* depth 3 → 0 */
    entries[1].type = INDEX_TYPE_APP;

    SearchResult results[MAX_RESULTS];
    int count = search_query(L"Firefox", entries, 2, NULL, results);

    ASSERT(count == 2, "both Firefox entries should match");
    ASSERT(results[0].index == 1, "shallow (index 1) must rank before deep (index 0)");

    return fails;
}

static int test_path_depth_preserves_tier_gap(void)
{
    int fails = 0;
    printf("  test_path_depth_preserves_tier_gap...\n");

    /* A prefix match (>=1500) on a deep path must still beat a substring match (~400)
       on a shallow path. Tier gap is ~1100; max realistic penalty at depth 15 is
       (15 - 3) * 15 = 180, which cannot close a ~1100-point tier gap. */
    IndexEntry entries[2];
    memset(entries, 0, sizeof(entries));

    /* Prefix match at depth 15 → should still win. */
    wcscpy(entries[0].name, L"Firefox");
    wcscpy(entries[0].path,
           L"C:\\a\\b\\c\\d\\e\\f\\g\\h\\i\\j\\k\\l\\m\\n\\deep.exe");
    entries[0].type = INDEX_TYPE_APP;

    /* Substring match ("fire" appears mid-name) at depth 3. */
    wcscpy(entries[1].name, L"Campfire Manager");
    wcscpy(entries[1].path, L"C:\\Apps\\Campfire\\cm.exe");
    entries[1].type = INDEX_TYPE_APP;

    SearchResult results[MAX_RESULTS];
    int count = search_query(L"fire", entries, 2, NULL, results);

    ASSERT(count == 2, "both entries should match 'fire'");
    ASSERT(results[0].index == 0,
           "deep prefix match must still beat shallow substring (tier gap preserved)");

    return fails;
}

static int test_path_depth_clamps_to_zero(void)
{
    int fails = 0;
    printf("  test_path_depth_clamps_to_zero...\n");

    /* Subsequence match on "Firefox" via query "frf" scores SCORE_SUBSEQUENCE = 100,
       which passes the SCORE_MIN_THRESHOLD (55) gate. A depth-11 path yields a
       penalty of (11 - 3) * 15 = 120. Raw post-penalty score = -20, which must
       be clamped to 0 — the entry stays in the result set but its base_score is 0. */
    IndexEntry entries[1];
    memset(entries, 0, sizeof(entries));
    wcscpy(entries[0].name, L"Firefox");
    wcscpy(entries[0].path,
           L"C:\\a\\b\\c\\d\\e\\f\\g\\h\\i\\j\\deep.exe"); /* depth 11 */
    entries[0].type = INDEX_TYPE_APP;

    SearchResult results[MAX_RESULTS];
    int count = search_query(L"frf", entries, 1, NULL, results);

    ASSERT(count == 1, "entry should still be included (threshold checks pre-penalty score)");
    ASSERT(results[0].base_score == 0, "post-penalty negative score must clamp to 0");
    ASSERT(results[0].score == 0, "final score with no usage (NULL) also 0");

    return fails;
}

int test_search_run(void)
{
    int fails = 0;
    printf("[search]\n");

    fails += test_exact_prefix();
    fails += test_case_insensitive();
    fails += test_prefix_beats_substring();
    fails += test_word_boundary();
    fails += test_subsequence();
    fails += test_no_match();
    fails += test_query_results_ordering();
    fails += test_max_six_results();
    fails += test_exact_full_match();
    fails += test_typo_tolerance();
    fails += test_metadata_search();
    fails += test_score_ordering();
    fails += test_minimum_threshold();
    fails += test_initials_consecutive_wins();
    fails += test_initials_skip_no_bonus();
    fails += test_initials_two_char_consecutive();
    fails += test_initials_single_char_no_bonus();
    fails += test_path_depth_penalty_curve();
    fails += test_path_depth_tiebreak_ordering();
    fails += test_path_depth_preserves_tier_gap();
    fails += test_path_depth_clamps_to_zero();

    printf("[search] %d failures\n\n", fails);
    return fails;
}
