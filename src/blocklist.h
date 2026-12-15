#ifndef FREN_BLOCKLIST_H
#define FREN_BLOCKLIST_H

#include <windows.h>
#include <stdbool.h>

/* User-hidden entries. Keyed by the entry's launch path (the same `path` field
 * execute_selected uses: .lnk path, file path, steam://…, shell:AppsFolder\…,
 * or a target exe). search_query skips any entry whose path is listed, so a
 * blocked item never scores into results. UI-thread-owned (mutated by the
 * launcher window's Shift+Del and the settings dialog, read during search) —
 * no internal locking needed. */

#define MAX_BLOCKED_ENTRIES 256

typedef struct {
    wchar_t path[MAX_PATH];   /* launch key */
    wchar_t name[260];        /* display name, for the settings list */
} BlockEntry;

#define BLOCK_TABLE_SIZE 1024   /* pow2, 4x MAX_BLOCKED_ENTRIES */

typedef struct BlockList {
    BlockEntry entries[MAX_BLOCKED_ENTRIES];
    int        count;
    /* Open-addressed hash set over entries[].path (entry index + 1; 0 = empty),
     * rebuilt by every mutator so blocklist_contains is O(1). */
    short      table[BLOCK_TABLE_SIZE];
} BlockList;

void blocklist_init(BlockList *bl);

/* Reads %APPDATA%\fren\blocklist.json. Silent on missing/corrupt file. */
void blocklist_load(BlockList *bl);
void blocklist_load_from(BlockList *bl, const wchar_t *json_path);

/* Writes %APPDATA%\fren\blocklist.json. Silent on failure. */
void blocklist_save(const BlockList *bl);
void blocklist_save_to(const BlockList *bl, const wchar_t *json_path);

/* Drop every entry (and the lookup table). */
void blocklist_clear(BlockList *bl);

/* Built-in, non-persisted filter for uninstallers: true when the folded display
 * name or the file name of `path` contains an "uninstall" word in a handful of
 * languages, or the file name starts with "unins0" (Inno Setup's unins000.exe).
 * Pure. Applied by merge_segments to Start Menu / App Paths / Program Files apps. */
bool blocklist_is_uninstaller(const wchar_t *name, const wchar_t *path);

/* Case-insensitive membership test on `path`. NULL list -> false. */
bool blocklist_contains(const BlockList *bl, const wchar_t *path);

/* Append (path, name). No-op (returns false) on empty path, duplicate, or full
 * list. */
bool blocklist_add(BlockList *bl, const wchar_t *path, const wchar_t *name);

/* Remove the entry at index, shifting the tail down. */
bool blocklist_remove_at(BlockList *bl, int index);

#endif /* FREN_BLOCKLIST_H */
