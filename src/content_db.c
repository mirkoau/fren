#include "content_db.h"
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "miniz.h"
#include "sqlite3.h"

#define SCHEMA_VERSION 2
#define BUSY_MS 2000

enum { Q_LOOKUP, Q_INSERT, Q_UPDATE, Q_FTS_INSERT, Q_FTS_DELETE, Q_DELETE, Q_TEXT_PUT, Q_TEXT_DELETE, Q_TEXT,
       Q_UNDER_FTS, Q_UNDER, Q_COUNT };

static const char *const QUERIES[Q_COUNT] = {
    [Q_LOOKUP]     = "SELECT id,size,mtime,extractor,status FROM docs WHERE path_key=?1",
    [Q_INSERT]     = "INSERT INTO docs(path,path_key,size,mtime,extractor,status,text_len)"
                     " VALUES(?1,?2,?3,?4,?5,?6,?7)",
    [Q_UPDATE]     = "UPDATE docs SET path=?1,size=?3,mtime=?4,extractor=?5,status=?6,text_len=?7"
                     " WHERE path_key=?2",
    [Q_FTS_INSERT] = "INSERT INTO fts(rowid,body) VALUES(?1,?2)",
    [Q_FTS_DELETE] = "DELETE FROM fts WHERE rowid=?1",
    [Q_DELETE]     = "DELETE FROM docs WHERE id=?1",
    [Q_TEXT_PUT]   = "INSERT OR REPLACE INTO texts(id,text,marks) VALUES(?1,?2,?3)",
    [Q_TEXT_DELETE] = "DELETE FROM texts WHERE id=?1",
    [Q_TEXT]       = "SELECT text_len,text,marks FROM docs JOIN texts USING(id) WHERE id=?1",
    [Q_UNDER_FTS]  = "DELETE FROM fts WHERE rowid IN"
                     " (SELECT id FROM docs WHERE path_key>=?1 AND path_key<?2)",
    [Q_UNDER]      = "DELETE FROM docs WHERE path_key>=?1 AND path_key<?2",
};

struct ContentDb {
    sqlite3      *db;
    sqlite3_stmt *st[Q_COUNT];
    bool          writer, in_txn, corrupt;
};

/* Invariant lowercase, like the file system. Not fold_char: that strips accents. */
static bool path_key(const wchar_t *path, wchar_t *out, int cch)
{
    return LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, path, -1, out, cch,
                         NULL, NULL, 0) > 0;
}

static bool check(ContentDb *db, int rc)
{
    if (rc == SQLITE_OK || rc == SQLITE_ROW || rc == SQLITE_DONE) return true;
    if ((rc & 0xFF) == SQLITE_CORRUPT || (rc & 0xFF) == SQLITE_NOTADB) db->corrupt = true;
    return false;
}

static bool exec(ContentDb *db, const char *sql)
{
    return check(db, sqlite3_exec(db->db, sql, NULL, NULL, NULL));
}

static sqlite3_stmt *stmt(ContentDb *db, int q)
{
    if (!db->st[q] && !check(db, sqlite3_prepare_v3(db->db, QUERIES[q], -1,
                                                    SQLITE_PREPARE_PERSISTENT, &db->st[q], NULL)))
        return NULL;
    return db->st[q];
}

/* Runs a statement that returns no rows. */
static bool run(ContentDb *db, sqlite3_stmt *st)
{
    bool ok = check(db, sqlite3_step(st));
    sqlite3_reset(st);
    sqlite3_clear_bindings(st);
    return ok;
}

static bool begin(ContentDb *db)
{
    if (!db->writer) return false;
    if (!db->in_txn) db->in_txn = exec(db, "BEGIN IMMEDIATE");
    return db->in_txn;
}

static int query_int(ContentDb *db, const char *sql, int fallback)
{
    sqlite3_stmt *st = NULL;
    int v = fallback;
    if (check(db, sqlite3_prepare_v2(db->db, sql, -1, &st, NULL))) {
        int rc = sqlite3_step(st);
        if (rc == SQLITE_ROW) v = sqlite3_column_int(st, 0);
        else check(db, rc);
    }
    sqlite3_finalize(st);
    return v;
}

static const char SCHEMA[] =
    "BEGIN;"
    "CREATE TABLE docs("
    " id INTEGER PRIMARY KEY, path TEXT NOT NULL, path_key TEXT NOT NULL UNIQUE,"
    " size INTEGER NOT NULL, mtime INTEGER NOT NULL, extractor INTEGER NOT NULL,"
    " status INTEGER NOT NULL, text_len INTEGER NOT NULL);"
    /* Apart from docs, so listing and counting documents doesn't read all their text. */
    "CREATE TABLE texts(id INTEGER PRIMARY KEY, text BLOB NOT NULL, marks BLOB);"
    "CREATE TRIGGER docs_gone AFTER DELETE ON docs BEGIN DELETE FROM texts WHERE id=old.id; END;"
    /* prefix: without it a last word of one or two letters merges every word it starts. */
    "CREATE VIRTUAL TABLE fts USING fts5(body, content='', contentless_delete=1, prefix='1 2',"
    " tokenize='unicode61 remove_diacritics 2');"
    "PRAGMA user_version=2;"
    "COMMIT;";
_Static_assert(SCHEMA_VERSION == 2, "SCHEMA sets user_version");

static void close_raw(ContentDb *db)
{
    for (int i = 0; i < Q_COUNT; i++) sqlite3_finalize(db->st[i]);
    sqlite3_close(db->db);
    free(db);
}

static ContentDb *try_open(const wchar_t *path, bool writer)
{
    char utf8[MAX_PATH * 3];
    if (!WideCharToMultiByte(CP_UTF8, 0, path, -1, utf8, sizeof utf8, NULL, NULL)) return NULL;
    ContentDb *db = (ContentDb *)calloc(1, sizeof(*db));
    if (!db) return NULL;
    db->writer = writer;
    int flags = writer ? SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE : SQLITE_OPEN_READONLY;
    bool ok = check(db, sqlite3_open_v2(utf8, &db->db, flags, NULL));
    if (ok) {
        sqlite3_busy_timeout(db->db, BUSY_MS);
        if (writer) {
            /* auto_vacuum off: compacting is explicit. Losing the last seconds is fine. */
            ok = exec(db, "PRAGMA journal_mode=WAL") && exec(db, "PRAGMA synchronous=NORMAL");
            if (ok && query_int(db, "SELECT count(*) FROM sqlite_master", -1) == 0)
                ok = exec(db, SCHEMA);
        }
        ok = ok && query_int(db, "PRAGMA user_version", -1) == SCHEMA_VERSION &&
             query_int(db, "SELECT count(*) FROM docs WHERE id<0", -1) == 0;
    }
    if (!ok) { close_raw(db); return NULL; }
    return db;
}

ContentDb *content_db_open(const wchar_t *path, bool writer)
{
    ContentDb *db = try_open(path, writer);
    if (!db && writer && content_db_remove_files(path)) db = try_open(path, true);
    return db;
}

void content_db_close(ContentDb *db)
{
    if (!db) return;
    content_db_commit(db);
    close_raw(db);
}

bool content_db_commit(ContentDb *db)
{
    if (!db->in_txn) return true;
    bool ok = exec(db, "COMMIT");
    if (!ok) sqlite3_exec(db->db, "ROLLBACK", NULL, NULL, NULL);
    db->in_txn = false;
    return ok;
}

static void read_meta(sqlite3_stmt *st, ContentMeta *m)
{
    m->id        = sqlite3_column_int64(st, 0);
    m->size      = sqlite3_column_int64(st, 1);
    m->mtime     = sqlite3_column_int64(st, 2);
    m->extractor = sqlite3_column_int(st, 3);
    m->status    = sqlite3_column_int(st, 4);
}

bool content_db_lookup(ContentDb *db, const wchar_t *path, ContentMeta *out)
{
    wchar_t key[MAX_PATH];
    sqlite3_stmt *st = stmt(db, Q_LOOKUP);
    if (!st || !path_key(path, key, MAX_PATH)) return false;
    sqlite3_bind_text16(st, 1, key, -1, SQLITE_STATIC);
    int rc = sqlite3_step(st);
    if (rc == SQLITE_ROW) read_meta(st, out);
    else check(db, rc);
    sqlite3_reset(st);
    return rc == SQLITE_ROW;
}

static bool run_id(ContentDb *db, int q, int64_t id)
{
    sqlite3_stmt *st = stmt(db, q);
    if (!st) return false;
    sqlite3_bind_int64(st, 1, id);
    return run(db, st);
}

bool content_db_put(ContentDb *db, const wchar_t *path, const ContentMeta *m, const DocText *t)
{
    wchar_t key[MAX_PATH];
    if (!path_key(path, key, MAX_PATH) || !begin(db)) return false;

    bool has_text = t && t->len > 0;
    unsigned char *z = NULL;
    mz_ulong zlen = 0;
    if (has_text) {
        zlen = mz_compressBound((mz_ulong)t->len);
        z = (unsigned char *)malloc(zlen);
        if (!z || mz_compress2(z, &zlen, (const unsigned char *)t->text, (mz_ulong)t->len, 3) != MZ_OK) {
            free(z);
            return false;
        }
    }

    /* Both tables change or neither does, even inside the batch transaction. */
    bool ok = exec(db, "SAVEPOINT put");
    if (ok) {
        ContentMeta old;
        bool exists = content_db_lookup(db, path, &old);
        if (exists) ok = run_id(db, Q_FTS_DELETE, old.id) && run_id(db, Q_TEXT_DELETE, old.id);
        sqlite3_stmt *st = ok ? stmt(db, exists ? Q_UPDATE : Q_INSERT) : NULL;
        ok = st != NULL;
        if (ok) {
            sqlite3_bind_text16(st, 1, path, -1, SQLITE_STATIC);
            sqlite3_bind_text16(st, 2, key, -1, SQLITE_STATIC);
            sqlite3_bind_int64(st, 3, m->size);
            sqlite3_bind_int64(st, 4, m->mtime);
            sqlite3_bind_int(st, 5, m->extractor);
            sqlite3_bind_int(st, 6, m->status);
            sqlite3_bind_int64(st, 7, has_text ? (int64_t)t->len : 0);
            ok = run(db, st);
        }
        if (ok && has_text) {
            int64_t id = exists ? old.id : sqlite3_last_insert_rowid(db->db);
            st = stmt(db, Q_TEXT_PUT);
            ok = st != NULL;
            if (ok) {
                sqlite3_bind_int64(st, 1, id);
                sqlite3_bind_blob(st, 2, z, (int)zlen, SQLITE_STATIC);
                if (t->mark_count)
                    sqlite3_bind_blob(st, 3, t->marks, t->mark_count * (int)sizeof(DocMark), SQLITE_STATIC);
                ok = run(db, st);
            }
            st = ok ? stmt(db, Q_FTS_INSERT) : NULL;
            ok = st != NULL;
            if (ok) {
                sqlite3_bind_int64(st, 1, id);
                sqlite3_bind_text(st, 2, t->text, (int)t->len, SQLITE_STATIC);
                ok = run(db, st);
            }
        }
        if (!ok) exec(db, "ROLLBACK TO put");
        ok = exec(db, "RELEASE put") && ok;
    }
    free(z);
    return ok;
}

bool content_db_delete(ContentDb *db, const wchar_t *path)
{
    ContentMeta m;
    if (!begin(db)) return false;
    return content_db_lookup(db, path, &m) ? run_id(db, Q_FTS_DELETE, m.id) && run_id(db, Q_DELETE, m.id) : !db->corrupt;
}

bool content_db_delete_under(ContentDb *db, const wchar_t *folder)
{
    wchar_t lo[MAX_PATH], hi[MAX_PATH];
    if (!path_key(folder, lo, MAX_PATH - 1) || !begin(db)) return false;
    size_t n = wcslen(lo);
    while (n > 0 && lo[n - 1] == L'\\') n--;
    if (n == 0) return false;
    /* Every path below the folder sorts between "folder\" and "folder]". */
    lo[n] = L'\\';
    lo[n + 1] = L'\0';
    wmemcpy(hi, lo, n + 2);
    hi[n] = L'\\' + 1;
    for (int q = Q_UNDER_FTS; q <= Q_UNDER; q++) {
        sqlite3_stmt *st = stmt(db, q);
        if (!st) return false;
        sqlite3_bind_text16(st, 1, lo, -1, SQLITE_STATIC);
        sqlite3_bind_text16(st, 2, hi, -1, SQLITE_STATIC);
        if (!run(db, st)) return false;
    }
    return true;
}

bool content_db_each(ContentDb *db, bool (*cb)(void *, const wchar_t *, const ContentMeta *), void *ctx)
{
    sqlite3_stmt *st = NULL;
    if (!check(db, sqlite3_prepare_v2(db->db, "SELECT id,size,mtime,extractor,status,path FROM docs",
                                      -1, &st, NULL))) return false;
    int rc;
    while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
        ContentMeta m;
        read_meta(st, &m);
        const wchar_t *path = (const wchar_t *)sqlite3_column_text16(st, 5);
        if (!path || !cb(ctx, path, &m)) break;
    }
    bool ok = check(db, rc);
    sqlite3_finalize(st);
    return ok;
}

bool content_db_get_text(ContentDb *db, int64_t id, DocText *out)
{
    memset(out, 0, sizeof(*out));
    sqlite3_stmt *st = stmt(db, Q_TEXT);
    if (!st) return false;
    sqlite3_bind_int64(st, 1, id);
    int rc = sqlite3_step(st);
    bool ok = false;
    if (rc == SQLITE_ROW) {
        int64_t len = sqlite3_column_int64(st, 0);
        const void *z = sqlite3_column_blob(st, 1);
        int zlen = sqlite3_column_bytes(st, 1);
        const void *marks = sqlite3_column_blob(st, 2);
        int mbytes = sqlite3_column_bytes(st, 2);
        if (z && len > 0 && len <= DOC_TEXT_MAX && (out->text = (char *)malloc((size_t)len)) != NULL) {
            mz_ulong got = (mz_ulong)len;
            ok = mz_uncompress((unsigned char *)out->text, &got, (const unsigned char *)z,
                               (mz_ulong)zlen) == MZ_OK && got == (mz_ulong)len;
            out->len = out->cap = (size_t)len;
        }
        int n = mbytes / (int)sizeof(DocMark);
        if (ok && marks && n > 0 && n <= DOC_MARKS_MAX &&
            (out->marks = (DocMark *)malloc((size_t)n * sizeof(DocMark))) != NULL) {
            memcpy(out->marks, marks, (size_t)n * sizeof(DocMark));
            out->mark_count = out->mark_cap = n;
        }
    } else {
        check(db, rc);
    }
    sqlite3_reset(st);
    if (!ok) doc_text_free(out);
    return ok;
}

/* Kept in the file's otherwise unused application id. */
bool content_db_needs_compact(ContentDb *db) { return query_int(db, "PRAGMA application_id", 0) == 1; }
bool content_db_want_compact(ContentDb *db) { return begin(db) && exec(db, "PRAGMA application_id=1"); }

bool content_db_compact(ContentDb *db)
{
    return db->writer && content_db_commit(db) &&
           exec(db, "INSERT INTO fts(fts) VALUES('optimize')") && exec(db, "VACUUM") &&
           exec(db, "PRAGMA application_id=0") && exec(db, "PRAGMA wal_checkpoint(TRUNCATE)");
}

bool content_db_stats(ContentDb *db, ContentStats *out)
{
    out->indexed = query_int(db, "SELECT count(*) FROM docs WHERE text_len>0", -1);
    out->skipped = query_int(db, "SELECT count(*) FROM docs WHERE status>=3", -1);
    int64_t pages = query_int(db, "PRAGMA page_count", 0);
    out->bytes = pages * query_int(db, "PRAGMA page_size", 0);
    return out->indexed >= 0 && out->skipped >= 0;
}
_Static_assert(EX_PROTECTED == 3, "content_db_stats counts statuses from EX_PROTECTED up");

bool content_db_corrupt(const ContentDb *db) { return db->corrupt; }

bool content_db_remove_files(const wchar_t *path)
{
    static const wchar_t *const EXT[] = { L"-wal", L"-shm", L"" };
    bool ok = true;
    for (int i = 0; i < 3; i++) {
        wchar_t p[MAX_PATH + 8];
        _snwprintf_s(p, MAX_PATH + 8, _TRUNCATE, L"%s%s", path, EXT[i]);
        if (!DeleteFileW(p) && GetLastError() != ERROR_FILE_NOT_FOUND &&
            GetLastError() != ERROR_PATH_NOT_FOUND) ok = false;
    }
    return ok;
}

struct sqlite3 *content_db_handle(ContentDb *db) { return db ? db->db : NULL; }
