#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "content_db.h"
#include "file_util.h"
#include "sqlite3.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { printf("  FAIL: %s (line %d)\n", msg, __LINE__); fails++; } \
} while(0)

static wchar_t g_path[MAX_PATH];

static ContentDb *fresh(void)
{
    file_local_data_path(L"content.db", g_path, MAX_PATH);
    content_db_remove_files(g_path);
    return content_db_open(g_path, true);
}

static bool put(ContentDb *db, const wchar_t *path, const char *text)
{
    DocText t = {0};
    ContentMeta m = { 0, 10, 20, 1, EX_OK };
    doc_text_append(&t, text, strlen(text));
    bool ok = content_db_put(db, path, &m, &t);
    doc_text_free(&t);
    return ok;
}

/* Documents matching an FTS5 expression, or -1. */
static int hits(ContentDb *db, const char *match)
{
    sqlite3_stmt *st = NULL;
    int n = -1;
    if (!db || sqlite3_prepare_v2(content_db_handle(db),
            "SELECT count(*) FROM fts JOIN docs ON docs.id = fts.rowid WHERE fts MATCH ?",
            -1, &st, NULL) != SQLITE_OK) return -1;
    sqlite3_bind_text(st, 1, match, -1, SQLITE_STATIC);
    if (sqlite3_step(st) == SQLITE_ROW) n = sqlite3_column_int(st, 0);
    sqlite3_finalize(st);
    return n;
}

static int test_doc_text(void)
{
    int fails = 0;
    printf("  test_doc_text...\n");
    DocText t = {0};
    ASSERT(doc_text_append(&t, "a\x01\tb\n", 5) && t.len == 5 && !memcmp(t.text, "a \tb\n", 5),
           "control characters become spaces, tab and newline stay");
    ASSERT(doc_text_mark(&t, MARK_HEADING, 2) && t.mark_count == 1 && t.marks[0].off == 5 &&
           t.marks[0].kind == MARK_HEADING && t.marks[0].value == 2, "a mark sits at the end of the text");
    doc_text_free(&t);
    ASSERT(!t.text && !t.marks && t.len == 0, "free resets");

    /* One byte short of the cap, then a two-byte character: it must not be split. */
    char *big = (char *)malloc(DOC_TEXT_MAX);
    if (!big) return fails + 1;
    memset(big, 'x', DOC_TEXT_MAX);
    ASSERT(doc_text_append(&t, big, DOC_TEXT_MAX - 1), "fits");
    ASSERT(!doc_text_append(&t, "\xC3\xA9", 2) && t.truncated && t.len == DOC_TEXT_MAX - 1,
           "cut at a code point, marked truncated");
    ASSERT(!doc_text_append(&t, "z", 1) && t.len == DOC_TEXT_MAX - 1, "nothing follows a cut");
    doc_text_free(&t);
    free(big);

    for (int i = 0; i < DOC_MARKS_MAX; i++) doc_text_mark(&t, MARK_ROW, (uint32_t)i);
    ASSERT(t.mark_count == DOC_MARKS_MAX && !doc_text_mark(&t, MARK_ROW, 0), "marks are capped");
    doc_text_free(&t);
    return fails;
}

static int test_round_trip(void)
{
    int fails = 0;
    printf("  test_round_trip...\n");
    ContentDb *db = fresh();
    ASSERT(db, "opens");
    if (!db) return fails;

    DocText t = {0}, back = {0};
    ContentMeta m = { 0, 1234, 0x01DA000000000001LL, 7, EX_OK }, got = {0};
    doc_text_append(&t, "Title\nBody invoice", 18);
    doc_text_mark(&t, MARK_PAGE, 3);
    ASSERT(content_db_put(db, L"C:\\Docs\\A.txt", &m, &t), "put");
    ASSERT(content_db_lookup(db, L"c:\\docs\\a.TXT", &got), "lookup ignores case");
    ASSERT(got.size == 1234 && got.mtime == m.mtime && got.extractor == 7 && got.status == EX_OK, "metadata");
    ASSERT(content_db_get_text(db, got.id, &back) && back.len == 18 &&
           !memcmp(back.text, t.text, 18), "text round-trips");
    ASSERT(back.mark_count == 1 && back.marks[0].kind == MARK_PAGE && back.marks[0].value == 3 &&
           back.marks[0].off == 18, "marks round-trip");
    ASSERT(hits(db, "invoice") == 1, "indexed");

    ASSERT(put(db, L"C:\\DOCS\\a.txt", "receipt"), "put again");
    ASSERT(hits(db, "invoice") == 0 && hits(db, "receipt") == 1, "the old words are gone");

    m.status = EX_FAILED;
    ASSERT(content_db_put(db, L"C:\\Docs\\a.txt", &m, NULL), "put without text");
    ASSERT(hits(db, "receipt") == 0, "a failed document has no words");
    ContentStats s = {0};
    ASSERT(put(db, L"C:\\Docs\\b.txt", "x") && content_db_commit(db) && content_db_stats(db, &s) &&
           s.indexed == 1 && s.skipped == 1 && s.bytes > 0, "stats");
    doc_text_free(&t);
    doc_text_free(&back);
    content_db_close(db);
    return fails;
}

static int test_delete(void)
{
    int fails = 0;
    printf("  test_delete...\n");
    ContentDb *db = fresh();
    ASSERT(db, "opens");
    if (!db) return fails;
    put(db, L"C:\\a\\1.txt", "alpha");
    put(db, L"C:\\a\\sub\\2.txt", "alpha");
    put(db, L"C:\\ab\\3.txt", "alpha");
    put(db, L"D:\\4.txt", "alpha");
    ASSERT(content_db_delete_under(db, L"c:\\A") && hits(db, "alpha") == 2, "only that folder");
    ASSERT(content_db_delete_under(db, L"D:\\") && hits(db, "alpha") == 1, "a drive root");
    ASSERT(content_db_delete(db, L"C:\\AB\\3.TXT") && hits(db, "alpha") == 0, "one document");
    ASSERT(content_db_delete(db, L"C:\\none"), "deleting nothing is fine");
    ASSERT(content_db_compact(db) && put(db, L"C:\\5.txt", "beta") && hits(db, "beta") == 1,
           "usable after compacting");
    content_db_close(db);
    return fails;
}

static int test_accents_are_distinct_paths(void)
{
    int fails = 0;
    printf("  test_accents_are_distinct_paths...\n");
    ContentDb *db = fresh();
    ASSERT(db, "opens");
    if (!db) return fails;
    put(db, L"C:\\Caf\x00E9.txt", "one");
    put(db, L"C:\\Cafe.txt", "two");
    ASSERT(hits(db, "one") == 1 && hits(db, "two") == 1, "neither replaces the other");
    put(db, L"C:\\CAF\x00C9.TXT", "three");
    ASSERT(hits(db, "one") == 0 && hits(db, "three") == 1, "case variants of an accent are one file");
    ASSERT(put(db, L"C:\\d.txt", "Caf\xC3\xA9") && hits(db, "cafe") == 1, "words ignore accents");
    content_db_close(db);
    return fails;
}

static int test_recreates_unusable(void)
{
    int fails = 0;
    printf("  test_recreates_unusable...\n");
    ContentDb *db = fresh();
    ASSERT(db, "opens");
    if (!db) return fails;
    put(db, L"C:\\1.txt", "alpha");
    sqlite3_exec(content_db_handle(db), "COMMIT", NULL, NULL, NULL);
    sqlite3_exec(content_db_handle(db), "PRAGMA user_version = 999", NULL, NULL, NULL);
    content_db_close(db);
    ASSERT(!content_db_open(g_path, false), "the reader refuses another version");
    db = content_db_open(g_path, true);
    ASSERT(db && hits(db, "alpha") == 0, "the writer starts over");
    content_db_close(db);

    content_db_remove_files(g_path);
    ASSERT(!content_db_open(g_path, false), "the reader never creates one");
    char junk[8192];
    memset(junk, 'j', sizeof junk);
    ASSERT(file_write_atomic(g_path, junk, sizeof junk), "write junk");
    ASSERT(!content_db_open(g_path, false), "the reader refuses junk");
    db = content_db_open(g_path, true);
    ASSERT(db && put(db, L"C:\\2.txt", "beta") && hits(db, "beta") == 1, "the writer replaces junk");
    content_db_close(db);
    return fails;
}

static int test_reader_beside_writer(void)
{
    int fails = 0;
    printf("  test_reader_beside_writer...\n");
    ContentDb *w = fresh();
    ASSERT(w, "opens");
    if (!w) return fails;
    put(w, L"C:\\1.txt", "alpha");
    content_db_commit(w);
    ContentDb *r = content_db_open(g_path, false);
    ASSERT(r && hits(r, "alpha") == 1, "reads committed data");
    put(w, L"C:\\2.txt", "alpha");
    ASSERT(hits(r, "alpha") == 1, "uncommitted data is invisible");
    content_db_commit(w);
    ASSERT(hits(r, "alpha") == 2, "then visible");
    ASSERT(!put(r, L"C:\\3.txt", "alpha"), "the reader can't write");
    content_db_close(r);
    content_db_close(w);
    ASSERT(content_db_remove_files(g_path) &&
           GetFileAttributesW(g_path) == INVALID_FILE_ATTRIBUTES, "files removed");
    return fails;
}

int test_content_db_run(void)
{
    int fails = 0;
    printf("[content_db]\n");
    fails += test_doc_text();
    fails += test_round_trip();
    fails += test_delete();
    fails += test_accents_are_distinct_paths();
    fails += test_recreates_unusable();
    fails += test_reader_beside_writer();
    printf("[content_db] %d failures\n\n", fails);
    return fails;
}
