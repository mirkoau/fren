#ifndef FREN_LIST_LAYOUT_H
#define FREN_LIST_LAYOUT_H

#include <stdbool.h>
#include "dpi.h"

/* Where the dropdown's parts are. Results come in two sections, apps and then files. With
 * both there, each shows its first rows under a header; opening one shows it whole in a
 * scrolling view and folds the other to its header. Pure; device px, except the constants. */
#define LIST_SPLIT_ROWS   3    /* rows per section while neither is open */
#define LIST_TOP         71    /* below the separator */
#define LIST_HEAD_H      34
#define LIST_VIEW_H     318    /* the most of a section that shows at once */
#define LIST_BOTTOM_PAD   8
#define APP_ROW_H        62
#define FILE_ROW_H       44
#define APPS_TOP         76    /* apps alone have no header */
#define APPS_BOTTOM_PAD  12

typedef enum { SECTION_NONE = -1, SECTION_APPS, SECTION_FILES, SECTION_COUNT } ListSection;

typedef enum {
    HEAD_NONE,
    HEAD_PLAIN,     /* Files */
    HEAD_MORE,      /* Files                Show 6 more */
    HEAD_OPEN,      /* Files . 9 */
    HEAD_CLOSED     /* Files  9 results  Show all files */
} HeadKind;

typedef struct {
    float head_y, body_y, body_h;
    float scroll;                       /* of the rows in the body */
    float alpha;                        /* of the body */
} SectionBox;

typedef struct {
    SectionBox  box[SECTION_COUNT];     /* scroll is 0 */
    HeadKind    head[SECTION_COUNT];
    int         count[SECTION_COUNT];   /* rows there are */
    int         reach[SECTION_COUNT];   /* rows the highlight can go to: 0 when folded */
    ListSection open;                   /* the one shown whole beside a folded one */
    ListSection scrolls;                /* the one with more rows than fit its view */
    int         scroll_max;
    int         height;                 /* of the window */
} ListLayout;

static inline int list_row_h(ListSection s, int dpi)
{
    return dpi_px(s == SECTION_FILES ? FILE_ROW_H : APP_ROW_H, dpi);
}

/* `open` only counts if that section has rows to hide and the other one any at all.
 * The window stays within max_h if at least a row of each section fits. */
void list_layout(int apps, int files, ListSection open, int max_h, int dpi, ListLayout *out);
int  list_max_height(int dpi);

/* Rows are numbered through both sections. */
static inline ListSection list_section(const ListLayout *l, int row)
{
    return row < l->count[SECTION_APPS] ? SECTION_APPS : SECTION_FILES;
}
bool list_reachable(const ListLayout *l, int row);
int  list_nearest(const ListLayout *l, int row);           /* row, or a reachable one near it */
int  list_step(const ListLayout *l, int row, int step);    /* wraps; step is 1 or -1 */
/* `scroll`, moved just enough that `row` shows whole. */
int  list_scroll_to(const ListLayout *l, int scroll, int row, int dpi);

/* Top of `row` for these boxes (a layout's, or those of a moment between two layouts). */
int  list_row_top(const ListLayout *l, const SectionBox box[SECTION_COUNT], int row, int dpi);
/* The row at y, or -1. */
int  list_row_at(const ListLayout *l, const SectionBox box[SECTION_COUNT], int y, int dpi);
/* The section whose header is at y and does something when clicked, or SECTION_NONE. */
ListSection list_head_at(const ListLayout *l, const SectionBox box[SECTION_COUNT], int y, int dpi);

SectionBox list_box_mix(const SectionBox *a, const SectionBox *b, float t);   /* whole px */

/* The folder a file is in, short: its last two names, without the user's own folder. */
void list_location(const wchar_t *path, const wchar_t *profile, wchar_t *out, size_t cch);

#endif
