#ifndef FREN_CONTENT_MATCH_H
#define FREN_CONTENT_MATCH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "content_query.h"

/* Where a query's words are in a text, found with the index's own tokenizer so that the two
 * always agree. */
typedef struct { uint32_t off, len; int term; } ContentMatch;   /* bytes; whole words */
#define CONTENT_MATCH_MAX 1000

struct sqlite3;
/* `out` holds CONTENT_MATCH_MAX. Returns how many, or -1 on failure. A phrase is one match. */
int content_find_matches(struct sqlite3 *db, const ContentQuery *q, const char *text, size_t len,
                         ContentMatch *out, bool *capped);
/* The first match of the 200 bytes with the most different terms. */
int content_best_match(const ContentMatch *m, int n);

#endif
