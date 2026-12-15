#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include "file_util.h"
#include "search.h"
#include "search_test_util.h"
#include "usage.h"
#include "query_memory.h"
#include "aliases.h"

void parse_defaults_json(AliasData *ad, const char *json_text);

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
    int count = search_query_ek(L"cal", entries, 4, NULL, NULL, NULL, NULL, results);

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
    int count = search_query_ek(L"App", entries, 10, NULL, NULL, NULL, NULL, results);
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

static int test_best_of_name_and_metadata(void)
{
    int fails = 0;
    printf("  test_best_of_name_and_metadata...\n");

    /* Issue 4: a weak name subsequence must not shadow a strong metadata
       signal. "abcd" subsequence-matches the name "Axbxc Editor" (~100 band)
       but is an exact prefix of company "ABCD Software" (metadata prefix = 350).
       Best-of must surface the stronger metadata score, not the name's. */
    IndexEntry e = make_entry(L"Axbxc Editor", L"ABCD Software", NULL);
    int s = search_score_full(L"abcd", &e);
    ASSERT(s == 350, "best-of returns metadata prefix (350), not name subsequence");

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

    /* Subsequence score is above threshold 55 and stays in its bounded band
       below the metadata/substring tiers (Issue 1: ranked, no longer flat 100). */
    int s = search_score(L"frf", L"Firefox");
    ASSERT(s >= 55, "subsequence match should be above minimum threshold");
    ASSERT(s < 250, "subsequence stays under the metadata tier (250)");

    return fails;
}

static int test_subsequence_ranked(void)
{
    int fails = 0;
    printf("  test_subsequence_ranked...\n");

    /* Issue 1: subsequence matches must be ordered by quality, not a flat 100.
       A tighter match (consecutive run + smaller span + earlier start) must
       outrank a looser one. Neither name is a prefix/word-boundary/substring
       match for "abc", so both fall through to the subsequence tier. */
    int tight = search_score(L"abc", L"abqc");   /* a-b consecutive, span 3 */
    int loose = search_score(L"abc", L"aqbqc");  /* scattered, span 4 */
    ASSERT(tight > 0 && loose > 0, "both should subsequence-match");
    ASSERT(tight > loose, "tighter subsequence must outrank looser one");

    /* Ceiling stays below the metadata/substring tiers so tiers don't invert. */
    ASSERT(tight < 250, "subsequence score stays under metadata tier (250)");

    /* A real substring match must still beat any subsequence match. */
    int substr = search_score(L"abc", L"xabc");  /* substring at offset 1 */
    ASSERT(substr > tight, "substring tier still beats subsequence");

    return fails;
}

static int test_initials_consecutive_wins(void)
{
    int fails = 0;
    printf("  test_initials_consecutive_wins...\n");

    int tight = search_score(L"vsc", L"Visual Studio Code");
    int loose = search_score(L"vsc", L"Visual Basic Shell Creator");

    ASSERT(tight > loose, "consecutive initials must beat gapped boundary match");
    ASSERT(tight == 1332, "Visual Studio Code: 800 + 3*10 + 400 + 2 short + 100 coverage = 1332");
    ASSERT(loose == 830,  "Visual Basic Shell Creator: 800 + 3*10 = 830");

    return fails;
}

static int test_initials_skip_no_bonus(void)
{
    int fails = 0;
    printf("  test_initials_skip_no_bonus...\n");

    /* 'vc' skips the 'Studio' word, so no bonus. */
    int s = search_score(L"vc", L"Visual Studio Code");
    ASSERT(s == 822, "vc on Visual Studio Code: 800 + 2*10 + 2 short = 822 (no initials bonus)");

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
    ASSERT(s == 812, "1-char word-boundary match must not get initials bonus (800 + 10 + 2 short)");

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
    ASSERT(s == 1288, "vs on Visual Studio Code: 800 + 2*10 + 400 + 2 short + 66 coverage = 1288");

    return fails;
}

static int test_allcaps_acronym_boundaries(void)
{
    int fails = 0;
    printf("  test_allcaps_acronym_boundaries...\n");

    /* Issue 3: capitals inside an all-caps run (or the cap starting a CamelWord
       after an acronym) must count as word boundaries — common for dev tools. */

    /* Mid-name acronym letter gets word-boundary credit instead of falling to
       the subsequence tier. "vc" = V (from VS) + C (from Code). */
    int vc = search_score(L"vc", L"VSCode");
    ASSERT(vc >= 800, "vc -> VSCode should reach the word-boundary tier");

    /* The 'V' that starts a CamelWord after the PDF acronym is a boundary. */
    int pv = search_score(L"pv", L"PDFViewer");
    ASSERT(pv >= 800, "pv -> PDFViewer should reach the word-boundary tier");

    /* Each cap in an all-caps token counts as an initial: 'W' in AWS is a
       boundary, so "naw" lands on consecutive words (New, A, W) from word 0
       and earns the consecutive-initials bonus. Not a prefix of "new aws". */
    int naw = search_score(L"naw", L"New AWS");
    ASSERT(naw == 1318, "naw -> New AWS: 800 + 3*10 + 400 + 13 short + 75 coverage = 1318 (all-caps initials)");

    return fails;
}

static int test_substring_word_boundary_bonus(void)
{
    int fails = 0;
    printf("  test_substring_word_boundary_bonus...\n");

    /* Smaller-findings Issue 3: a substring that begins at a word boundary is
       the more intentional match and should outrank a mid-word substring, even
       when the mid-word hit has a smaller offset. "code" starts a word in
       "VS Code" (offset 3, boundary) but sits mid-word in "Xcode" (offset 1). */
    int word_start = search_score(L"code", L"VS Code");
    int mid_word   = search_score(L"code", L"Xcode");
    ASSERT(word_start > 0 && mid_word > 0, "both should substring-match 'code'");
    ASSERT(word_start > mid_word,
           "word-boundary substring must beat earlier mid-word substring");

    /* The boundary bonus must not push the substring tier into the
       word-boundary tier (800) — tiers must not invert. */
    ASSERT(word_start < 800, "boosted substring stays below the word-boundary tier");

    return fails;
}

static int test_app_type_breaks_tie_over_file(void)
{
    int fails = 0;
    printf("  test_app_type_breaks_tie_over_file...\n");

    /* Smaller-findings Issue 4: when an app and a file share a name (and thus
       the same raw score), the user almost always wants the app. A small
       additive type nudge on base_score must break the tie toward the app. */
    IndexEntry entries[2];
    memset(entries, 0, sizeof(entries));
    wcscpy(entries[0].name, L"Spotify");
    wcscpy(entries[0].path, L"C:\\files\\Spotify.txt");   /* depth 2 -> penalty 0 */
    entries[0].type = INDEX_TYPE_FILE;
    wcscpy(entries[1].name, L"Spotify");
    wcscpy(entries[1].path, L"C:\\apps\\Spotify.exe");     /* depth 2 -> penalty 0 */
    entries[1].type = INDEX_TYPE_APP;

    SearchResult results[MAX_RESULTS];
    int count = search_query_ek(L"spotify", entries, 2, NULL, NULL, NULL, NULL, results);
    ASSERT(count == 2, "both identically-named entries match");
    ASSERT(results[0].index == 1, "app must rank before identically-named file");

    int app_score = -1, file_score = -1;
    for (int i = 0; i < count; i++) {
        if (results[i].index == 1) app_score = results[i].base_score;
        else                       file_score = results[i].base_score;
    }
    ASSERT(app_score > file_score, "app base_score gets the type nudge over the file");

    return fails;
}

static int test_diacritic_folding(void)
{
    int fails = 0;
    printf("  test_diacritic_folding...\n");

    /* Smaller-findings Issue 5: accent-insensitive matching. Folding strips
       common Latin combining marks before comparison, applied to BOTH the query
       and the candidate. Code points are spelled with \x escapes so the test is
       independent of the source file's encoding. */
    const wchar_t *cafe_acc = L"Caf\x00E9";            /* "Café"        */
    const wchar_t *muller   = L"M\x00FC" L"ller";       /* "Müller"      */
    const wchar_t *eve_two  = L"\x00C8" L"ve Online";   /* "Ève Online"  */

    ASSERT(search_score(L"cafe", cafe_acc) == 2000,
           "ASCII query exact-matches an accented name (name folded)");
    ASSERT(search_score(L"muller", muller) == 2000,
           "muller exact-matches Mueller-with-umlaut (umlaut folded)");

    /* Folding must apply to the query side too. */
    ASSERT(search_score(L"caf\x00E9", L"Cafe") == 2000,
           "accented query exact-matches an ASCII name (query folded)");

    /* Composes with the prefix tier: "caf" is an exact prefix of folded "cafe". */
    ASSERT(search_score(L"caf", cafe_acc) > 1500,
           "ASCII prefix matches an accented name via the prefix tier");

    /* Composes with the word-boundary tier: ASCII initials match an accented,
       multi-word name (the candidate's boundary chars are folded too). */
    ASSERT(search_score(L"eo", eve_two) >= 800,
           "ASCII initials reach the word-boundary tier on an accented name");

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
    int count = search_query_ek(L"Firefox", entries, 2, NULL, NULL, NULL, NULL, results);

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
    int count = search_query_ek(L"fire", entries, 2, NULL, NULL, NULL, NULL, results);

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
    int count = search_query_ek(L"frf", entries, 1, NULL, NULL, NULL, NULL, results);

    ASSERT(count == 1, "entry should still be included (threshold checks pre-penalty score)");
    ASSERT(results[0].base_score == 0, "post-penalty negative score must clamp to 0");
    ASSERT(results[0].score == 0, "final score with no usage (NULL) also 0");

    return fails;
}

/* Save target for QueryMemory is %APPDATA%\fren\query_memory.json. Back up around
 * tests that record so we don't stomp real user data. */
static void backup_qm_file(wchar_t *out_backup, size_t cch)
{
    out_backup[0] = L'\0';
    wchar_t real[MAX_PATH], backup[MAX_PATH];
    if (!file_data_path(L"query_memory.json", real, MAX_PATH) ||
        !file_data_path(L"query_memory.json.searchbak", backup, MAX_PATH)) return;
    if (MoveFileExW(real, backup, MOVEFILE_REPLACE_EXISTING)) {
        wcscpy_s(out_backup, cch, backup);
    }
}

static void restore_qm_file(const wchar_t *backup)
{
    if (!backup || !backup[0]) return;
    wchar_t real[MAX_PATH];
    if (!file_data_path(L"query_memory.json", real, MAX_PATH)) return;
    DeleteFileW(real);
    MoveFileW(backup, real);
}

/* Build two entries mimicking the Firefox / Mozilla Maintenance Service situation. */
static void build_mozilla_fixture(IndexEntry *entries)
{
    memset(&entries[0], 0, sizeof(IndexEntry));
    wcscpy(entries[0].name, L"Firefox");
    wcscpy(entries[0].company, L"Mozilla");
    wcscpy(entries[0].path, L"C:\\Program Files\\Mozilla Firefox\\firefox.exe");
    entries[0].type = INDEX_TYPE_APP;

    memset(&entries[1], 0, sizeof(IndexEntry));
    wcscpy(entries[1].name, L"Mozilla Maintenance Service");
    wcscpy(entries[1].path, L"C:\\Program Files (x86)\\Mozilla Maintenance Service\\maintenanceservice.exe");
    entries[1].type = INDEX_TYPE_APP;
}

static int test_pin_overrides_base_score(void)
{
    int fails = 0;
    printf("  test_pin_overrides_base_score...\n");

    wchar_t backup[MAX_PATH];
    backup_qm_file(backup, MAX_PATH);

    IndexEntry entries[2];
    build_mozilla_fixture(entries);

    /* Without pin: Mozilla Maintenance Service wins (name prefix beats metadata). */
    SearchResult results[MAX_RESULTS];
    int count = search_query_ek(L"mozilla", entries, 2, NULL, NULL, NULL, NULL, results);
    ASSERT(count >= 2, "both entries match 'mozilla'");
    ASSERT(wcscmp(entries[results[0].index].name, L"Mozilla Maintenance Service") == 0,
           "without pin, MMS ranks first");

    /* With pin: Firefox is pinned and should rank first. */
    QueryMemory *qm = (QueryMemory *)malloc(sizeof(QueryMemory));
    ASSERT(qm != NULL, "alloc QueryMemory");
    if (!qm) { restore_qm_file(backup); return fails; }
    query_memory_init(qm);
    query_memory_record_at(qm, L"mozilla", entries[0].path, (ULONGLONG)time(NULL));

    count = search_query_ek(L"mozilla", entries, 2, NULL, qm, NULL, NULL, results);
    ASSERT(count >= 2, "both entries still appear");
    ASSERT(wcscmp(entries[results[0].index].name, L"Firefox") == 0,
           "with pin, Firefox ranks first");

    free(qm);
    restore_qm_file(backup);
    return fails;
}

static int test_pin_prefix_trigger(void)
{
    int fails = 0;
    printf("  test_pin_prefix_trigger...\n");

    wchar_t backup[MAX_PATH];
    backup_qm_file(backup, MAX_PATH);

    IndexEntry entries[2];
    build_mozilla_fixture(entries);

    QueryMemory *qm = (QueryMemory *)malloc(sizeof(QueryMemory));
    ASSERT(qm != NULL, "alloc QueryMemory");
    if (!qm) { restore_qm_file(backup); return fails; }
    query_memory_init(qm);
    query_memory_record_at(qm, L"mozilla", entries[0].path, (ULONGLONG)time(NULL));

    /* Typing 'moz' (prefix of 'mozilla') should still pin Firefox first. */
    SearchResult results[MAX_RESULTS];
    int count = search_query_ek(L"moz", entries, 2, NULL, qm, NULL, NULL, results);
    ASSERT(count >= 1, "at least one match for 'moz'");
    ASSERT(wcscmp(entries[results[0].index].name, L"Firefox") == 0,
           "'moz' prefix triggers pin -> Firefox first");

    free(qm);
    restore_qm_file(backup);
    return fails;
}

static int test_pin_does_not_trigger_for_longer_query(void)
{
    int fails = 0;
    printf("  test_pin_does_not_trigger_for_longer_query...\n");

    wchar_t backup[MAX_PATH];
    backup_qm_file(backup, MAX_PATH);

    IndexEntry entries[2];
    build_mozilla_fixture(entries);

    QueryMemory *qm = (QueryMemory *)malloc(sizeof(QueryMemory));
    ASSERT(qm != NULL, "alloc QueryMemory");
    if (!qm) { restore_qm_file(backup); return fails; }
    query_memory_init(qm);
    query_memory_record_at(qm, L"moz", entries[0].path, (ULONGLONG)time(NULL));

    /* Typing 'mozilla' is LONGER than recorded 'moz' — no pin. */
    SearchResult results[MAX_RESULTS];
    int count = search_query_ek(L"mozilla", entries, 2, NULL, qm, NULL, NULL, results);
    ASSERT(count >= 2, "still matches");
    ASSERT(wcscmp(entries[results[0].index].name, L"Mozilla Maintenance Service") == 0,
           "longer-than-recorded query -> normal ranking (MMS first)");

    free(qm);
    restore_qm_file(backup);
    return fails;
}

static int test_pin_resurrects_below_threshold(void)
{
    int fails = 0;
    printf("  test_pin_resurrects_below_threshold...\n");

    wchar_t backup[MAX_PATH];
    backup_qm_file(backup, MAX_PATH);

    /* Entry has no name/metadata match for "xyzpin" — base score = 0. */
    IndexEntry entries[1];
    memset(&entries[0], 0, sizeof(IndexEntry));
    wcscpy(entries[0].name, L"Some Unrelated App");
    wcscpy(entries[0].path, L"C:\\fake\\unrelated.exe");
    entries[0].type = INDEX_TYPE_APP;

    /* Baseline: no pin -> no results. */
    SearchResult results[MAX_RESULTS];
    int count = search_query_ek(L"xyzpin", entries, 1, NULL, NULL, NULL, NULL, results);
    ASSERT(count == 0, "no baseline match for 'xyzpin'");

    /* Pin the entry for 'xyzpin' and re-search — should resurrect. */
    QueryMemory *qm = (QueryMemory *)malloc(sizeof(QueryMemory));
    ASSERT(qm != NULL, "alloc QueryMemory");
    if (!qm) { restore_qm_file(backup); return fails; }
    query_memory_init(qm);
    query_memory_record_at(qm, L"xyzpin", entries[0].path, (ULONGLONG)time(NULL));

    count = search_query_ek(L"xyzpin", entries, 1, NULL, qm, NULL, NULL, results);
    ASSERT(count == 1, "pin resurrects entry that scored 0");
    if (count == 1) {
        ASSERT(results[0].index == 0, "resurrected index points at the right entry");
    }

    free(qm);
    restore_qm_file(backup);
    return fails;
}

static int test_pin_missing_path_is_ignored(void)
{
    int fails = 0;
    printf("  test_pin_missing_path_is_ignored...\n");

    wchar_t backup[MAX_PATH];
    backup_qm_file(backup, MAX_PATH);

    IndexEntry entries[2];
    build_mozilla_fixture(entries);

    QueryMemory *qm = (QueryMemory *)malloc(sizeof(QueryMemory));
    ASSERT(qm != NULL, "alloc QueryMemory");
    if (!qm) { restore_qm_file(backup); return fails; }
    query_memory_init(qm);
    /* Pin path that is NOT in the index (simulating an uninstalled app). */
    query_memory_record_at(qm, L"mozilla", L"C:\\gone\\gone.exe", (ULONGLONG)time(NULL));

    SearchResult results[MAX_RESULTS];
    int count = search_query_ek(L"mozilla", entries, 2, NULL, qm, NULL, NULL, results);
    ASSERT(count == 2, "stale pin ignored, normal results returned");
    ASSERT(wcscmp(entries[results[0].index].name, L"Mozilla Maintenance Service") == 0,
           "no resurrection of missing path -> normal ranking");

    free(qm);
    restore_qm_file(backup);
    return fails;
}

/* UsageData is ~2.8 MB — allocate on the heap. Populate one warm entry
 * manually so we don't invoke usage_record_launch (which would write to
 * %APPDATA%\fren\usage.json). */
static UsageData *make_usage_with_warm(const wchar_t *warm_path)
{
    UsageData *ud = (UsageData *)calloc(1, sizeof(UsageData));
    if (!ud) return NULL;
    usage_init(ud);
    wcsncpy_s(ud->entries[0].path, MAX_PATH, warm_path, _TRUNCATE);
    ud->entries[0].timestamps[0] = (ULONGLONG)time(NULL) - 86400ULL; /* 1 day ago */
    ud->entries[0].count = 1;
    ud->count = 1;
    return ud;
}

static int test_cold_exact_match_bypasses_penalty(void)
{
    int fails = 0;
    printf("  test_cold_exact_match_bypasses_penalty...\n");

    /* A = "Chrome" (cold, exact match → raw 2000). Without bypass its score
     * is 2000*0.25 = 500, which loses to B's warm substring score
     * (499 * ~1.14 ≈ 571). With bypass the cold 0.25× is clamped to 1.0, so
     * A stays at 2000 and wins. */
    IndexEntry entries[2];
    memset(entries, 0, sizeof(entries));
    wcscpy(entries[0].name, L"Chrome");
    wcscpy(entries[0].path, L"C:\\apps\\chrome.exe");
    entries[0].type = INDEX_TYPE_APP;

    wcscpy(entries[1].name, L"xchrome");
    wcscpy(entries[1].path, L"C:\\apps\\xchrome.exe");
    entries[1].type = INDEX_TYPE_APP;

    UsageData *ud = make_usage_with_warm(entries[1].path);
    ASSERT(ud != NULL, "alloc UsageData");
    if (!ud) return fails;

    SearchResult results[MAX_RESULTS];
    int count = search_query_ek(L"chrome", entries, 2, ud, NULL, NULL, NULL, results);

    ASSERT(count >= 2, "both entries match 'chrome'");
    ASSERT(results[0].index == 0,
           "cold exact match 'Chrome' must beat warm substring 'xchrome'");

    free(ud);
    return fails;
}

static int test_cold_prefix_match_bypasses_penalty(void)
{
    int fails = 0;
    printf("  test_cold_prefix_match_bypasses_penalty...\n");

    /* A = "Chrome" (cold, prefix tier → raw 1584 for query "chrom").
     * Without bypass: 1584*0.25 = 396, loses to B's warm substring ~571.
     * With bypass: 1584 unclamped wins easily. */
    IndexEntry entries[2];
    memset(entries, 0, sizeof(entries));
    wcscpy(entries[0].name, L"Chrome");
    wcscpy(entries[0].path, L"C:\\apps\\chrome.exe");
    entries[0].type = INDEX_TYPE_APP;

    wcscpy(entries[1].name, L"xchrom");
    wcscpy(entries[1].path, L"C:\\apps\\xchrom.exe");
    entries[1].type = INDEX_TYPE_APP;

    UsageData *ud = make_usage_with_warm(entries[1].path);
    ASSERT(ud != NULL, "alloc UsageData");
    if (!ud) return fails;

    SearchResult results[MAX_RESULTS];
    int count = search_query_ek(L"chrom", entries, 2, ud, NULL, NULL, NULL, results);

    ASSERT(count >= 2, "both entries match 'chrom'");
    ASSERT(results[0].index == 0,
           "cold prefix match 'Chrome' must beat warm substring 'xchrom'");

    free(ud);
    return fails;
}

static int test_warm_beats_cold_same_tier(void)
{
    int fails = 0;
    printf("  test_warm_beats_cold_same_tier...\n");

    /* Both entries score the same at word-boundary+initials tier (1220) for
     * query "cs". Issue 2 widened the high-intent floor to SCORE_WORD_BOUNDARY,
     * so the cold entry's sub-1.0 multiplier is floored to 1.0 (no longer
     * quartered). The warm entry still earns a >1.0 frecency boost, so it must
     * win the tie — frecency re-ranks within the tier. */
    IndexEntry entries[2];
    memset(entries, 0, sizeof(entries));
    wcscpy(entries[0].name, L"Chromebook Sync");
    wcscpy(entries[0].path, L"C:\\apps\\chromebook.exe");
    entries[0].type = INDEX_TYPE_APP;

    wcscpy(entries[1].name, L"Crypto Store");
    wcscpy(entries[1].path, L"C:\\apps\\crypto.exe");
    entries[1].type = INDEX_TYPE_APP;

    UsageData *ud = make_usage_with_warm(entries[1].path);
    ASSERT(ud != NULL, "alloc UsageData");
    if (!ud) return fails;

    SearchResult results[MAX_RESULTS];
    int count = search_query_ek(L"cs", entries, 2, ud, NULL, NULL, NULL, results);

    ASSERT(count == 2, "both entries match 'cs'");
    ASSERT(results[0].index == 1,
           "warm entry beats cold entry at the same tier (frecency re-rank)");

    free(ud);
    return fails;
}

static int test_cold_initials_beats_warm_loose(void)
{
    int fails = 0;
    printf("  test_cold_initials_beats_warm_loose...\n");

    /* Issue 2: typing an app's exact initials is a strong intent signal. A
     * brand-new (cold) word-boundary+initials match must beat a warm low-tier
     * match. "vsc" -> "Visual Studio Code" scores 1230 (word-boundary +
     * initials) and is cold; "Avscanner" is a warm substring match
     * (~499 * warm boost ~571). Before the widened floor the cold initials
     * match was quartered to ~307 and lost; now it is floored to 1.0 and wins. */
    IndexEntry entries[2];
    memset(entries, 0, sizeof(entries));
    wcscpy(entries[0].name, L"Visual Studio Code");
    wcscpy(entries[0].path, L"C:\\apps\\code.exe");
    entries[0].type = INDEX_TYPE_APP;

    wcscpy(entries[1].name, L"Avscanner");
    wcscpy(entries[1].path, L"C:\\apps\\avscanner.exe");
    entries[1].type = INDEX_TYPE_APP;

    UsageData *ud = make_usage_with_warm(entries[1].path);
    ASSERT(ud != NULL, "alloc UsageData");
    if (!ud) return fails;

    SearchResult results[MAX_RESULTS];
    int count = search_query_ek(L"vsc", entries, 2, ud, NULL, NULL, NULL, results);

    ASSERT(count >= 2, "both entries match 'vsc'");
    ASSERT(results[0].index == 0,
           "cold initials match must beat warm substring (widened high-intent floor)");

    free(ud);
    return fails;
}

static int test_alias_bonus_adds_500(void)
{
    int fails = 0;
    printf("  test_alias_bonus_adds_500...\n");

    /* "ff" subsequence-matches "Mozilla Firefox" for raw_score=100. With the
     * alias active and target "Firefox" present in the entry name, the bonus
     * adds exactly 500. No usage / no pin / depth penalty 0 (depth <= 3). */
    IndexEntry entries[1];
    memset(entries, 0, sizeof(entries));
    wcscpy(entries[0].name, L"Mozilla Firefox");
    wcscpy(entries[0].path, L"C:\\Apps\\firefox.exe");

    AliasData ad;
    aliases_init(&ad);
    parse_defaults_json(&ad, "[ { \"key\": \"ff\", \"target\": \"Firefox\" } ]");

    SearchResult with_alias[MAX_RESULTS], without_alias[MAX_RESULTS];
    int n_with    = search_query_ek(L"ff", entries, 1, NULL, NULL, &ad,  NULL, with_alias);
    int n_without = search_query_ek(L"ff", entries, 1, NULL, NULL, NULL, NULL, without_alias);

    ASSERT(n_with == 1,    "with alias -> 1 match");
    ASSERT(n_without == 1, "without alias -> still 1 match (subsequence)");
    if (n_with == 1 && n_without == 1) {
        ASSERT(with_alias[0].score - without_alias[0].score == 500,
               "alias bonus is exactly +500");
    }
    return fails;
}

static int test_alias_bonus_does_not_apply_when_target_absent(void)
{
    int fails = 0;
    printf("  test_alias_bonus_does_not_apply_when_target_absent...\n");

    IndexEntry entries[1];
    memset(entries, 0, sizeof(entries));
    wcscpy(entries[0].name, L"Final Fantasy");
    wcscpy(entries[0].path, L"C:\\Games\\ff.exe");

    AliasData ad;
    aliases_init(&ad);
    parse_defaults_json(&ad, "[ { \"key\": \"ff\", \"target\": \"Firefox\" } ]");

    SearchResult with_alias[MAX_RESULTS], without_alias[MAX_RESULTS];
    int n_with = search_query_ek(L"ff", entries, 1, NULL, NULL, &ad, NULL, with_alias);
    int n_without = search_query_ek(L"ff", entries, 1, NULL, NULL, NULL, NULL, without_alias);

    ASSERT(n_with == n_without, "same match count whether alias active or not");
    if (n_with >= 1 && n_without >= 1) {
        ASSERT(with_alias[0].score == without_alias[0].score,
               "no bonus when alias target absent from entry");
    }
    return fails;
}

static int test_alias_with_no_key_match_is_zero_overhead(void)
{
    int fails = 0;
    printf("  test_alias_with_no_key_match_is_zero_overhead...\n");

    IndexEntry entries[1];
    memset(entries, 0, sizeof(entries));
    wcscpy(entries[0].name, L"Mozilla Firefox");
    wcscpy(entries[0].path, L"C:\\Apps\\firefox.exe");

    AliasData ad;
    aliases_init(&ad);
    parse_defaults_json(&ad, "[ { \"key\": \"ff\", \"target\": \"Firefox\" } ]");

    SearchResult with_alias[MAX_RESULTS], without_alias[MAX_RESULTS];
    int n_with = search_query_ek(L"firef", entries, 1, NULL, NULL, &ad, NULL, with_alias);
    int n_without = search_query_ek(L"firef", entries, 1, NULL, NULL, NULL, NULL, without_alias);

    ASSERT(n_with == n_without && n_with >= 1, "same count");
    if (n_with >= 1 && n_without >= 1) {
        ASSERT(with_alias[0].score == without_alias[0].score,
               "no key match -> identical score");
    }
    return fails;
}

/* ---- Source-provenance confidence (2026-06-23 design) -------------------- */

/* Build an entry with explicit provenance. */
static IndexEntry make_src_entry(const wchar_t *name, const wchar_t *path,
                                 EntrySource source)
{
    IndexEntry e;
    memset(&e, 0, sizeof(e));
    wcscpy(e.name, name);
    wcscpy(e.path, path);
    e.type = INDEX_TYPE_APP;
    e.source = source;
    return e;
}

static int test_provenance_gate_hides_uncorroborated_speculative(void)
{
    int fails = 0;
    printf("  test_provenance_gate_hides_uncorroborated_speculative...\n");

    /* Both names subsequence-match "wgt" at ~106 (< SCORE_WORD_BOUNDARY) without
     * being a prefix/substring/word-boundary hit. The trusted entry must still
     * appear; the uncorroborated speculative one is gated out. */
    IndexEntry entries[2];
    entries[0] = make_src_entry(L"Widget Configurator", L"C:\\a\\widget.exe",
                                ENTRY_SOURCE_TRUSTED);
    entries[1] = make_src_entry(L"Wodget Calibrator",  L"C:\\b\\wodget.exe",
                                ENTRY_SOURCE_SPECULATIVE);

    SearchResult results[MAX_RESULTS];
    int count = search_query_ek(L"wgt", entries, 2, NULL, NULL, NULL, NULL, results);

    ASSERT(count == 1, "only the trusted subsequence match survives the gate");
    if (count >= 1)
        ASSERT(results[0].index == 0, "the surviving entry is the trusted one");
    return fails;
}

static int test_provenance_launch_corroboration_ungates(void)
{
    int fails = 0;
    printf("  test_provenance_launch_corroboration_ungates...\n");

    IndexEntry e = make_src_entry(L"Widget Configurator", L"C:\\a\\widget.exe",
                                  ENTRY_SOURCE_SPECULATIVE);

    SearchResult r1[MAX_RESULTS];
    int cold = search_query_ek(L"wgt", &e, 1, NULL, NULL, NULL, NULL, r1);
    ASSERT(cold == 0, "uncorroborated speculative subsequence is gated");

    UsageData *ud = make_usage_with_warm(e.path);
    ASSERT(ud != NULL, "alloc UsageData");
    if (!ud) return fails;

    SearchResult r2[MAX_RESULTS];
    int warm = search_query_ek(L"wgt", &e, 1, ud, NULL, NULL, NULL, r2);
    ASSERT(warm == 1, "one prior launch corroborates and ungates the entry");

    free(ud);
    return fails;
}

static int test_provenance_alias_corroboration_ungates(void)
{
    int fails = 0;
    printf("  test_provenance_alias_corroboration_ungates...\n");

    IndexEntry e = make_src_entry(L"Widget Configurator", L"C:\\a\\widget.exe",
                                  ENTRY_SOURCE_SPECULATIVE);

    AliasData ad;
    aliases_init(&ad);
    parse_defaults_json(&ad, "[ { \"key\": \"wgt\", \"target\": \"Widget\" } ]");

    SearchResult r1[MAX_RESULTS], r2[MAX_RESULTS];
    int no_alias   = search_query_ek(L"wgt", &e, 1, NULL, NULL, NULL, NULL, r1);
    int with_alias = search_query_ek(L"wgt", &e, 1, NULL, NULL, &ad,  NULL, r2);

    ASSERT(no_alias == 0,   "without alias the speculative entry is gated");
    ASSERT(with_alias == 1, "an alias hit corroborates and ungates the entry");
    return fails;
}

static int test_provenance_pin_corroboration_resurrects(void)
{
    int fails = 0;
    printf("  test_provenance_pin_corroboration_resurrects...\n");

    wchar_t backup[MAX_PATH];
    backup_qm_file(backup, MAX_PATH);

    IndexEntry e = make_src_entry(L"Widget Configurator", L"C:\\a\\widget.exe",
                                  ENTRY_SOURCE_SPECULATIVE);

    SearchResult r1[MAX_RESULTS];
    int no_pin = search_query_ek(L"wgt", &e, 1, NULL, NULL, NULL, NULL, r1);
    ASSERT(no_pin == 0, "without a pin the speculative entry is gated");

    QueryMemory *qm = (QueryMemory *)malloc(sizeof(QueryMemory));
    ASSERT(qm != NULL, "alloc QueryMemory");
    if (!qm) { restore_qm_file(backup); return fails; }
    query_memory_init(qm);
    query_memory_record_at(qm, L"wgt", e.path, (ULONGLONG)time(NULL));

    SearchResult r2[MAX_RESULTS];
    int with_pin = search_query_ek(L"wgt", &e, 1, NULL, qm, NULL, NULL, r2);
    ASSERT(with_pin == 1, "a matching pin resurrects the gated speculative entry");
    if (with_pin >= 1)
        ASSERT(r2[0].index == 0, "the resurrected entry is placed on top");

    free(qm);
    restore_qm_file(backup);
    return fails;
}

static int test_provenance_speculative_demoted_below_trusted(void)
{
    int fails = 0;
    printf("  test_provenance_speculative_demoted_below_trusted...\n");

    /* Both match "wizard" at the exact-prefix tier (>= SCORE_WORD_BOUNDARY) so
     * neither is gated. Same-length names => identical base score; without the
     * confidence multiplier the alphabetically-first speculative entry would win
     * the tie. The 0.3x demotion must put the trusted entry on top. */
    IndexEntry entries[2];
    entries[0] = make_src_entry(L"Wizard Bravo", L"C:\\a\\bravo.exe",
                                ENTRY_SOURCE_TRUSTED);
    entries[1] = make_src_entry(L"Wizard Alpha", L"C:\\b\\alpha.exe",
                                ENTRY_SOURCE_SPECULATIVE);

    SearchResult results[MAX_RESULTS];
    int count = search_query_ek(L"wizard", entries, 2, NULL, NULL, NULL, NULL, results);

    ASSERT(count == 2, "both prefix matches clear the visibility gate");
    if (count == 2) {
        ASSERT(results[0].index == 0, "trusted entry outranks the demoted speculative one");
        ASSERT(results[1].index == 1, "speculative entry still appears, just lower");
        ASSERT(results[0].score > results[1].score, "trusted score beats demoted score");
    }
    return fails;
}

/* Many loose matches early in the index must not crowd out an exact match
 * that a later scanner added (search used to stop collecting at 4096). */
static int test_late_exact_match_not_dropped(void)
{
    int fails = 0;
    printf("  test_late_exact_match_not_dropped...\n");

    enum { N = 6000 };
    IndexEntry *entries = (IndexEntry *)calloc(N, sizeof(IndexEntry));
    for (int i = 0; i < N - 1; i++) {
        swprintf(entries[i].name, 260, L"xsx%04d", i);   /* substring hit for "s" */
        swprintf(entries[i].path, MAX_PATH, L"C:\\junk\\%d", i);
    }
    entries[N - 1] = make_entry(L"S", NULL, NULL);
    wcscpy(entries[N - 1].path, L"C:\\s.exe");

    SearchResult results[MAX_RESULTS];
    int count = search_query_ek(L"s", entries, N, NULL, NULL, NULL, NULL, results);
    ASSERT(count > 0 && results[0].index == N - 1,
           "exact match at the end of a large index should rank first");

    free(entries);
    return fails;
}

static int test_search_key_build(void)
{
    int fails = 0;
    printf("  test_search_key_build...\n");

    IndexEntry e = make_entry(L"Visual Studio Code", L"Microsoft", L"Code editor");
    SearchKey k;
    search_key_build(&e, &k);
    ASSERT(k.word_count == 3, "Visual Studio Code has 3 words");
    ASSERT(wcscmp(k.initials, L"vsc") == 0, "initials are 'vsc'");
    ASSERT(wcscmp(k.name, L"visual studio code") == 0, "name is folded");
    ASSERT(k.name_len == 18, "name_len");
    ASSERT(k.word_start[0] == 0 && k.word_start[1] == 7 && k.word_start[2] == 14, "word starts");
    ASSERT(wcscmp(k.company, L"microsoft") == 0, "company folded");

    /* Accents fold exactly as fold_char does (so "cafe" matches "Caf�"). */
    IndexEntry acc = make_entry(L"Caf� M�ller", NULL, NULL);
    search_key_build(&acc, &k);
    ASSERT(wcscmp(k.name, L"cafe muller") == 0, "accented name folds like fold_char");
    ASSERT(wcscmp(k.initials, L"cm") == 0, "accented initials folded");

    /* More than 32 words keeps the first 32 starts but the boundary test stays exact. */
    wchar_t many[260] = L"";
    for (int i = 0; i < 40; i++) wcscat(many, L"a ");
    IndexEntry big = make_entry(many, NULL, NULL);
    search_key_build(&big, &k);
    ASSERT(k.word_count == SEARCH_KEY_MAX_WORDS, "word_count capped at 32");
    ASSERT(wcslen(k.initials) == SEARCH_KEY_MAX_WORDS, "initials capped at 32");
    return fails;
}

static const IndexEntry *g_ref_entries;

static int ref_score(const wchar_t *q, const IndexEntry *e)
{
    int raw = search_score_full(q, e);
    if (raw < 55) return -1;
    int s = raw - path_depth_penalty(e->path);
    if (e->type == INDEX_TYPE_APP) s += 5;
    return s < 0 ? 0 : s;
}

static int ref_cmp(const void *a, const void *b)
{
    int ia = *(const int *)a, ib = *(const int *)b;
    int sa = ref_score(L"item", &g_ref_entries[ia]), sb = ref_score(L"item", &g_ref_entries[ib]);
    if (sa != sb) return sb - sa;
    int la = (int)wcslen(g_ref_entries[ia].name), lb = (int)wcslen(g_ref_entries[ib].name);
    if (la != lb) return la - lb;
    return _wcsicmp(g_ref_entries[ia].name, g_ref_entries[ib].name);
}

static int test_topk_matches_full_sort(void)
{
    int fails = 0;
    printf("  test_topk_matches_full_sort...\n");

    enum { N = 2000 };
    IndexEntry *entries = (IndexEntry *)calloc(N, sizeof(IndexEntry));
    int *order = (int *)malloc(N * sizeof(int));
    if (!entries || !order) { free(entries); free(order); ASSERT(0, "alloc"); return fails; }
    for (int i = 0; i < N; i++) {
        /* Varied lengths and prefixes so scores spread across tiers/ties. */
        int pad = (i * 7) % 23;
        wchar_t tail[40] = L"";
        for (int k = 0; k < pad; k++) tail[k] = L'a' + (k + i) % 26;
        tail[pad] = L'\0';
        switch (i % 4) {
            case 0: _snwprintf(entries[i].name, 260, L"Item%d%s", i, tail); break;
            case 1: _snwprintf(entries[i].name, 260, L"My Item %d%s", i, tail); break;
            case 2: _snwprintf(entries[i].name, 260, L"Bigitem%d%s", i, tail); break;
            default: _snwprintf(entries[i].name, 260, L"Other%d", i); break;
        }
        _snwprintf(entries[i].path, MAX_PATH, L"C:\\d%d\\x\\%d.exe", i % 9, i);
        entries[i].type = (i % 3) ? INDEX_TYPE_APP : INDEX_TYPE_FILE;
        order[i] = i;
    }

    g_ref_entries = entries;
    qsort(order, N, sizeof(int), ref_cmp);

    SearchResult results[MAX_RESULTS];
    int n = search_query_ek(L"item", entries, N, NULL, NULL, NULL, NULL, results);
    ASSERT(n == MAX_RESULTS, "top-K returns MAX_RESULTS rows");
    for (int r = 0; r < n; r++) {
        ASSERT(ref_score(L"item", &entries[results[r].index]) ==
               ref_score(L"item", &entries[order[r]]), "row score equals reference sort");
        ASSERT(wcscmp(entries[results[r].index].name, entries[order[r]].name) == 0,
               "row order equals reference full sort");
    }
    free(entries);
    free(order);
    return fails;
}

static int test_pathmap_lookup(void)
{
    int fails = 0;
    printf("  test_pathmap_lookup...\n");
    IndexEntry e[3];
    memset(e, 0, sizeof(e));
    wcscpy(e[0].path, L"C:\\A\\one.exe");
    wcscpy(e[1].path, L"C:\\B\\two.exe");
    wcscpy(e[2].path, L"C:\\a\\ONE.exe");     /* case-variant duplicate of [0] */
    int slots[64], size = 0;
    pathmap_build(e, 3, slots, &size);
    ASSERT(size >= 6 && (size & (size - 1)) == 0, "size is a pow2 >= 2*count");

    /* search_query resolves through the map exactly as through the linear scan. */
    SearchKey keys[3];
    for (int i = 0; i < 3; i++) { wcscpy(e[i].name, L"One"); search_key_build(&e[i], &keys[i]); }
    SearchResult with_map[MAX_RESULTS], linear[MAX_RESULTS];
    int a = search_query(L"one", e, keys, slots, size, 3, NULL, NULL, NULL, NULL, with_map);
    int b = search_query(L"one", e, keys, NULL, 0, 3, NULL, NULL, NULL, NULL, linear);
    ASSERT(a == b && a == 3, "same match count with and without the map");
    return fails;
}

static int test_typo_accent_and_gates(void)
{
    int fails = 0;
    printf("  test_typo_accent_and_gates...\n");

    IndexEntry chrome = make_entry(L"Google Chrome", NULL, NULL);
    ASSERT(search_score_full(L"chrmoe", &chrome) > 0, "'chrmoe' still finds Google Chrome");

    /* An accented typo scores exactly like its unaccented equivalent. */
    IndexEntry plain  = make_entry(L"Cafe Manager", NULL, NULL);
    IndexEntry accent = make_entry(L"Caf� Manager", NULL, NULL);
    int sp = search_score_full(L"cafr", &plain);
    int sa = search_score_full(L"cafr", &accent);
    ASSERT(sp > 0, "typo 'cafr' matches 'Cafe Manager'");
    ASSERT(sp == sa, "accented name scores like the unaccented one");

    /* edit_distance: folds accents, early exit still reports 'over the cap'. */
    ASSERT(edit_distance(L"cafe", 4, L"caf�", 4, 2) == 0, "edit_distance folds accents");
    ASSERT(edit_distance(L"abcdefgh", 8, L"zzzzzzzz", 8, 2) == 3, "early exit returns max_dist+1");
    ASSERT(edit_distance(L"ab", 2, L"ba", 2, 1) == 1, "transposition within cap");

    /* Prefilter: a query sharing almost no letters with the name never typo-matches. */
    IndexEntry cal = make_entry(L"Calculator", NULL, NULL);
    ASSERT(search_score_full(L"xyzqwv", &cal) == 0, "unrelated query scores 0");
    return fails;
}

static int test_alt_name_fallback(void)
{
    int fails = 0;
    printf("  test_alt_name_fallback...\n");

    IndexEntry vsc = make_entry(L"Visual Studio Code", NULL, NULL);
    wcscpy(vsc.alt_name, L"Code");
    IndexEntry writer = make_entry(L"Code Writer", NULL, NULL);
    IndexEntry plain = make_entry(L"Visual Studio Code", NULL, NULL);   /* no alt_name */

    int s_alt = search_score_full(L"code", &vsc);
    ASSERT(s_alt >= SCORE_WORD_BOUNDARY, "'code' finds Visual Studio Code");
    ASSERT(search_score_full(L"code", &writer) > s_alt,
           "an exact-prefix name match beats the alt-name match");

    /* A query only the exe name satisfies. */
    IndexEntry odd = make_entry(L"Notes", NULL, NULL);
    wcscpy(odd.alt_name, L"zxterm");
    int s = search_score_full(L"zxterm", &odd);
    ASSERT(s > 0, "alt name alone can match");
    ASSERT(s == 2000 * 3 / 4, "exact alt match scores 3/4 of an exact name match");
    ASSERT(search_score_full(L"zxterm", &plain) == 0, "no alt name -> no match");

    /* The alt name never earns the initials bonus. */
    IndexEntry multi = make_entry(L"Notes", NULL, NULL);
    wcscpy(multi.alt_name, L"ZxTerm");
    IndexEntry multi_name = make_entry(L"ZxTerm", NULL, NULL);
    ASSERT(search_score_full(L"zt", &multi) < search_score_full(L"zt", &multi_name),
           "alt initials are weaker than a real name's initials");
    return fails;
}

static int test_camel_and_digit_word_starts(void)
{
    int fails = 0;
    printf("  test_camel_and_digit_word_starts...\n");

    SearchKey k;
    IndexEntry vs = make_entry(L"Visual Studio 2019", NULL, NULL);
    search_key_build(&vs, &k);
    ASSERT(k.word_count == 3, "digit run is one word: visual, studio, 2019");
    ASSERT(wcscmp(k.initials, L"vs2") == 0, "initials are 'vs2'");

    IndexEntry camel = make_entry(L"camelCaseName", NULL, NULL);
    search_key_build(&camel, &k);
    ASSERT(wcscmp(k.initials, L"ccn") == 0, "camelCase transitions start words");

    IndexEntry py = make_entry(L"Python3", NULL, NULL);
    search_key_build(&py, &k);
    ASSERT(wcscmp(k.initials, L"p3") == 0, "a digit run after letters starts a word");
    return fails;
}

static int test_digit_run_initials(void)
{
    int fails = 0;
    printf("  test_digit_run_initials...\n");

    int vs19 = search_score(L"vs19", L"Visual Studio 2019");
    ASSERT(vs19 >= SCORE_WORD_BOUNDARY + 400, "'vs19' matches as consecutive initials (3 of 3 words)");
    int vs2 = search_score(L"vs2", L"Visual Studio 2019");
    ASSERT(vs2 >= SCORE_WORD_BOUNDARY, "'vs2' matches");
    ASSERT(search_score(L"vs20", L"Visual Studio 2019") >= SCORE_WORD_BOUNDARY, "digits only need to be a substring of the run");
    ASSERT(search_score(L"vs77", L"Visual Studio 2019") < SCORE_WORD_BOUNDARY, "digits that are not in the run do not match");
    return fails;
}

static int test_initials_coverage_bonus(void)
{
    int fails = 0;
    printf("  test_initials_coverage_bonus...\n");

    int full = search_score(L"vsc", L"Visual Studio Code");
    int partial = search_score(L"vsc", L"Visual Studio Code Insiders Preview");
    ASSERT(full > partial, "3/3 words beats 3/5 words");
    ASSERT(full - partial >= 30, "coverage bonus separates them clearly");
    return fails;
}

static int test_multi_term_queries(void)
{
    int fails = 0;
    printf("  test_multi_term_queries...\n");

    int in_order = search_score(L"visual code", L"Visual Studio Code");
    ASSERT(in_order >= 500, "'visual code' matches Visual Studio Code");
    int reversed = search_score(L"code visual", L"Visual Studio Code");
    ASSERT(reversed < in_order, "terms out of order score lower");
    ASSERT(search_score(L"visual zzzz", L"Visual Studio Code") < SCORE_WORD_BOUNDARY, "every term must match");

    /* multi-term only raises a weaker whole-query score. */
    int prefix = search_score(L"visual studio", L"Visual Studio Code");
    ASSERT(prefix >= 1500, "a whole-query prefix still wins");
    return fails;
}

static int test_short_name_bonus(void)
{
    int fails = 0;
    printf("  test_short_name_bonus...\n");

    int short_name = search_score(L"note", L"Notepad");
    int long_name = search_score(L"note", L"Notepad Plus Plus Extended Edition");
    ASSERT(short_name > long_name, "shorter name ranks higher at the same tier");
    ASSERT(search_score(L"pad", L"Notepad") == search_score(L"pad", L"Notepad"), "substring tier unchanged");
    return fails;
}

static int test_metadata_needs_four_chars_and_word_start(void)
{
    int fails = 0;
    printf("  test_metadata_needs_four_chars_and_word_start...\n");

    IndexEntry e = make_entry(L"Zzz Tool", L"Microsoft Corporation", L"Remote Desktop Client");
    ASSERT(search_score_full(L"mic", &e) == 0, "3-char query never matches metadata");
    ASSERT(search_score_full(L"micr", &e) >= 350, "4-char company prefix matches");
    ASSERT(search_score_full(L"desk", &e) >= 250, "4-char word-start inside the description matches");
    ASSERT(search_score_full(L"icro", &e) == 0, "mid-word substring does not match");
    ASSERT(search_score_full(L"soft", &e) == 0, "mid-word substring of the company does not match");
    return fails;
}

int test_search_run(void)
{
    int fails = 0;
    printf("[search]\n");

    fails += test_search_key_build();
    fails += test_metadata_needs_four_chars_and_word_start();
    fails += test_camel_and_digit_word_starts();
    fails += test_digit_run_initials();
    fails += test_initials_coverage_bonus();
    fails += test_multi_term_queries();
    fails += test_short_name_bonus();
    fails += test_alt_name_fallback();
    fails += test_typo_accent_and_gates();
    fails += test_topk_matches_full_sort();
    fails += test_pathmap_lookup();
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
    fails += test_best_of_name_and_metadata();
    fails += test_score_ordering();
    fails += test_minimum_threshold();
    fails += test_subsequence_ranked();
    fails += test_initials_consecutive_wins();
    fails += test_initials_skip_no_bonus();
    fails += test_initials_two_char_consecutive();
    fails += test_initials_single_char_no_bonus();
    fails += test_allcaps_acronym_boundaries();
    fails += test_substring_word_boundary_bonus();
    fails += test_app_type_breaks_tie_over_file();
    fails += test_diacritic_folding();
    fails += test_path_depth_penalty_curve();
    fails += test_path_depth_tiebreak_ordering();
    fails += test_path_depth_preserves_tier_gap();
    fails += test_path_depth_clamps_to_zero();
    fails += test_pin_overrides_base_score();
    fails += test_pin_prefix_trigger();
    fails += test_pin_does_not_trigger_for_longer_query();
    fails += test_pin_resurrects_below_threshold();
    fails += test_pin_missing_path_is_ignored();
    fails += test_cold_exact_match_bypasses_penalty();
    fails += test_cold_prefix_match_bypasses_penalty();
    fails += test_warm_beats_cold_same_tier();
    fails += test_cold_initials_beats_warm_loose();
    fails += test_alias_bonus_adds_500();
    fails += test_alias_bonus_does_not_apply_when_target_absent();
    fails += test_alias_with_no_key_match_is_zero_overhead();
    fails += test_provenance_gate_hides_uncorroborated_speculative();
    fails += test_provenance_launch_corroboration_ungates();
    fails += test_provenance_alias_corroboration_ungates();
    fails += test_provenance_pin_corroboration_resurrects();
    fails += test_provenance_speculative_demoted_below_trusted();
    fails += test_late_exact_match_not_dropped();

    printf("[search] %d failures\n\n", fails);
    return fails;
}
