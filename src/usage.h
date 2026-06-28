#ifndef USAGE_H
#define USAGE_H

#include <windows.h>
#include <stdbool.h>

#define MAX_USAGE_ENTRIES 4096
#define MAX_LAUNCH_HISTORY 20

typedef struct {
    wchar_t path[MAX_PATH];
    ULONGLONG timestamps[MAX_LAUNCH_HISTORY]; /* Unix seconds, newest at [0] */
    int count;                                 /* valid entries in timestamps */
} UsageEntry;

typedef struct UsageData {
    UsageEntry entries[MAX_USAGE_ENTRIES];
    int count;
    SRWLOCK lock;
} UsageData;

void usage_init(UsageData *ud);
void usage_load(UsageData *ud);
void usage_load_from(UsageData *ud, const wchar_t *json_path);
void usage_save(const UsageData *ud);
void usage_record_launch(UsageData *ud, const wchar_t *path);
void usage_record_launch_at(UsageData *ud, const wchar_t *path, ULONGLONG now_unix);
int  usage_get_count(const UsageData *ud, const wchar_t *path);
double usage_get_boost(const UsageData *ud, const wchar_t *path);

/* Pure helper, exposed for testing. */
double usage_compute_boost(const ULONGLONG *timestamps, int count, ULONGLONG now_unix);

/* Raw unclamped decayed launch weight Σ 0.5^(age_days/14) for *path*, the
 * ranking key for the frequent-apps row. 0.0 if the path has no history.
 * Acquires the usage lock shared. */
double usage_frecency_score(const UsageData *ud, const wchar_t *path, ULONGLONG now_unix);

#endif
