#include "uwp_apps.h"
#include "dedup.h"
#include <string.h>
#include <wchar.h>

bool uwp_is_parsing_name(const wchar_t *parsing_name)
{
    if (!parsing_name || !*parsing_name) return false;
    return wcschr(parsing_name, L'!') != NULL;
}

void uwp_build_launch_uri(const wchar_t *parsing_name,
                          wchar_t *out, size_t out_cap)
{
    if (!out || out_cap == 0) return;
    out[0] = L'\0';
    if (!parsing_name) return;
    _snwprintf(out, out_cap, L"shell:AppsFolder\\%s", parsing_name);
    out[out_cap - 1] = L'\0';
}

/* Implemented in Task 6. */
void uwp_apps_scan(Index *idx, struct DedupSet *dedup)
{
    (void)idx;
    (void)dedup;
}
