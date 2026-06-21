#include "calc.h"

#include <math.h>
#include <wctype.h>

/* Self-contained recursive-descent arithmetic evaluator. No Win32, no project
 * headers — only the C standard library. Grammar (see design spec):
 *
 *   expr    := term (('+'|'-') term)*
 *   term    := power (('*'|'/'|'of') power)*      # 'of' is multiply
 *   power   := unary ('^' power)?                 # right-associative
 *   unary   := ('+'|'-') unary | postfix
 *   postfix := primary '%'?
 *   primary := number | '(' expr ')'
 */

typedef struct {
    const wchar_t *p;
    bool error;      /* parse or evaluation error */
    bool had_op;     /* a real operation occurred: binary op, '%', or 'of' */
    bool had_digit;  /* at least one numeric literal was parsed */
} CalcParser;

/* An evaluated operand. is_percent is set only while the operand is exactly a
 * single percent literal (e.g. `10%`); any further operation clears it, so the
 * additive level can resolve `A ± A*value` for a bare trailing percent. */
typedef struct {
    double value;
    bool is_percent;
} Operand;

static Operand parse_expr(CalcParser *ps);

static void skip_ws(CalcParser *ps)
{
    while (iswspace(*ps->p)) ps->p++;
}

/* Hand-rolled number scanner: digits with at most one decimal point and at
 * least one digit. Deliberately rejects exponent / inf / nan / hex forms that
 * wcstod would otherwise accept, so stray letters fail the parse. */
static double parse_number(CalcParser *ps)
{
    skip_ws(ps);
    const wchar_t *start = ps->p;
    bool seen_digit = false, seen_dot = false;
    while (*ps->p) {
        if (*ps->p >= L'0' && *ps->p <= L'9') {
            seen_digit = true;
            ps->p++;
        } else if (*ps->p == L'.' && !seen_dot) {
            seen_dot = true;
            ps->p++;
        } else {
            break;
        }
    }
    size_t len = (size_t)(ps->p - start);
    if (!seen_digit || len >= 64) {
        ps->error = true;
        return 0.0;
    }
    /* Convert from a bounded copy so wcstod can't read past the scanned span. */
    wchar_t tmp[64];
    wmemcpy(tmp, start, len);
    tmp[len] = L'\0';
    ps->had_digit = true;
    return wcstod(tmp, NULL);
}

static Operand parse_primary(CalcParser *ps)
{
    skip_ws(ps);
    Operand r = { 0.0, false };
    if (*ps->p == L'(') {
        ps->p++;
        r = parse_expr(ps);
        skip_ws(ps);
        if (*ps->p == L')')
            ps->p++;
        else
            ps->error = true;
        r.is_percent = false; /* a parenthesized group is not a bare percent literal */
        return r;
    }
    r.value = parse_number(ps);
    r.is_percent = false;
    return r;
}

static Operand parse_postfix(CalcParser *ps)
{
    Operand r = parse_primary(ps);
    skip_ws(ps);
    if (*ps->p == L'%') {
        ps->p++;
        r.value /= 100.0;
        r.is_percent = true;
        ps->had_op = true;
    }
    return r;
}

static Operand parse_unary(CalcParser *ps)
{
    skip_ws(ps);
    if (*ps->p == L'+') {
        ps->p++;
        Operand r = parse_unary(ps);
        r.is_percent = false;
        return r;
    }
    if (*ps->p == L'-') {
        ps->p++;
        Operand r = parse_unary(ps);
        r.value = -r.value;
        r.is_percent = false;
        return r;
    }
    return parse_postfix(ps);
}

static Operand parse_power(CalcParser *ps)
{
    Operand base = parse_unary(ps);
    skip_ws(ps);
    if (*ps->p == L'^') {
        ps->p++;
        Operand exp = parse_power(ps); /* right-associative */
        base.value = pow(base.value, exp.value);
        base.is_percent = false;
        ps->had_op = true;
    }
    return base;
}

/* Match the case-insensitive 'of' keyword (= multiply). Requires a non-letter
 * boundary after it so identifiers like "office" don't partially match. */
static bool match_of(CalcParser *ps)
{
    const wchar_t *q = ps->p;
    if ((q[0] == L'o' || q[0] == L'O') && (q[1] == L'f' || q[1] == L'F') &&
        !iswalpha(q[2])) {
        ps->p += 2;
        return true;
    }
    return false;
}

static Operand parse_term(CalcParser *ps)
{
    Operand left = parse_power(ps);
    for (;;) {
        skip_ws(ps);
        wchar_t c = *ps->p;
        if (c == L'*' || c == L'/') {
            ps->p++;
            Operand right = parse_power(ps);
            if (c == L'*') {
                left.value *= right.value;
            } else {
                if (right.value == 0.0)
                    ps->error = true;
                left.value /= right.value;
            }
            left.is_percent = false;
            ps->had_op = true;
        } else if (match_of(ps)) {
            Operand right = parse_power(ps);
            left.value *= right.value;
            left.is_percent = false;
            ps->had_op = true;
        } else {
            break;
        }
    }
    return left;
}

static Operand parse_expr(CalcParser *ps)
{
    Operand left = parse_term(ps);
    for (;;) {
        skip_ws(ps);
        wchar_t c = *ps->p;
        if (c == L'+' || c == L'-') {
            ps->p++;
            Operand right = parse_term(ps);
            if (right.is_percent) {
                /* additive percent: relative to the left operand */
                double delta = left.value * right.value;
                left.value = (c == L'+') ? left.value + delta : left.value - delta;
            } else {
                left.value = (c == L'+') ? left.value + right.value
                                         : left.value - right.value;
            }
            left.is_percent = false;
            ps->had_op = true;
        } else {
            break;
        }
    }
    return left;
}

bool calc_eval(const wchar_t *expr, double *out)
{
    if (!expr)
        return false;

    CalcParser ps = { expr, false, false, false };
    Operand r = parse_expr(&ps);
    skip_ws(&ps);

    if (*ps.p != L'\0')   return false; /* trailing garbage */
    if (ps.error)         return false; /* parse / div-by-zero error */
    if (!ps.had_digit)    return false; /* no number at all */
    if (!ps.had_op)       return false; /* bare or lone-signed number isn't a calc */
    if (!isfinite(r.value)) return false; /* inf / nan / overflow */

    if (out)
        *out = r.value;
    return true;
}

void calc_format(double value, wchar_t *buf, int buf_len)
{
    if (!buf || buf_len <= 0)
        return;

    if (value == 0.0)
        value = 0.0; /* normalize -0.0 so it prints as "0" */

    if (isfinite(value) && value == floor(value) && fabs(value) < 1e15)
        swprintf(buf, (size_t)buf_len, L"%.0f", value);
    else
        swprintf(buf, (size_t)buf_len, L"%.10g", value);

    buf[buf_len - 1] = L'\0';
}
