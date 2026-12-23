#include "list_layout.h"
#include <math.h>
#include <string.h>
#include <wchar.h>

static int min_i(int a, int b) { return a < b ? a : b; }

/* Places the sections with the given body heights. */
static void stack(ListLayout *l, const int body[SECTION_COUNT], int dpi)
{
    int y = dpi_px(LIST_TOP, dpi);
    for (int s = 0; s < SECTION_COUNT; s++) {
        SectionBox *b = &l->box[s];
        b->head_y = (float)y;
        if (l->head[s] != HEAD_NONE) y += dpi_px(LIST_HEAD_H, dpi);
        b->body_y = (float)y;
        b->body_h = (float)body[s];
        b->alpha = body[s] > 0 ? 1.0f : 0.0f;
        y += body[s];
    }
    l->height = y + dpi_px(LIST_BOTTOM_PAD, dpi);
}

/* The view of a section shown whole, `room` px at most. */
static int view(ListLayout *l, ListSection s, int room, int dpi)
{
    int row = list_row_h(s, dpi), all = l->count[s] * row, h = min_i(dpi_px(LIST_VIEW_H, dpi), room);
    if (h < row) h = row;
    l->reach[s] = l->count[s];
    if (all <= h) return all;
    l->scrolls = s;
    l->scroll_max = all - h;
    return h;
}

void list_layout(int apps, int files, ListSection open, int max_h, int dpi, ListLayout *l)
{
    int head = dpi_px(LIST_HEAD_H, dpi), fixed = dpi_px(LIST_TOP, dpi) + dpi_px(LIST_BOTTOM_PAD, dpi);
    int body[SECTION_COUNT] = { 0 };
    memset(l, 0, sizeof(*l));
    l->count[SECTION_APPS] = apps;
    l->count[SECTION_FILES] = files;
    l->open = l->scrolls = SECTION_NONE;

    if (!apps && !files) {
        stack(l, body, dpi);
        l->height = dpi_px(WINDOW_HEIGHT_BASE, dpi);
    } else if (!files) {
        int top = dpi_px(APPS_TOP, dpi), pad = dpi_px(APPS_BOTTOM_PAD, dpi);
        body[SECTION_APPS] = view(l, SECTION_APPS, max_h - top - pad, dpi);
        stack(l, body, dpi);
        l->box[SECTION_APPS].body_y = (float)top;
        l->height = top + body[SECTION_APPS] + pad;
        l->box[SECTION_FILES].head_y = l->box[SECTION_FILES].body_y = (float)(top + body[SECTION_APPS]);
    } else if (!apps) {
        l->head[SECTION_FILES] = HEAD_PLAIN;
        body[SECTION_FILES] = view(l, SECTION_FILES, max_h - fixed - head, dpi);
        stack(l, body, dpi);
    } else {
        int most = LIST_SPLIT_ROWS;
        while (most > 1 && fixed + 2 * head + min_i(apps, most) * list_row_h(SECTION_APPS, dpi) +
                           min_i(files, most) * list_row_h(SECTION_FILES, dpi) > max_h) most--;
        if (open != SECTION_NONE && l->count[open] > most) {
            ListSection other = open == SECTION_APPS ? SECTION_FILES : SECTION_APPS;
            l->open = open;
            l->head[open] = HEAD_OPEN;
            l->head[other] = HEAD_CLOSED;
            body[open] = view(l, open, max_h - fixed - 2 * head, dpi);
        } else {
            for (int s = 0; s < SECTION_COUNT; s++) {
                l->reach[s] = min_i(l->count[s], most);
                l->head[s] = l->count[s] > most ? HEAD_MORE : HEAD_PLAIN;
                body[s] = l->reach[s] * list_row_h((ListSection)s, dpi);
            }
        }
        stack(l, body, dpi);
    }
}

int list_max_height(int dpi)
{
    ListLayout split, open;
    list_layout(99, 99, SECTION_NONE, 1 << 20, dpi, &split);
    list_layout(99, 99, SECTION_FILES, 1 << 20, dpi, &open);
    return split.height > open.height ? split.height : open.height;
}

bool list_reachable(const ListLayout *l, int row)
{
    if (row < 0) return false;
    ListSection s = list_section(l, row);
    return row - (s == SECTION_FILES ? l->count[SECTION_APPS] : 0) < l->reach[s];
}

int list_nearest(const ListLayout *l, int row)
{
    int apps = l->count[SECTION_APPS], n = apps + l->count[SECTION_FILES];
    if (row >= n) row = n - 1;
    if (row < 0) row = 0;
    if (list_reachable(l, row)) return row;
    ListSection s = list_section(l, row);
    if (l->reach[s]) return (s == SECTION_FILES ? apps : 0) + l->reach[s] - 1;
    return l->reach[SECTION_APPS] ? 0 : l->reach[SECTION_FILES] ? apps : 0;
}

int list_step(const ListLayout *l, int row, int step)
{
    int n = l->count[SECTION_APPS] + l->count[SECTION_FILES];
    for (int i = 0; i < n; i++) {
        row = (row + step + n) % n;
        if (list_reachable(l, row)) break;
    }
    return row;
}

int list_scroll_to(const ListLayout *l, int scroll, int row, int dpi)
{
    ListSection s = list_section(l, row);
    if (l->scrolls == SECTION_NONE) return 0;
    if (s == l->scrolls) {
        int h = list_row_h(s, dpi), top = (row - (s == SECTION_FILES ? l->count[SECTION_APPS] : 0)) * h;
        int view_h = (int)l->box[s].body_h;
        if (top + h > scroll + view_h) scroll = top + h - view_h;
        if (top < scroll) scroll = top;
    }
    if (scroll > l->scroll_max) scroll = l->scroll_max;
    return scroll < 0 ? 0 : scroll;
}

int list_row_top(const ListLayout *l, const SectionBox box[SECTION_COUNT], int row, int dpi)
{
    ListSection s = list_section(l, row);
    int j = row - (s == SECTION_FILES ? l->count[SECTION_APPS] : 0);
    return (int)box[s].body_y + j * list_row_h(s, dpi) - (int)box[s].scroll;
}

int list_row_at(const ListLayout *l, const SectionBox box[SECTION_COUNT], int y, int dpi)
{
    for (int s = 0; s < SECTION_COUNT; s++) {
        int rel = y - (int)box[s].body_y;
        if (rel < 0 || rel >= (int)box[s].body_h) continue;
        int row = (s == SECTION_FILES ? l->count[SECTION_APPS] : 0) + (rel + (int)box[s].scroll) / list_row_h((ListSection)s, dpi);
        if (list_section(l, row) == (ListSection)s && list_reachable(l, row)) return row;
    }
    return -1;
}

ListSection list_head_at(const ListLayout *l, const SectionBox box[SECTION_COUNT], int y, int dpi)
{
    for (int s = 0; s < SECTION_COUNT; s++)
        if (l->head[s] > HEAD_PLAIN && y >= (int)box[s].head_y && y < (int)box[s].head_y + dpi_px(LIST_HEAD_H, dpi))
            return (ListSection)s;
    return SECTION_NONE;
}

static float mix(float a, float b, float t) { return floorf(a + (b - a) * t + 0.5f); }

SectionBox list_box_mix(const SectionBox *a, const SectionBox *b, float t)
{
    return (SectionBox){ mix(a->head_y, b->head_y, t), mix(a->body_y, b->body_y, t), mix(a->body_h, b->body_h, t),
                         mix(a->scroll, b->scroll, t), a->alpha + (b->alpha - a->alpha) * t };
}

void list_location(const wchar_t *path, const wchar_t *profile, wchar_t *out, size_t cch)
{
    const wchar_t *end = wcsrchr(path, L'\\'), *from = path;
    size_t n = profile ? wcslen(profile) : 0;
    out[0] = L'\0';
    if (!end) return;
    if (n && (size_t)(end - path) > n && !_wcsnicmp(path, profile, n) && path[n] == L'\\') from = path + n + 1;
    int names = 0;
    for (const wchar_t *p = end; p > from; p--)
        if (p[-1] == L'\\' && ++names == 2) {
            /* What is left of a drive's or share's top folder is worth its few characters. */
            if (p - from > 3 || from != path) from = p;
            break;
        }
    size_t len = (size_t)(end - from);
    if (len == 2 && from[1] == L':') len = 3;   /* C:\ */
    if (len >= cch) len = cch - 1;
    wmemcpy(out, from, len);
    out[len] = L'\0';
}
