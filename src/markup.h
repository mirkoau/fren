#ifndef FREN_MARKUP_H
#define FREN_MARKUP_H

#include <stdbool.h>
#include <stddef.h>
#include "doc_text.h"

/* Forward-only XML/HTML scanner over UTF-8 bytes. Never fails: malformed input yields
 * fewer events. Comments, processing instructions and DOCTYPEs (with any entity
 * declarations in them) are skipped, so entity-expansion attacks don't apply. */

typedef enum { MK_END, MK_OPEN, MK_CLOSE, MK_TEXT } MarkupEvent;

typedef struct {
    const char *p, *end;
    bool html;              /* case-insensitive names; script and style are raw text */
    const char *raw_end;    /* html: element whose content is being skipped as raw text */

    const char *name;       /* OPEN, CLOSE: as written, with any namespace prefix */
    int         name_len;
    bool        self_close; /* OPEN: <a/>; no CLOSE follows */
    const char *attrs;
    int         attrs_len;
    const char *text;       /* TEXT: still encoded */
    size_t      text_len;
    bool        cdata;      /* TEXT: contains no entities */
} Markup;

void markup_init(Markup *m, const char *data, size_t len, bool html);
MarkupEvent markup_next(Markup *m);
/* Compares the current element's name without its namespace prefix. */
bool markup_is(const Markup *m, const char *local_name);
/* Decoded value of an attribute, matched without prefix; false if absent or too long. */
bool markup_attr(const Markup *m, const char *local_name, char *out, int cap);
/* Decodes entities; `out` needs n bytes at most. Unknown entities stay as written. */
size_t markup_decode(const char *s, size_t n, char *out);
bool markup_append_text(const Markup *m, DocText *out);

#endif
