#include "preview_layout.h"
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "code_tint.h"

#define BEFORE_BYTES  4000    /* how far above the match wrapped text starts */
#define BEFORE_LINES  80
#define LINE_BYTES    12000   /* of one line, more never shows */
#define WORD_BYTES    160     /* longer "words" are broken */
#define SPANS_MAX     32
#define CARDS_MAX     16

typedef struct { int a, b; } Span;

typedef struct {
    const ContentDoc *d;
    const char *text;
    int      len;
    float    w, h;
    PvMeasure m;
    void    *ctx;
    PvLayout *o;
    PvKind   kind;

    float    y;                /* of the next line */
    float    cy;               /* centre of the current match's line */
    bool     found;
    int      mark;             /* index of the first mark at or after the next line */

    PvFont   font;             /* of the text that follows */
    int      color;
    bool     paper;
    Span     code[SPANS_MAX];  /* `inline code` of this line, without its backticks */
    int      code_count;
    const uint8_t *tint;       /* of the bytes from tint_at on, or NULL */
    int      tint_at;

    PvOp     cards[CARDS_MAX]; /* drawn below everything else */
    int      card_count;
} L;

PvKind pv_kind(DocFormat f)
{
    switch (f) {
    case DOC_EXCEL: case DOC_DELIMITED: return PV_SHEET;
    case DOC_PPT:  return PV_SLIDE;
    case DOC_CODE: return PV_CODE;
    case DOC_EPUB: return PV_BOOK;
    case DOC_WORD: return PV_WORD;
    case DOC_PDF:  return PV_PDF;
    default:       return PV_TEXT;
    }
}

/* ---- operations --------------------------------------------------------------- */

static PvOp *push(L *l, PvOpKind kind, float x, float y, float w, float h, int color)
{
    static PvOp spare;
    PvOp *op = l->o->count < (int)ARRAYSIZE(l->o->ops) ? &l->o->ops[l->o->count++] : &spare;
    *op = (PvOp){ .kind = kind, .x = x, .y = y, .w = w, .h = h, .color = color };
    return op;
}

static void push_card(L *l, float x, float y, float w, float h, float r, int color)
{
    if (l->card_count == CARDS_MAX) memmove(l->cards, l->cards + 1, --l->card_count * sizeof(PvOp));
    l->cards[l->card_count++] = (PvOp){ .kind = r > 0 ? PV_ROUND : PV_RECT, .x = x, .y = y, .w = w, .h = h, .r = r, .color = color };
}

static int to_wide(const char *s, int n, wchar_t *out, int cap)
{
    int len = n > 0 ? MultiByteToWideChar(CP_UTF8, 0, s, n, out, cap) : 0;
    for (int i = 0; i < len; i++) if (out[i] == L'\t') out[i] = L' ';
    return len;
}

static float width_of(L *l, PvFont font, const char *s, int n)
{
    wchar_t w[512];
    float sum = 0;
    while (n > 0) {
        int part = n < 500 ? n : 500;
        while (part < n && part > 1 && ((unsigned char)s[part] & 0xC0) == 0x80) part--;
        sum += l->m(l->ctx, font, w, to_wide(s, part, w, 512));
        s += part;
        n -= part;
    }
    return sum;
}

static void push_wide(L *l, const wchar_t *s, int n, float x, float y, float w, float h)
{
    PvLayout *o = l->o;
    if (n <= 0 || o->text_len + n > (int)ARRAYSIZE(o->text) || o->count == (int)ARRAYSIZE(o->ops)) return;
    memcpy(o->text + o->text_len, s, (size_t)n * sizeof(*s));
    PvOp *op = push(l, PV_TEXT_RUN, x, y, w, h, l->color);
    op->font = l->font;
    op->text_off = o->text_len;
    op->text_len = n;
    o->text_len += n;
}

/* Labels such as line numbers. align: 0 left, 0.5 centre, 1 right of the box. */
static void label(L *l, const wchar_t *s, PvFont font, int color, float x, float y, float w, float h, float align)
{
    int n = (int)wcslen(s);
    float tw = l->m(l->ctx, font, s, n);
    l->font = font;
    l->color = color;
    push_wide(l, s, n, x + (w - tw) * align, y, tw, h);
}

static int next_char(const L *l, int at)
{
    do at++; while (at < l->len && ((unsigned char)l->text[at] & 0xC0) == 0x80);
    return at;
}

/* How much of [a, b) fits in `room`, at least one character. */
static int fit(L *l, PvFont font, int a, int b, float room, float *w)
{
    int at = a;
    *w = 0;
    while (at < b) {
        int n = next_char(l, at);
        float cw = width_of(l, font, l->text + at, n - at);
        if (at > a && *w + cw > room) break;
        *w += cw;
        at = n;
    }
    return at;
}

/* ---- styled pieces of a line --------------------------------------------------- */

typedef struct { int end, match; PvFont font; int color; bool hidden, chip; } Piece;   /* match -1 = none */

/* The first match that ends after `at`. */
static int match_after(const L *l, int at)
{
    int lo = 0, hi = l->d->match_count;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if ((int)(l->d->matches[mid].off + l->d->matches[mid].len) <= at) lo = mid + 1; else hi = mid;
    }
    return lo;
}

/* What looks the same from `at` on, up to `end`. */
static Piece piece_at(const L *l, int at, int end)
{
    Piece p = { end, -1, l->font, l->color, false, false };
    int m = match_after(l, at);
    if (m < l->d->match_count) {
        int a = (int)l->d->matches[m].off, b = a + (int)l->d->matches[m].len;
        if (a <= at) p.match = m;
        int stop = a > at ? a : b;
        if (stop < p.end) p.end = stop;
    }
    for (int i = 0; i < l->code_count; i++) {
        int a = l->code[i].a, b = l->code[i].b;
        if (at == a - 1 || at == b) { p.end = at + 1; p.hidden = true; return p; }   /* a backtick */
        if (at >= a && at < b) { p.font = PF_INLINE_CODE; p.chip = true; if (b < p.end) p.end = b; }
        else if (at < a - 1 && a - 1 < p.end) p.end = a - 1;
    }
    if (l->tint) {
        int c = l->tint[at - l->tint_at], k = at + 1;
        while (k < p.end && l->tint[k - l->tint_at] == c) k++;
        p.end = k;
        p.color = PC_CODE + c;
    }
    return p;
}

static float text_width(L *l, int a, int b)
{
    float w = 0;
    while (a < b) {
        Piece p = piece_at(l, a, b);
        if (!p.hidden) w += width_of(l, p.font, l->text + a, p.end - a);
        a = p.end;
    }
    return w;
}

/* Draws one styled piece and notes where the current match is. */
static void draw_piece(L *l, const Piece *p, int a, int b, float x, float y, float w, float h, int *box_at)
{
    wchar_t s[512];
    PvFont font = l->font;
    int color = l->color;
    bool current = p->match >= 0 && p->match == l->d->current;
    if (current) {
        if (!l->found) { l->found = true; l->cy = y + h / 2; }
        PvOp *op = push(l, PV_ROUND, x - 2, y + (h > 20 ? (h - 20) / 2 : 1), w + 4, h > 20 ? 20 : h - 2, PC_MATCH_FILL);
        op->r = 3;
        /* Below the text beside it, which it overlaps a little. */
        PvOp box = *op;
        int at = l->o->count - 1;
        if (op == &l->o->ops[at] && *box_at < at) {
            memmove(&l->o->ops[*box_at + 1], &l->o->ops[*box_at], (size_t)(at - *box_at) * sizeof(PvOp));
            l->o->ops[*box_at] = box;
        }
    }
    l->font = p->font;
    l->color = current ? PC_MATCH_TEXT : p->match >= 0 ? (l->paper ? PC_PAPER_WEAK : PC_WEAK) : p->color;
    if (b - a > 1500) b = a + 1500;
    while (a < b) {
        int part = b - a < 500 ? b - a : 500;
        while (a + part < b && ((unsigned char)l->text[a + part] & 0xC0) == 0x80) part--;
        int n = to_wide(l->text + a, part, s, 512);
        float pw = part == b - a && part < 500 ? w : l->m(l->ctx, p->font, s, n);
        push_wide(l, s, n, x, y, pw, h);
        x += pw;
        w -= pw;
        a += part;
    }
    if (p->match >= 0 && !current) {
        PvOp *u = push(l, PV_UNDERLINE, l->o->count ? l->o->ops[l->o->count - 1].x : x, y,
                       l->o->count ? l->o->ops[l->o->count - 1].w : w, h, PC_MATCH_FILL);
        u->font = p->font;
    }
    l->font = font;
    l->color = color;
}

/* Draws [a, b) at x; returns where it ends. */
static float draw_text(L *l, int a, int b, float x, float y, float h)
{
    int box_at = l->o->count;
    float chip = -1;
    while (a < b) {
        Piece p = piece_at(l, a, b);
        float w = p.hidden ? 0 : width_of(l, p.font, l->text + a, p.end - a);
        if (p.chip && chip < 0) {
            int end = a;
            for (int i = 0; i < l->code_count; i++) if (a >= l->code[i].a && a < l->code[i].b) end = l->code[i].b;
            PvOp *op = push(l, PV_ROUND, x - 3, y + 2, text_width(l, a, end < b ? end : b) + 6, h - 4, PC_CHIP);
            op->r = 3;
            box_at = l->o->count;
            chip = x;
        } else if (!p.chip) {
            chip = -1;
        }
        if (!p.hidden) draw_piece(l, &p, a, p.end, x, y, w, h, &box_at);
        x += w;
        a = p.end;
    }
    return x;
}

/* ---- wrapped text -------------------------------------------------------------- */

static bool finished(const L *l) { return l->found && l->y > l->cy + l->h / 2; }

/* Forgets what is certain to be above the viewport, so there is room for the rest. */
static void compact(L *l)
{
    PvLayout *o = l->o;
    if (l->found || (o->count < 1000 && o->text_len < 8000)) return;
    int n = 0, first = o->text_len;
    for (int i = 0; i < o->count; i++) if (o->ops[i].y + o->ops[i].h >= l->y - l->h) o->ops[n++] = o->ops[i];
    o->count = n;
    for (int i = 0; i < n; i++) if (o->ops[i].kind == PV_TEXT_RUN && o->ops[i].text_off < first) first = o->ops[i].text_off;
    memmove(o->text, o->text + first, (size_t)(o->text_len - first) * sizeof(wchar_t));
    o->text_len -= first;
    for (int i = 0; i < n; i++) if (o->ops[i].kind == PV_TEXT_RUN) o->ops[i].text_off -= first;
}

static bool is_space(char c) { return c == ' ' || c == '\t'; }

/* Wraps [a, b) between x and right, `lh` per line. */
static void para(L *l, int a, int b, float x, float right, float indent, float lh, bool centre)
{
    while (b > a && is_space(l->text[b - 1])) b--;
    for (bool first = true; a < b && !finished(l); first = false) {
        if (!first) { while (a < b && is_space(l->text[a])) a++; if (a == b) break; }
        float room = right - x - (first ? indent : 0), w = 0;
        int end = a;
        while (end < b) {
            int q = end;
            while (q < b && is_space(l->text[q])) q++;
            int r = q;
            while (r < b && !is_space(l->text[r]) && r - q < WORD_BYTES) r = next_char(l, r);
            float ww = text_width(l, end, r);
            if (w + ww > room) {
                if (end == a) {   /* a word wider than the line */
                    while (end < b) {
                        int n = next_char(l, end);
                        float cw = text_width(l, end, n);
                        if (end > a && w + cw > room) break;
                        w += cw;
                        end = n;
                    }
                }
                break;
            }
            w += ww;
            end = r;
        }
        draw_text(l, a, end, x + (first ? indent : 0) + (centre ? (room - w) / 2 : 0), l->y, lh);
        l->y += lh;
        a = end;
        compact(l);
    }
}

static int line_end(const L *l, int a)
{
    int n = l->len - a < LINE_BYTES ? l->len - a : LINE_BYTES;
    const char *p = n > 0 ? (const char *)memchr(l->text + a, '\n', (size_t)n) : NULL;
    if (p) return (int)(p - l->text);
    n += a;
    while (n < l->len && n > a && ((unsigned char)l->text[n] & 0xC0) == 0x80) n--;
    return n;
}

/* The first mark at or after `at`. */
static int mark_from(const L *l, int at)
{
    int lo = 0, hi = l->d->doc.mark_count;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if ((int)l->d->doc.marks[mid].off < at) lo = mid + 1; else hi = mid;
    }
    return lo;
}

static int match_off(const L *l) { return (int)l->d->matches[l->d->current].off; }

/* Where wrapped text starts: a line some way above the match, or a word in a very long
 * line. Such cuts are 2 KB apart, so most steps to another match don't change the wrapping. */
static int flow_start(const L *l)
{
    int off = match_off(l), lo = 0;
    if (off > BEFORE_BYTES) {
        lo = (off - BEFORE_BYTES + 2047) / 2048 * 2048;
        int k = lo;
        while (k < off && k - lo < 400 && l->text[k] != ' ' && l->text[k] != '\n') k++;
        if (k < off && k - lo < 400) lo = k + 1;
        else while (lo < off && ((unsigned char)l->text[lo] & 0xC0) == 0x80) lo++;
    }
    int at = off, lines = 0;
    while (at > lo) {
        if (l->text[at - 1] == '\n' && ++lines > BEFORE_LINES) break;
        at--;
    }
    return at;
}

typedef struct { int heading; bool bullet, chapter, page, slide, notes; } LineMarks;

static LineMarks marks_at(L *l, int a)
{
    LineMarks r = { 0 };
    const DocText *t = &l->d->doc;
    while (l->mark < t->mark_count && (int)t->marks[l->mark].off < a) l->mark++;
    for (; l->mark < t->mark_count && (int)t->marks[l->mark].off == a; l->mark++)
        switch (t->marks[l->mark].kind) {
        case MARK_HEADING: r.heading = (int)t->marks[l->mark].value; break;
        case MARK_BULLET:  r.bullet = true; break;
        case MARK_CHAPTER: r.chapter = true; break;
        case MARK_PAGE:    r.page = true; break;
        case MARK_SLIDE:   r.slide = true; break;
        case MARK_NOTES:   r.notes = true; break;
        }
    return r;
}

static void style(L *l, PvFont font, int color) { l->font = font; l->color = color; }

static void bullet(L *l, int a, int b, float x, float right, float lh)
{
    PvFont font = l->font;
    int color = l->color;
    label(l, L"\x2022", font, color, x, l->y, 0, lh, 0);
    style(l, font, color);
    para(l, a, b, x + 12, right, 0, lh, false);
}

static void find_code(L *l, int a, int b)
{
    l->code_count = 0;
    while (l->code_count < SPANS_MAX) {
        const char *p = (const char *)memchr(l->text + a, '`', (size_t)(b - a));
        const char *q = p && p + 1 < l->text + b ? (const char *)memchr(p + 1, '`', (size_t)(l->text + b - p - 1)) : NULL;
        if (!q) return;
        a = (int)(q - l->text) + 1;
        if (q > p + 1) l->code[l->code_count++] = (Span){ (int)(p - l->text) + 1, (int)(q - l->text) };
    }
}

static void layout_text(L *l)
{
    bool md = l->d->format == DOC_MARKDOWN;
    int a = flow_start(l);
    l->mark = mark_from(l, a);
    for (int b; a < l->len && !finished(l); a = b + 1) {
        b = line_end(l, a);
        LineMarks m = marks_at(l, a);
        int s = a;
        bool starts = a == 0 || l->text[a - 1] == '\n';
        if (md && starts) {
            while (s < b && s - a < 6 && l->text[s] == '#') s++;
            if (s > a && s < b && l->text[s] == ' ') { m.heading = s - a; s++; }
            else {
                s = a;
                while (s < b && is_space(l->text[s])) s++;
                if (s + 1 < b && strchr("-*+", l->text[s]) && l->text[s + 1] == ' ') { m.bullet = true; s += 2; }
                else s = a;
            }
        }
        if (md) find_code(l, s, b);
        style(l, m.heading == 1 ? PF_H1 : m.heading ? PF_H2 : PF_TEXT, m.heading ? PC_HEADING : PC_BODY);
        float lh = m.heading == 1 ? 28.0f : m.heading ? 22.0f : 20.0f;
        if (s == b) l->y += md ? 10 : 20;
        else if (m.bullet) bullet(l, s, b, 18, l->w - 18, lh);
        else para(l, s, b, 18, l->w - 18, 0, lh, false);
        l->code_count = 0;
    }
}

static void layout_word(L *l)
{
    int a = flow_start(l);
    l->mark = mark_from(l, a);
    for (int b; a < l->len && !finished(l); a = b + 1) {
        b = line_end(l, a);
        LineMarks m = marks_at(l, a);
        if (a == b) continue;
        style(l, m.heading ? PF_WORD_H : PF_WORD, m.heading ? PC_PAPER_HEADING : PC_PAPER_TEXT);
        if (m.heading) l->y += 4;
        if (m.bullet) bullet(l, a, b, 26, l->w - 26, 19);
        else para(l, a, b, 26, l->w - 26, 0, m.heading ? 24.0f : 19.0f, false);
        l->y += m.heading ? 4 : m.bullet ? 5 : 14;
    }
}

static void layout_book(L *l)
{
    int a = flow_start(l);
    bool after_title = false;
    l->mark = mark_from(l, a);
    for (int b; a < l->len && !finished(l); a = b + 1) {
        b = line_end(l, a);
        LineMarks m = marks_at(l, a);
        if (m.chapter && l->y > 0) l->y += 42;
        if (a == b) continue;
        if (m.heading) {
            if (!m.chapter && !after_title) l->y += 14;
            style(l, PF_CHAPTER, PC_PAPER_HEADING);
            para(l, a, b, 24, l->w - 24, 0, 24, true);
            l->y += 10;
            push(l, PV_RECT, (l->w - 24) / 2, l->y, 24, 1, PC_PAPER_RULE);
            l->y += 13;
        } else {
            bool starts = a == 0 || l->text[a - 1] == '\n';
            style(l, PF_BOOK, PC_PAPER_TEXT);
            if (m.bullet) bullet(l, a, b, 24, l->w - 24, 21);
            else para(l, a, b, 24, l->w - 24, starts ? 18.0f : 0, 21, false);
        }
        after_title = m.heading != 0;
    }
}

static void layout_pdf(L *l)
{
    const float x = (l->w - 252) / 2;
    int a = flow_start(l);
    l->mark = mark_from(l, a);
    bool starts = a == 0 || (l->mark < l->d->doc.mark_count && (int)l->d->doc.marks[l->mark].off == a);
    float top = starts ? 0 : -l->h;
    if (starts) l->y = 18;
    for (int b, first = a; a < l->len && !finished(l); a = b + 1) {
        b = line_end(l, a);
        LineMarks m = marks_at(l, a);
        if (m.page && a != first) {
            push_card(l, x, top, 252, l->y + 18 - top, 0, PC_PAPER);
            top = l->y + 18 + 8;
            l->y = top + 18;
        }
        style(l, PF_PDF, PC_PAPER_TEXT);
        para(l, a, b, x + 18, x + 252 - 18, 0, 15, false);
    }
    push_card(l, x, top, 252, l->y + (finished(l) ? l->h : 18) - top, 0, PC_PAPER);
}

static void slide_card(L *l, float top)
{
    float h = l->y + 14 - top < 153 ? 153 : l->y + 14 - top;
    push_card(l, 14, top, l->w - 28, h, 3, PC_PAPER);
    push_card(l, 14, top, l->w - 28, 4, 0, PC_PAPER_RULE);
    l->y = top + h;
}

static void layout_slides(L *l)
{
    int a = flow_start(l), off = match_off(l);
    /* Its own slide, if that starts close enough. */
    for (int i = mark_from(l, off + 1) - 1; i >= 0; i--)
        if (l->d->doc.marks[i].kind == MARK_SLIDE) {
            int s = (int)l->d->doc.marks[i].off;
            if (s > a || off - s <= BEFORE_BYTES) a = s;
            break;
        }
    l->mark = mark_from(l, a);
    float top = 0;
    bool notes = false;
    l->paper = true;
    l->y = 16;
    for (int b, first = a; a < l->len && !finished(l); a = b + 1) {
        b = line_end(l, a);
        LineMarks m = marks_at(l, a);
        if (m.slide && a != first) {
            if (!notes) slide_card(l, top);
            top = l->y + 20;
            l->y = top + 16;
            notes = false;
        }
        if (m.notes) {
            if (!notes) slide_card(l, top);
            notes = true;
            l->y += 12;
            label(l, L"SPEAKER NOTES", PF_LABEL, PC_MUTED, 14, l->y, 0, 14, 0);
            l->y += 18;
        }
        l->paper = !notes;
        if (a == b) continue;
        if (notes) {
            style(l, PF_NOTES, PC_BODY);
            para(l, a, b, 14, l->w - 14, 0, 18, false);
        } else if (m.heading) {
            style(l, PF_SLIDE_TITLE, PC_PAPER_HEADING);
            para(l, a, b, 30, l->w - 30, 0, 22, false);
            l->y += 6;
            push(l, PV_RECT, 30, l->y, 28, 2, PC_PAPER_RULE);
            l->y += 8;
        } else {
            style(l, PF_SLIDE, PC_PAPER_TEXT);
            if (m.bullet) bullet(l, a, b, 30, l->w - 30, 18);
            else para(l, a, b, 30, l->w - 30, 0, 18, false);
        }
    }
    if (!notes) slide_card(l, top);
}

/* ---- fixed lines ---------------------------------------------------------------- */

/* The start of the line `at` is in, and how many line ends come before it from `from` on. */
static int line_start(const L *l, int from, int at, int *lines)
{
    int start = from;
    *lines = 0;
    for (const char *p; start < at && (p = (const char *)memchr(l->text + start, '\n', (size_t)(at - start))) != NULL; ) {
        start = (int)(p - l->text) + 1;
        ++*lines;
    }
    return start;
}

/* Up to `max` lines up, and at most 64 KB. */
static int lines_up(const L *l, int start, int max, int *up)
{
    int at = start, low = start > 65536 ? start - 65536 : 0;
    for (*up = 0; *up < max && at > low; ++*up) {
        int k = at - 1;
        while (k > low && l->text[k - 1] != '\n') k--;
        if (k == low && low > 0) break;
        at = k;
    }
    return at;
}

static int next_line(const L *l, int a)
{
    const char *p = a < l->len ? (const char *)memchr(l->text + a, '\n', (size_t)(l->len - a)) : NULL;
    return p ? (int)(p - l->text) + 1 : l->len;
}

static void layout_code(L *l)
{
    enum { TINT_BYTES = 4000 };
    static uint8_t tint[TINT_BYTES];
    const float LH = 17, cw = l->m(l->ctx, PF_CODE, L"0", 1);
    const int off = match_off(l), end = off + (int)l->d->matches[l->d->current].len;
    int number, up, warm;
    int cur = line_start(l, 0, off, &number);
    number++;
    int rows = (int)(l->h / 2 / LH) + 2;
    int a = lines_up(l, cur, BEFORE_LINES, &warm);
    wchar_t no[16];

    int digits = swprintf_s(no, 16, L"%d", number + rows);
    float gutter = 32;
    if (digits * cw + 14 > gutter) gutter = digits * cw + 14;

    /* Whole characters are scrolled off to the left until the match fits. */
    int cut = off - cur > 2000 ? off - 1000 : cur;
    while (cut > cur && ((unsigned char)l->text[cut] & 0xC0) == 0x80) cut--;
    float mx = 0, mw = width_of(l, PF_CODE, l->text + off, end - off < 200 ? end - off : 200);
    for (int i = cut; i < off; i = next_char(l, i))
        mx = l->text[i] == '\t' ? ((float)(int)(mx / (4 * cw) + 0.01f) + 1) * 4 * cw : mx + width_of(l, PF_CODE, l->text + i, next_char(l, i) - i);
    float room = l->w - gutter - 8, scroll = 0;
    if (mx + mw > room) {
        scroll = mx - room / 3;
        if (mw > room * 2 / 3) scroll = mx;
        scroll = (float)(int)(scroll / cw + 0.5f) * cw;
    }

    int state = 0;
    up = warm;
    for (int line = -up; a <= l->len; line++) {
        if (a == l->len && line > 0) break;
        int next = next_line(l, a), b = next > a && l->text[next - 1] == '\n' ? next - 1 : next;
        bool here = a == cur, tinted = b - a <= TINT_BYTES && code_tint_line(l->d->path, l->text + a, b - a, &state, tint);
        if (line >= -rows) {
            l->y = (float)line * LH;
            if (here) {
                push(l, PV_RECT, 0, l->y, l->w, LH, PC_WASH);
                push(l, PV_RECT, 0, l->y, 2, LH, PC_MATCH_FILL);
            }
            swprintf_s(no, 16, L"%d", number + line);
            label(l, no, PF_CODE, PC_LINE_NO, 2, l->y, gutter - 12, LH, 1);
            style(l, PF_CODE, PC_CODE);
            l->tint = tinted ? tint : NULL;
            l->tint_at = a;
            float x = gutter - scroll;
            int at = here ? cut : a, box_at = l->o->count;
            if (!here && cut > cur) at = b;   /* far left of what shows */
            while (at < b && x < l->w) {
                if (l->text[at] == '\t') {
                    x = gutter - scroll + ((float)(int)((x - gutter + scroll) / (4 * cw) + 0.01f) + 1) * 4 * cw;
                    at++;
                    continue;
                }
                Piece p = piece_at(l, at, b);
                const char *tab = (const char *)memchr(l->text + at, '\t', (size_t)(p.end - at));
                if (tab) p.end = (int)(tab - l->text);
                while (at < p.end && x < gutter - 0.01f) {   /* scrolled off */
                    int n = next_char(l, at);
                    x += width_of(l, PF_CODE, l->text + at, n - at);
                    at = n;
                }
                if (at >= p.end || x >= l->w) continue;
                float w;
                int stop = fit(l, PF_CODE, at, p.end, l->w - x, &w);
                if (x + w > l->w) break;
                draw_piece(l, &p, at, stop, x, l->y, w, LH, &box_at);
                x += w;
                if (stop < p.end) break;
                at = stop;
            }
            l->tint = NULL;
            if (line > rows) break;
        }
        if (next == a || b == next) break;   /* the last line */
        a = next;
    }
}

static bool is_number(const char *s, int n)
{
    bool digit = false;
    for (int i = 0; i < n; i++) {
        if (s[i] >= '0' && s[i] <= '9') digit = true;
        else if (!strchr(" .,-+%", s[i]) && (unsigned char)s[i] != 0xC2 && (unsigned char)s[i] != 0xA0) return false;
    }
    return digit;
}

/* One cell's text in [x, x + w), shortened with an ellipsis. */
static void draw_cell(L *l, int a, int b, float x, float y, float w, float h, bool here)
{
    const float dots = l->m(l->ctx, PF_CELL, L"\x2026", 1);
    if (b - a > 2000 && !here) b = a + 2000;
    style(l, PF_CELL, PC_BODY);
    if (here) {   /* the match must show: leave out what is before it if needed */
        const ContentMatch *m = &l->d->matches[l->d->current];
        int off = (int)m->off, end = off + (int)m->len;
        if (off - a > 400 || text_width(l, a, end) + (end < b ? dots : 0) > w) {
            label(l, L"\x2026", PF_CELL, PC_BODY, x, y, dots, h, 0);
            style(l, PF_CELL, PC_BODY);
            x += dots;
            w -= dots;
            a = off;
        }
        if (b - a > 2000) b = a + 2000;
    }
    while (b > a && ((unsigned char)l->text[b - 1] & 0xC0) == 0x80 && b < l->len && ((unsigned char)l->text[b] & 0xC0) == 0x80) b--;
    float tw = b - a > 400 ? w + 1 : text_width(l, a, b);
    if (tw <= w) {
        draw_text(l, a, b, is_number(l->text + a, b - a) ? x + w - tw : x, y, h);
        return;
    }
    float fw;
    int end = fit(l, PF_CELL, a, b, w - dots, &fw);
    if (here) {   /* the whole match, even in a column that is too narrow for it */
        int me = (int)(l->d->matches[l->d->current].off + l->d->matches[l->d->current].len);
        if (end < me && me - a <= 400 && text_width(l, a, me) <= w) end = me;
    }
    x = draw_text(l, a, end, x, y, h);
    if (fw + dots <= w + 0.01f) label(l, L"\x2026", PF_CELL, PC_BODY, x, y, dots, h, 0);
}

static void layout_sheet(L *l)
{
    static const float COLS[] = { 104, 96, 70 };
    const float ROW = 24, GUTTER = 30;
    const DocText *t = &l->d->doc;
    const int off = match_off(l);
    int unused, up, first_col = 0, rows = (int)(l->h / 2 / ROW) + 2;
    int cur = line_start(l, 0, off, &unused), a = lines_up(l, cur, rows, &up);
    int col = 0;
    for (int i = cur; i < off; i++) col += l->text[i] == '\t';
    if (col >= (int)ARRAYSIZE(COLS)) first_col = col;

    /* The row number at `a`: from the last mark, or the number of the line. */
    int mark = mark_from(l, a + 1) - 1, number = 1, from = 0;
    while (mark >= 0 && t->marks[mark].kind != MARK_ROW && t->marks[mark].kind != MARK_SHEET) mark--;
    if (mark >= 0) {
        from = (int)t->marks[mark].off;
        number = t->marks[mark].kind == MARK_ROW ? (int)t->marks[mark].value : 1;
    }
    int passed;
    line_start(l, from, a, &passed);
    number += passed;

    l->mark = mark_from(l, a + 1);
    for (int line = -up; line <= rows && a < l->len; line++) {
        int next = next_line(l, a), b = next > a && l->text[next - 1] == '\n' ? next - 1 : next;
        bool here = a == cur;
        float y = (float)line * ROW, x = GUTTER;
        wchar_t no[16];
        for (; l->mark < t->mark_count && (int)t->marks[l->mark].off <= a; l->mark++) {
            if (t->marks[l->mark].kind == MARK_SHEET) number = 1;
            if (t->marks[l->mark].kind == MARK_ROW) number = (int)t->marks[l->mark].value;
        }
        if (here) push(l, PV_RECT, 0, y, l->w, ROW, PC_WASH);
        push(l, PV_RECT, 0, y, GUTTER, ROW, PC_GUTTER);
        push(l, PV_RECT, 0, y, l->w, 1, PC_GRID);
        swprintf_s(no, 16, L"%d", number);
        label(l, no, PF_ROW_NO, here ? PC_MATCH_FILL : PC_MUTED, 0, y, GUTTER, ROW, 0.5f);
        int c = 0, s = a;
        PvOp outline = { 0 };
        while (s <= b && x < l->w) {
            const char *tab = s < b ? (const char *)memchr(l->text + s, '\t', (size_t)(b - s)) : NULL;
            int e = tab ? (int)(tab - l->text) : b;
            if (c >= first_col) {
                int k = c - first_col;
                float cw = k < (int)ARRAYSIZE(COLS) ? COLS[k] : COLS[2];
                bool hit = here && off >= s && off < e;
                push(l, PV_RECT, x, y, 1, ROW, PC_GRID);
                draw_cell(l, s, e, x + 6, y, (x + cw > l->w ? l->w - x : cw) - 12, ROW, hit);
                if (hit) outline = (PvOp){ .kind = PV_OUTLINE, .x = x, .y = y, .w = cw, .h = ROW, .r = 1.5f, .color = PC_MATCH_FILL };
                x += cw;
            }
            c++;
            s = e + 1;
        }
        if (outline.w > 0) *push(l, PV_OUTLINE, 0, 0, 0, 0, 0) = outline;
        number++;
        a = next;
    }
}

/* ---- all together ---------------------------------------------------------------- */

void pv_layout(const ContentDoc *d, float w, float h, PvMeasure m, void *ctx, PvLayout *out)
{
    static L l;
    memset(&l, 0, sizeof(l));
    out->count = out->text_len = 0;
    if (d->current < 0 || d->current >= d->match_count) return;
    l.d = d;
    l.text = d->doc.text;
    l.len = (int)d->doc.len;
    l.w = w;
    l.h = h;
    l.m = m;
    l.ctx = ctx;
    l.o = out;
    l.kind = pv_kind(d->format);
    l.paper = l.kind == PV_WORD || l.kind == PV_BOOK || l.kind == PV_PDF;
    int back = -1;
    switch (l.kind) {
    case PV_SHEET: layout_sheet(&l);  back = PC_DIM; break;
    case PV_CODE:  layout_code(&l);   back = PC_DIM; break;
    case PV_SLIDE: layout_slides(&l); break;
    case PV_BOOK:  layout_book(&l);   back = PC_PAPER; break;
    case PV_WORD:  layout_word(&l);   back = PC_PAPER; break;
    case PV_PDF:   layout_pdf(&l);    back = PC_DIM; break;
    default:       layout_text(&l);   break;
    }

    /* Move the match to the middle and drop what is out of sight. */
    float dy = h / 2 - l.cy;
    int n = 0, cards = 0;
    for (int i = 0; i < out->count; i++) {
        PvOp *op = &out->ops[i];
        op->y += dy;
        if (op->y < h && op->y + op->h > 0) out->ops[n++] = *op;
    }
    PvOp under[CARDS_MAX + 1];
    if (back >= 0) under[cards++] = (PvOp){ .kind = PV_RECT, .w = w, .h = h, .color = back };
    for (int i = 0; i < l.card_count; i++) {
        PvOp c = l.cards[i];
        c.y += dy;
        if (c.y < h && c.y + c.h > 0) under[cards++] = c;
    }
    if (n + cards > (int)ARRAYSIZE(out->ops)) n = (int)ARRAYSIZE(out->ops) - cards;
    memmove(out->ops + cards, out->ops, (size_t)n * sizeof(PvOp));
    memcpy(out->ops, under, (size_t)cards * sizeof(PvOp));
    out->count = n + cards;
}
