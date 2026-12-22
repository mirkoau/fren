#ifndef FREN_CONTENT_QUERY_H
#define FREN_CONTENT_QUERY_H

#include <stdbool.h>
#include <wchar.h>

/* What the user typed -> an FTS5 expression. Every word is quoted, so nothing in it can act
 * as query syntax. */
#define CONTENT_TERMS_MAX 16

typedef struct { char text[256]; bool prefix; } ContentTerm;   /* UTF-8 */
typedef struct { ContentTerm terms[CONTENT_TERMS_MAX]; int count; char fts[8192]; } ContentQuery;

/* Whether the query asks for text search: its first non-space is '?'. *rest is what follows. */
bool content_query_prefixed(const wchar_t *query, const wchar_t **rest);
/* False if there are fewer than min_alnum letters and digits. Words match as prefixes,
 * "quoted phrases" exactly; an unclosed quote is still being typed, so it is a prefix too. */
bool content_query_parse(const wchar_t *rest, int min_alnum, ContentQuery *out);

#endif
