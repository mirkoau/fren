#ifndef FREN_CONTENT_DB_H
#define FREN_CONTENT_DB_H

#include <stdbool.h>
#include <stdint.h>
#include <wchar.h>
#include "doc_text.h"

/* content.db: the stored text of every indexed document plus its FTS5 word index.
 * One writer (content_indexer) and one reader (content_search), each with its own
 * connection; a ContentDb belongs to the thread that opened it. */

typedef struct ContentDb ContentDb;

typedef struct {
    int64_t id;         /* set by lookup/each; ignored by put */
    int64_t size;
    int64_t mtime;      /* FILETIME */
    int     extractor;  /* doc_format_version() that produced the text */
    int     status;     /* ExtractStatus */
} ContentMeta;

typedef struct {
    int     indexed;    /* documents with text */
    int     skipped;    /* protected, failed, timed out */
    int64_t bytes;      /* database size */
} ContentStats;

/* The writer creates the file, and recreates one that is damaged or has another schema
 * version. The reader returns NULL when there is no usable database. */
ContentDb *content_db_open(const wchar_t *path, bool writer);
void       content_db_close(ContentDb *db);   /* commits */

/* Paths are matched without regard to case, but accents matter: Café.txt isn't Cafe.txt. */
bool content_db_lookup(ContentDb *db, const wchar_t *path, ContentMeta *out);
/* Adds or replaces a document. `t` may be NULL when there is no text to store. */
bool content_db_put(ContentDb *db, const wchar_t *path, const ContentMeta *m, const DocText *t);
bool content_db_delete(ContentDb *db, const wchar_t *path);
bool content_db_delete_under(ContentDb *db, const wchar_t *folder);
/* Visits every document; the callback returns false to stop. It must not change the db. */
bool content_db_each(ContentDb *db, bool (*cb)(void *ctx, const wchar_t *path,
                                               const ContentMeta *m), void *ctx);
bool content_db_get_text(ContentDb *db, int64_t id, DocText *out);   /* doc_text_free it */

/* Changes are grouped in a transaction until this. */
bool content_db_commit(ContentDb *db);
/* Drops the remains of deleted text from the file. */
bool content_db_compact(ContentDb *db);
/* Remembers, in the current transaction, that a compact is due, in case fren quits first. */
bool content_db_want_compact(ContentDb *db);
bool content_db_needs_compact(ContentDb *db);
bool content_db_stats(ContentDb *db, ContentStats *out);
/* A call failed because the file is damaged: close, content_db_remove_files, reopen. */
bool content_db_corrupt(const ContentDb *db);
bool content_db_remove_files(const wchar_t *path);

struct sqlite3 *content_db_handle(ContentDb *db);

#endif
