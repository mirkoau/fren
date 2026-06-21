#ifndef FREN_CALC_H
#define FREN_CALC_H

#include <stdbool.h>
#include <wchar.h>

/* Parse + evaluate a complete math expression. Returns false when `expr` is not
 * a complete expression, contains no actual operation, or errors (div-by-zero,
 * overflow -> inf/nan). On success writes the numeric result to *out. */
bool calc_eval(const wchar_t *expr, double *out);

/* Format a finite result for display + clipboard (one identical string). */
void calc_format(double value, wchar_t *buf, int buf_len);

#endif
