#ifndef FREN_PREVIEW_LAYOUT_H
#define FREN_PREVIEW_LAYOUT_H

#include <stdbool.h>
#include "content_result.h"

/* Turns the part of a document around its current match into drawing operations, with the
 * match at the vertical centre. Pure, in logical px. The cost doesn't depend on how large the
 * document is, except that code and tables count the lines before the match. */

typedef enum { PV_SHEET, PV_SLIDE, PV_CODE, PV_TEXT, PV_BOOK, PV_WORD, PV_PDF, PV_KIND_COUNT } PvKind;

typedef enum { PF_CELL, PF_ROW_NO, PF_SLIDE_TITLE, PF_SLIDE, PF_LABEL, PF_NOTES, PF_CODE, PF_TEXT, PF_H1, PF_H2,
               PF_INLINE_CODE, PF_BOOK, PF_CHAPTER, PF_WORD, PF_WORD_H, PF_PDF, PF_COUNT } PvFont;

/* PC_PAPER_* are the page's own colors (theme_paper), the others the theme's. */
typedef enum { PC_BODY, PC_HEADING, PC_MUTED, PC_LINE_NO, PC_WEAK, PC_MATCH_TEXT, PC_MATCH_FILL, PC_WASH, PC_GRID,
               PC_GUTTER, PC_CHIP, PC_DIM, PC_PAPER, PC_PAPER_TEXT, PC_PAPER_HEADING, PC_PAPER_RULE, PC_PAPER_WEAK,
               PC_CODE, PC_COUNT = PC_CODE + 7 } PvColor;

typedef enum { PV_RECT, PV_ROUND, PV_OUTLINE, PV_TEXT_RUN, PV_UNDERLINE } PvOpKind;

/* PV_TEXT_RUN: one line, vertically centred in the box. PV_UNDERLINE: below the text that
 * `font` puts in the box. PV_ROUND: r = corner radius. */
typedef struct { PvOpKind kind; float x, y, w, h, r; int font, color, text_off, text_len; } PvOp;
typedef struct { PvOp ops[2048]; int count; wchar_t text[16384]; int text_len; } PvLayout;

typedef float (*PvMeasure)(void *ctx, PvFont font, const wchar_t *text, int len);

PvKind pv_kind(DocFormat f);
void   pv_layout(const ContentDoc *d, float w, float h, PvMeasure m, void *ctx, PvLayout *out);

#endif
