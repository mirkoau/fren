#ifndef FREN_CODE_TINT_H
#define FREN_CODE_TINT_H

#include <stdint.h>
#include <wchar.h>

/* A light syntax tint for the code preview; good enough for a glance, not a parser. */
enum { TINT_PLAIN, TINT_KEYWORD, TINT_STRING, TINT_COMMENT, TINT_NUMBER, TINT_FUNCTION, TINT_NAME };

/* One class per byte of the line. *state carries open comments and strings to the next line;
 * start with 0. Returns 0 (all plain) for a file type it doesn't know. */
int code_tint_line(const wchar_t *path, const char *line, int len, int *state, uint8_t *classes);

#endif
