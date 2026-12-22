#ifndef FREN_DOC_TEXT_H
#define FREN_DOC_TEXT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* What an extractor produces: UTF-8 text plus the structure the preview needs. */

typedef enum { EX_OK, EX_TRUNCATED, EX_EMPTY, EX_PROTECTED, EX_FAILED, EX_TIMEOUT,
               EX_NOT_RUN   /* never stored: cancelled, paused, or the worker couldn't start */
} ExtractStatus;

typedef enum {
    MARK_HEADING = 1,   /* value = level, 1..6 */
    MARK_CHAPTER, MARK_PAGE, MARK_SLIDE, MARK_NOTES,
    MARK_SHEET,         /* value = 0-based sheet */
    MARK_ROW,           /* value = row number; only where it isn't the previous one + 1 */
    MARK_BULLET
} DocMarkKind;

/* Applies to the line that starts at byte `off`. */
typedef struct { uint32_t off, kind, value; } DocMark;

#define DOC_TEXT_MAX  (4u * 1024 * 1024)
#define DOC_MARKS_MAX 65536

typedef struct {
    char    *text;      /* not NUL-terminated */
    size_t   len, cap;
    DocMark *marks;     /* ascending off */
    int      mark_count, mark_cap;
    bool     truncated; /* text beyond DOC_TEXT_MAX was dropped */
    bool     oom;
} DocText;

/* Appends valid UTF-8; control characters other than \n and \t become spaces. False once
 * the document is full (what fits is kept, cut at a code point) or out of memory. */
bool doc_text_append(DocText *d, const char *utf8, size_t n);
/* Marks the current end of the text. False (and no mark) at the cap. */
bool doc_text_mark(DocText *d, DocMarkKind kind, uint32_t value);
void doc_text_free(DocText *d);

#endif
