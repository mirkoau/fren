#include "result_merge.h"
#include <string.h>

static bool is_top_app(const SearchResult *a)
{
    return a->index == CALC_SENTINEL || a->pinned || a->base_score >= SCORE_WORD_BOUNDARY;
}

static bool path_eq(const wchar_t *a, const wchar_t *b)
{
    return a && b && a[0] && b[0] && _wcsicmp(a, b) == 0;
}

static bool duplicates_app(const FileResult *f, const MergeAppInfo *info, int n_apps)
{
    if (!info) return false;
    for (int i = 0; i < n_apps; i++)
        if (path_eq(f->path, info[i].path) || path_eq(f->path, info[i].icon_src)) return true;
    return false;
}

int merge_results(const SearchResult *apps, const MergeAppInfo *app_info, int n_apps,
                  const FileResult *files, int n_files,
                  int max_rows, MergedRow *out)
{
    bool app_used[MAX_RESULTS] = { false };
    bool file_ok[FILE_RESULT_MAX] = { false };
    bool file_used[FILE_RESULT_MAX] = { false };
    int n = 0;

    if (max_rows > MERGE_MAX) max_rows = MERGE_MAX;
    if (n_apps > MAX_RESULTS) n_apps = MAX_RESULTS;
    if (n_files > FILE_RESULT_MAX) n_files = FILE_RESULT_MAX;
    for (int i = 0; i < n_files; i++) file_ok[i] = !duplicates_app(&files[i], app_info, n_apps);

    for (int i = 0; i < n_apps && n < max_rows; i++) {
        if (!is_top_app(&apps[i])) continue;
        out[n++] = (MergedRow){ MERGED_APP, i };
        app_used[i] = true;
    }
    for (int i = 0; i < n_files && n < max_rows; i++) {
        if (!file_ok[i] || files[i].score < FILE_EXACT_SCORE) continue;
        out[n++] = (MergedRow){ MERGED_FILE, i };
        file_used[i] = true;
    }
    for (int a = 0, f = 0; n < max_rows; ) {
        while (a < n_apps && app_used[a]) a++;
        while (f < n_files && (!file_ok[f] || file_used[f])) f++;
        if (a < n_apps && (f >= n_files || apps[a].base_score >= files[f].score))
            out[n++] = (MergedRow){ MERGED_APP, a++ };
        else if (f < n_files)
            out[n++] = (MergedRow){ MERGED_FILE, f++ };
        else break;
    }
    return n;
}

MergedSections merge_sections(const SearchResult *apps, const MergeAppInfo *app_info, int n_apps,
                              const FileResult *files, int n_files,
                              const wchar_t *const *docs, int n_docs, MergedRow *out)
{
    MergedRow ranked[MERGE_MAX], names[MERGE_MAX];
    bool listed[MAX_RESULTS] = { false };
    MergedSections m = { 0 };
    int n_names = 0, n = merge_results(apps, app_info, n_apps, files, n_files, MERGE_MAX, ranked);

    if (n_docs > MAX_RESULTS) n_docs = MAX_RESULTS;
    for (int i = 0; i < n; i++) {
        const MergedRow *r = &ranked[i];
        bool app = r->kind == MERGED_APP && !(app_info && app_info[r->src].is_file);
        const wchar_t *path = r->kind == MERGED_FILE ? files[r->src].path : app_info ? app_info[r->src].path : NULL;
        int doc = 0;
        while (doc < n_docs && (listed[doc] || !path_eq(docs[doc], path))) doc++;
        if (doc < n_docs) listed[doc] = true;
        if (app) out[m.apps++] = *r;
        else names[n_names++] = doc < n_docs ? (MergedRow){ MERGED_CONTENT, doc, true } : *r;
    }
    if (n > 0 && !(ranked[0].kind == MERGED_APP && !(app_info && app_info[ranked[0].src].is_file)))
        m.best = m.apps;

    MergedRow *to = out + m.apps;
    for (int i = 0, d = 0; ; ) {
        while (d < n_docs && listed[d]) d++;
        if (i >= n_names && d >= n_docs) break;
        if (i < n_names) to[m.files++] = names[i++];
        if (d < n_docs) to[m.files++] = (MergedRow){ MERGED_CONTENT, d++ };
    }
    return m;
}

int merge_selection_after(bool touched, int best, int found_index, int old_selected, int n_rows)
{
    if (n_rows <= 0) return 0;
    if (!touched) return best;
    if (found_index >= 0 && found_index < n_rows) return found_index;
    if (old_selected < 0) return 0;
    return old_selected < n_rows ? old_selected : n_rows - 1;
}
