#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <windows.h>
#include "file_util.h"
#include "query_memory.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { \
        printf("  FAIL: %s (line %d)\n", msg, __LINE__); \
        fails++; \
    } \
} while(0)

static const ULONGLONG FAKE_NOW = 1700000000ULL;

/* Save target is %APPDATA%\fren\query_memory.json. Back it up around any
 * test that triggers a record so we don't trash real user data. */
static void backup_real_qm(wchar_t *out_backup, size_t cch)
{
    out_backup[0] = L'\0';
    wchar_t real[MAX_PATH], backup[MAX_PATH];
    if (!file_data_path(L"query_memory.json", real, MAX_PATH) ||
        !file_data_path(L"query_memory.json.testbak", backup, MAX_PATH)) return;

    if (MoveFileExW(real, backup, MOVEFILE_REPLACE_EXISTING)) {
        wcscpy_s(out_backup, cch, backup);
    }
}

static void restore_real_qm(const wchar_t *backup_path)
{
    if (!backup_path || !backup_path[0]) return;
    wchar_t real[MAX_PATH];
    if (!file_data_path(L"query_memory.json", real, MAX_PATH)) return;

    DeleteFileW(real);
    MoveFileW(backup_path, real);
}

static int test_init_lookup_empty(void)
{
    int fails = 0;
    printf("  test_init_lookup_empty...\n");

    QueryMemory *qm = (QueryMemory *)malloc(sizeof(QueryMemory));
    ASSERT(qm != NULL, "alloc QueryMemory");
    if (!qm) return fails;
    query_memory_init(qm);

    ASSERT(qm->count == 0, "fresh count == 0");

    QueryPin pins[MAX_QUERY_PINS];
    int n = query_memory_lookup(qm, L"anything", FAKE_NOW, pins, MAX_QUERY_PINS);
    ASSERT(n == 0, "empty lookup returns 0");

    free(qm);
    return fails;
}

static int test_record_and_exact_lookup(void)
{
    int fails = 0;
    printf("  test_record_and_exact_lookup...\n");

    wchar_t backup[MAX_PATH];
    backup_real_qm(backup, MAX_PATH);

    QueryMemory *qm = (QueryMemory *)malloc(sizeof(QueryMemory));
    ASSERT(qm != NULL, "alloc QueryMemory");
    if (!qm) { restore_real_qm(backup); return fails; }
    query_memory_init(qm);

    const wchar_t *q = L"mozilla";
    const wchar_t *p = L"C:\\fake\\firefox.exe";
    query_memory_record_at(qm, q, p, FAKE_NOW);

    ASSERT(qm->count == 1, "one record after record_at");

    QueryPin pins[MAX_QUERY_PINS];
    int n = query_memory_lookup(qm, q, FAKE_NOW, pins, MAX_QUERY_PINS);
    ASSERT(n == 1, "exact lookup returns 1");
    if (n == 1) {
        ASSERT(wcscmp(pins[0].path, p) == 0, "returned path matches");
        ASSERT(pins[0].strength > 1.0, "strength > 1 for fresh launch");
    }

    free(qm);
    restore_real_qm(backup);
    return fails;
}

static int test_prefix_match(void)
{
    int fails = 0;
    printf("  test_prefix_match...\n");

    wchar_t backup[MAX_PATH];
    backup_real_qm(backup, MAX_PATH);

    QueryMemory *qm = (QueryMemory *)malloc(sizeof(QueryMemory));
    ASSERT(qm != NULL, "alloc QueryMemory");
    if (!qm) { restore_real_qm(backup); return fails; }
    query_memory_init(qm);

    query_memory_record_at(qm, L"mozilla", L"C:\\fake\\firefox.exe", FAKE_NOW);

    QueryPin pins[MAX_QUERY_PINS];
    ASSERT(query_memory_lookup(qm, L"m", FAKE_NOW, pins, MAX_QUERY_PINS) == 1, "'m' matches");
    ASSERT(query_memory_lookup(qm, L"mo", FAKE_NOW, pins, MAX_QUERY_PINS) == 1, "'mo' matches");
    ASSERT(query_memory_lookup(qm, L"mozi", FAKE_NOW, pins, MAX_QUERY_PINS) == 1, "'mozi' matches");
    ASSERT(query_memory_lookup(qm, L"mozilla", FAKE_NOW, pins, MAX_QUERY_PINS) == 1, "exact matches");

    free(qm);
    restore_real_qm(backup);
    return fails;
}

static int test_longer_than_recorded_does_not_match(void)
{
    int fails = 0;
    printf("  test_longer_than_recorded_does_not_match...\n");

    wchar_t backup[MAX_PATH];
    backup_real_qm(backup, MAX_PATH);

    QueryMemory *qm = (QueryMemory *)malloc(sizeof(QueryMemory));
    ASSERT(qm != NULL, "alloc QueryMemory");
    if (!qm) { restore_real_qm(backup); return fails; }
    query_memory_init(qm);

    query_memory_record_at(qm, L"mozilla", L"C:\\fake\\firefox.exe", FAKE_NOW);

    QueryPin pins[MAX_QUERY_PINS];
    int n = query_memory_lookup(qm, L"mozillax", FAKE_NOW, pins, MAX_QUERY_PINS);
    ASSERT(n == 0, "longer query than recorded -> no pin");

    n = query_memory_lookup(qm, L"notmoz", FAKE_NOW, pins, MAX_QUERY_PINS);
    ASSERT(n == 0, "unrelated query -> no pin");

    free(qm);
    restore_real_qm(backup);
    return fails;
}

static int test_case_insensitive_prefix(void)
{
    int fails = 0;
    printf("  test_case_insensitive_prefix...\n");

    wchar_t backup[MAX_PATH];
    backup_real_qm(backup, MAX_PATH);

    QueryMemory *qm = (QueryMemory *)malloc(sizeof(QueryMemory));
    ASSERT(qm != NULL, "alloc QueryMemory");
    if (!qm) { restore_real_qm(backup); return fails; }
    query_memory_init(qm);

    query_memory_record_at(qm, L"Mozilla", L"C:\\fake\\firefox.exe", FAKE_NOW);

    QueryPin pins[MAX_QUERY_PINS];
    ASSERT(query_memory_lookup(qm, L"mo", FAKE_NOW, pins, MAX_QUERY_PINS) == 1, "lowercase 'mo' prefix of 'Mozilla'");
    ASSERT(query_memory_lookup(qm, L"MOZ", FAKE_NOW, pins, MAX_QUERY_PINS) == 1, "uppercase prefix matches");

    free(qm);
    restore_real_qm(backup);
    return fails;
}

static int test_same_pair_accumulates(void)
{
    int fails = 0;
    printf("  test_same_pair_accumulates...\n");

    wchar_t backup[MAX_PATH];
    backup_real_qm(backup, MAX_PATH);

    QueryMemory *qm = (QueryMemory *)malloc(sizeof(QueryMemory));
    ASSERT(qm != NULL, "alloc QueryMemory");
    if (!qm) { restore_real_qm(backup); return fails; }
    query_memory_init(qm);

    const wchar_t *q = L"mozilla";
    const wchar_t *p = L"C:\\fake\\firefox.exe";
    query_memory_record_at(qm, q, p, FAKE_NOW);
    query_memory_record_at(qm, q, p, FAKE_NOW + 3600);
    query_memory_record_at(qm, q, p, FAKE_NOW + 7200);

    ASSERT(qm->count == 1, "still 1 record after 3 launches of same pair");
    ASSERT(qm->entries[0].count == 3, "timestamp count is 3");
    ASSERT(qm->entries[0].timestamps[0] == FAKE_NOW + 7200, "newest at [0]");

    free(qm);
    restore_real_qm(backup);
    return fails;
}

static int test_same_query_different_paths(void)
{
    int fails = 0;
    printf("  test_same_query_different_paths...\n");

    wchar_t backup[MAX_PATH];
    backup_real_qm(backup, MAX_PATH);

    QueryMemory *qm = (QueryMemory *)malloc(sizeof(QueryMemory));
    ASSERT(qm != NULL, "alloc QueryMemory");
    if (!qm) { restore_real_qm(backup); return fails; }
    query_memory_init(qm);

    query_memory_record_at(qm, L"mozilla", L"C:\\fake\\firefox.exe", FAKE_NOW);
    query_memory_record_at(qm, L"mozilla", L"C:\\fake\\thunderbird.exe", FAKE_NOW);

    ASSERT(qm->count == 2, "two records for two different paths");

    QueryPin pins[MAX_QUERY_PINS];
    int n = query_memory_lookup(qm, L"mozilla", FAKE_NOW, pins, MAX_QUERY_PINS);
    ASSERT(n == 2, "lookup returns both paths");

    free(qm);
    restore_real_qm(backup);
    return fails;
}

static int test_different_queries_same_path_take_max(void)
{
    int fails = 0;
    printf("  test_different_queries_same_path_take_max...\n");

    wchar_t backup[MAX_PATH];
    backup_real_qm(backup, MAX_PATH);

    QueryMemory *qm = (QueryMemory *)malloc(sizeof(QueryMemory));
    ASSERT(qm != NULL, "alloc QueryMemory");
    if (!qm) { restore_real_qm(backup); return fails; }
    query_memory_init(qm);

    const wchar_t *p = L"C:\\fake\\firefox.exe";
    /* One launch in 'mozi', three in 'mozilla' — both are prefix-matches for "mo". */
    query_memory_record_at(qm, L"mozi", p, FAKE_NOW - 86400ULL);
    for (int i = 0; i < 3; i++) {
        query_memory_record_at(qm, L"mozilla", p, FAKE_NOW - (ULONGLONG)i);
    }

    QueryPin pins[MAX_QUERY_PINS];
    int n = query_memory_lookup(qm, L"mo", FAKE_NOW, pins, MAX_QUERY_PINS);
    ASSERT(n == 1, "dedup by path: one pin for the same path");
    if (n == 1) {
        /* Strength of 3 launches > strength of 1 launch — the max was taken. */
        ASSERT(pins[0].strength > 1.15, "stronger (3-launch) record wins over 1-launch");
    }

    free(qm);
    restore_real_qm(backup);
    return fails;
}

static int test_save_load_roundtrip(void)
{
    int fails = 0;
    printf("  test_save_load_roundtrip...\n");

    wchar_t backup[MAX_PATH];
    backup_real_qm(backup, MAX_PATH);

    QueryMemory *qm = (QueryMemory *)malloc(sizeof(QueryMemory));
    ASSERT(qm != NULL, "alloc QueryMemory");
    if (!qm) { restore_real_qm(backup); return fails; }
    query_memory_init(qm);

    const wchar_t *q = L"mozilla";
    const wchar_t *p = L"C:\\fake\\firefox.exe";
    query_memory_record_at(qm, q, p, FAKE_NOW);
    query_memory_record_at(qm, q, p, FAKE_NOW + 60);
    query_memory_record_at(qm, L"thunder", L"C:\\fake\\thunderbird.exe", FAKE_NOW + 120);
    query_memory_save(qm);

    QueryMemory *qm2 = (QueryMemory *)malloc(sizeof(QueryMemory));
    ASSERT(qm2 != NULL, "alloc QueryMemory 2");
    if (!qm2) { free(qm); restore_real_qm(backup); return fails; }
    query_memory_init(qm2);
    query_memory_load(qm2);

    ASSERT(qm2->count == 2, "loaded 2 records");

    /* Find the mozilla record */
    int found_mozilla = -1, found_thunder = -1;
    for (int i = 0; i < qm2->count; i++) {
        if (wcscmp(qm2->entries[i].query, L"mozilla") == 0) found_mozilla = i;
        if (wcscmp(qm2->entries[i].query, L"thunder") == 0) found_thunder = i;
    }
    ASSERT(found_mozilla >= 0, "mozilla record loaded");
    ASSERT(found_thunder >= 0, "thunder record loaded");
    if (found_mozilla >= 0) {
        QueryMemoryEntry *e = &qm2->entries[found_mozilla];
        ASSERT(wcscmp(e->path, L"C:\\fake\\firefox.exe") == 0, "path roundtripped");
        ASSERT(e->count == 2, "2 timestamps");
        ASSERT(e->timestamps[0] == FAKE_NOW + 60, "newest ts roundtripped");
        ASSERT(e->timestamps[1] == FAKE_NOW, "older ts roundtripped");
    }

    free(qm2);
    free(qm);
    restore_real_qm(backup);
    return fails;
}

static int test_eviction_at_cap(void)
{
    int fails = 0;
    printf("  test_eviction_at_cap...\n");

    wchar_t backup[MAX_PATH];
    backup_real_qm(backup, MAX_PATH);

    QueryMemory *qm = (QueryMemory *)malloc(sizeof(QueryMemory));
    ASSERT(qm != NULL, "alloc QueryMemory");
    if (!qm) { restore_real_qm(backup); return fails; }
    query_memory_init(qm);

    /* Fill to cap with very old timestamps (cold entries). */
    wchar_t q[64];
    wchar_t p[64];
    ULONGLONG very_old = FAKE_NOW - 365ULL * 86400ULL * 2ULL; /* 2 years old */
    for (int i = 0; i < MAX_QUERY_MEMORY_ENTRIES; i++) {
        swprintf(q, 64, L"q%05d", i);
        swprintf(p, 64, L"C:\\fake\\p%05d.exe", i);
        query_memory_record_at(qm, q, p, very_old);
    }
    ASSERT(qm->count == MAX_QUERY_MEMORY_ENTRIES, "filled to cap");

    /* Add one more with a fresh timestamp — the coldest should be evicted. */
    query_memory_record_at(qm, L"freshquery", L"C:\\fake\\fresh.exe", FAKE_NOW);
    ASSERT(qm->count == MAX_QUERY_MEMORY_ENTRIES, "still at cap");

    /* The fresh record should be findable. */
    QueryPin pins[MAX_QUERY_PINS];
    int n = query_memory_lookup(qm, L"freshquery", FAKE_NOW, pins, MAX_QUERY_PINS);
    ASSERT(n == 1, "fresh record is present after eviction");

    free(qm);
    restore_real_qm(backup);
    return fails;
}

static int test_stale_pin_lapses(void)
{
    int fails = 0;
    printf("  test_stale_pin_lapses...\n");

    wchar_t backup[MAX_PATH];
    backup_real_qm(backup, MAX_PATH);

    QueryMemory *qm = (QueryMemory *)malloc(sizeof(QueryMemory));
    ASSERT(qm != NULL, "alloc QueryMemory");
    if (!qm) { restore_real_qm(backup); return fails; }
    query_memory_init(qm);
    query_memory_record_at(qm, L"firefox", L"C:/ff.exe", FAKE_NOW);

    QueryPin pins[MAX_QUERY_PINS];
    ULONGLONG stale = FAKE_NOW + 91ULL * 86400ULL;
    ASSERT(query_memory_lookup(qm, L"fire", FAKE_NOW, pins, MAX_QUERY_PINS) == 1,
           "fresh pin is returned");
    ASSERT(query_memory_lookup(qm, L"fire", stale, pins, MAX_QUERY_PINS) == 0,
           "pin with no launch inside the warm window lapses");

    free(qm);
    restore_real_qm(backup);
    return fails;
}

static int test_lookup_keeps_strongest_when_full(void)
{
    int fails = 0;
    printf("  test_lookup_keeps_strongest_when_full...\n");

    wchar_t backup[MAX_PATH];
    backup_real_qm(backup, MAX_PATH);

    QueryMemory *qm = (QueryMemory *)malloc(sizeof(QueryMemory));
    ASSERT(qm != NULL, "alloc QueryMemory");
    if (!qm) { restore_real_qm(backup); return fails; }
    query_memory_init(qm);

    /* MAX_QUERY_PINS one-launch paths stored first, then a heavily used one. */
    wchar_t path[64];
    for (int i = 0; i < MAX_QUERY_PINS; i++) {
        swprintf(path, 64, L"C:/weak%d.exe", i);
        query_memory_record_at(qm, L"app", path, FAKE_NOW);
    }
    for (int k = 0; k < 10; k++)
        query_memory_record_at(qm, L"app", L"C:/strong.exe", FAKE_NOW);

    QueryPin pins[MAX_QUERY_PINS];
    int n = query_memory_lookup(qm, L"app", FAKE_NOW, pins, MAX_QUERY_PINS);
    bool has_strong = false;
    for (int i = 0; i < n; i++)
        if (wcscmp(pins[i].path, L"C:/strong.exe") == 0) has_strong = true;
    ASSERT(n == MAX_QUERY_PINS, "lookup fills out_cap");
    ASSERT(has_strong, "strongest pin survives even though it was stored last");

    free(qm);
    restore_real_qm(backup);
    return fails;
}

static int test_explicit_pin(void)
{
    int fails = 0;
    printf("  test_explicit_pin...\n");

    wchar_t backup[MAX_PATH];
    backup_real_qm(backup, MAX_PATH);
    QueryMemory *qm = (QueryMemory *)malloc(sizeof(QueryMemory));
    if (!qm) { restore_real_qm(backup); return fails + 1; }
    query_memory_init(qm);

    /* A pin with no launch history at all. */
    query_memory_pin(qm, L"term", L"C:\\fake\\wt.exe");
    ASSERT(qm->count == 1 && qm->entries[0].explicit_pin, "pin creates an explicit row");

    QueryPin pins[MAX_QUERY_PINS];
    int n = query_memory_lookup(qm, L"te", FAKE_NOW, pins, MAX_QUERY_PINS);
    ASSERT(n == 1 && wcscmp(pins[0].path, L"C:\\fake\\wt.exe") == 0, "explicit pin found by a prefix of its query");
    ASSERT(pins[0].strength == QUERY_PIN_EXPLICIT_STRENGTH, "reported at the explicit (maximum) strength");

    /* Decay: far in the future, a learned pin lapses but an explicit one survives. */
    query_memory_record_at(qm, L"mail", L"C:\\fake\\mail.exe", FAKE_NOW);
    ULONGLONG far_future = FAKE_NOW + 3ULL * 365 * 24 * 3600;
    ASSERT(query_memory_lookup(qm, L"mail", far_future, pins, MAX_QUERY_PINS) == 0, "learned pin lapses");
    ASSERT(query_memory_lookup(qm, L"term", far_future, pins, MAX_QUERY_PINS) == 1, "explicit pin never lapses");

    /* An explicit pin outranks a strong learned one. */
    for (int i = 0; i < 20; i++) query_memory_record_at(qm, L"term", L"C:\\fake\\other.exe", (ULONGLONG)time(NULL));
    n = query_memory_lookup(qm, L"term", (ULONGLONG)time(NULL), pins, MAX_QUERY_PINS);
    double explicit_s = 0, learned_s = 0;
    for (int i = 0; i < n; i++) {
        if (wcscmp(pins[i].path, L"C:\\fake\\wt.exe") == 0) explicit_s = pins[i].strength;
        if (wcscmp(pins[i].path, L"C:\\fake\\other.exe") == 0) learned_s = pins[i].strength;
    }
    ASSERT(explicit_s > learned_s && learned_s > 0, "explicit pin beats a learned one");

    /* Unpin: a pure-pin row disappears; a row with history keeps its learned pin. */
    query_memory_unpin(qm, L"term", L"C:\\fake\\wt.exe");
    ASSERT(query_memory_lookup(qm, L"te", (ULONGLONG)time(NULL), pins, MAX_QUERY_PINS) == 1,
           "only the learned 'term' pin is left");
    query_memory_pin(qm, L"term", L"C:\\fake\\other.exe");
    query_memory_unpin(qm, L"term", L"C:\\fake\\other.exe");
    n = query_memory_lookup(qm, L"term", (ULONGLONG)time(NULL), pins, MAX_QUERY_PINS);
    ASSERT(n == 1 && pins[0].strength < QUERY_PIN_EXPLICIT_STRENGTH, "unpin keeps the learned history");

    free(qm);
    restore_real_qm(backup);
    return fails;
}

static int test_explicit_pin_roundtrip(void)
{
    int fails = 0;
    printf("  test_explicit_pin_roundtrip...\n");

    wchar_t backup[MAX_PATH];
    backup_real_qm(backup, MAX_PATH);
    QueryMemory *qm = (QueryMemory *)malloc(sizeof(QueryMemory));
    QueryMemory *qm2 = (QueryMemory *)malloc(sizeof(QueryMemory));
    if (!qm || !qm2) { free(qm); free(qm2); restore_real_qm(backup); return fails + 1; }
    query_memory_init(qm);
    query_memory_init(qm2);

    query_memory_pin(qm, L"calc", L"C:\\fake\\calc.exe");        /* explicit only */
    query_memory_record_at(qm, L"calc", L"C:\\fake\\other.exe", FAKE_NOW);   /* learned only */
    query_memory_save(qm);
    query_memory_load(qm2);

    ASSERT(qm2->count == 2, "explicit-only and learned rows both persist");
    int explicit_rows = 0;
    for (int i = 0; i < qm2->count; i++) if (qm2->entries[i].explicit_pin) explicit_rows++;
    ASSERT(explicit_rows == 1, "exactly one explicit row after reload");

    /* Missing key -> not explicit (older files). */
    for (int i = 0; i < qm2->count; i++)
        if (wcscmp(qm2->entries[i].path, L"C:\\fake\\other.exe") == 0)
            ASSERT(!qm2->entries[i].explicit_pin, "learned row is not explicit");

    free(qm);
    free(qm2);
    restore_real_qm(backup);
    return fails;
}

int test_query_memory_run(void)
{
    int fails = 0;
    printf("[query_memory]\n");

    fails += test_init_lookup_empty();
    fails += test_record_and_exact_lookup();
    fails += test_prefix_match();
    fails += test_longer_than_recorded_does_not_match();
    fails += test_case_insensitive_prefix();
    fails += test_same_pair_accumulates();
    fails += test_same_query_different_paths();
    fails += test_different_queries_same_path_take_max();
    fails += test_save_load_roundtrip();
    fails += test_eviction_at_cap();
    fails += test_stale_pin_lapses();
    fails += test_lookup_keeps_strongest_when_full();
    fails += test_explicit_pin();
    fails += test_explicit_pin_roundtrip();

    printf("[query_memory] %d failures\n\n", fails);
    return fails;
}
