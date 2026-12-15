#include "blocklist.h"
#include "file_util.h"
#include "json_io.h"
#include "path_hash.h"
#include "fold.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define BLOCKLIST_FILE L"blocklist.json"

/* ---- public API -------------------------------------------------------- */

void blocklist_init(BlockList *bl)
{
    memset(bl, 0, sizeof(*bl));
}

static void table_rebuild(BlockList *bl)
{
    memset(bl->table, 0, sizeof(bl->table));
    for (int i = 0; i < bl->count; i++) {
        unsigned p = path_hash_i(bl->entries[i].path) & (BLOCK_TABLE_SIZE - 1);
        while (bl->table[p]) p = (p + 1) & (BLOCK_TABLE_SIZE - 1);
        bl->table[p] = (short)(i + 1);
    }
}

/* Already in fold_char form (lowercase, accents stripped). */
static const wchar_t *const UNINSTALL_WORDS[] = {
    L"uninstall",                 /* also covers "uninstaller" */
    L"deinstallieren",
    L"desinstaller",              /* d\u00e9sinstaller */
    L"desinstalar",
    L"disinstalla",
    L"verwijderen",
    L"\u0443\u0434\u0430\u043b\u0438\u0442\u044c",
    L"\u5378\u8f7d",
    L"\u30a2\u30f3\u30a4\u30f3\u30b9\u30c8\u30fc\u30eb",
};

static bool folded_contains_word(const wchar_t *folded)
{
    for (size_t i = 0; i < sizeof(UNINSTALL_WORDS) / sizeof(UNINSTALL_WORDS[0]); i++)
        if (wcsstr(folded, UNINSTALL_WORDS[i])) return true;
    return false;
}

bool blocklist_is_uninstaller(const wchar_t *name, const wchar_t *path)
{
    wchar_t buf[MAX_PATH];

    if (name && name[0]) {
        int n = (int)wcslen(name);
        if (n > MAX_PATH - 1) n = MAX_PATH - 1;
        fold_chars(buf, name, n);
        buf[n] = L'\0';
        CharLowerBuffW(buf, (DWORD)n);   /* towlower is ASCII-only in the C locale */
        if (folded_contains_word(buf)) return true;
    }
    if (path && path[0]) {
        const wchar_t *base = wcsrchr(path, L'\\');
        base = base ? base + 1 : path;
        int n = (int)wcslen(base);
        if (n > MAX_PATH - 1) n = MAX_PATH - 1;
        fold_chars(buf, base, n);
        buf[n] = L'\0';
        CharLowerBuffW(buf, (DWORD)n);
        if (folded_contains_word(buf)) return true;
        if (wcsncmp(buf, L"unins0", 6) == 0) return true;
    }
    return false;
}

void blocklist_clear(BlockList *bl)
{
    if (!bl) return;
    bl->count = 0;
    table_rebuild(bl);
}

bool blocklist_contains(const BlockList *bl, const wchar_t *path)
{
    if (!bl || !path || !path[0] || bl->count == 0) return false;
    unsigned p = path_hash_i(path) & (BLOCK_TABLE_SIZE - 1);
    while (bl->table[p]) {
        if (_wcsicmp(bl->entries[bl->table[p] - 1].path, path) == 0) return true;
        p = (p + 1) & (BLOCK_TABLE_SIZE - 1);
    }
    return false;
}

bool blocklist_add(BlockList *bl, const wchar_t *path, const wchar_t *name)
{
    if (!bl || !path || !path[0]) return false;
    if (blocklist_contains(bl, path)) return false;
    if (bl->count >= MAX_BLOCKED_ENTRIES) return false;

    BlockEntry *e = &bl->entries[bl->count];
    memset(e, 0, sizeof(*e));
    wcsncpy_s(e->path, MAX_PATH, path, _TRUNCATE);
    if (name) wcsncpy_s(e->name, 260, name, _TRUNCATE);
    bl->count++;
    table_rebuild(bl);
    return true;
}

bool blocklist_remove_at(BlockList *bl, int index)
{
    if (!bl || index < 0 || index >= bl->count) return false;
    for (int i = index; i < bl->count - 1; i++)
        bl->entries[i] = bl->entries[i + 1];
    bl->count--;
    table_rebuild(bl);
    return true;
}

void blocklist_load_from(BlockList *bl, const wchar_t *json_path)
{
    if (!bl) return;

    cJSON *root = json_read_file(json_path);
    if (!root) return;

    cJSON *arr = cJSON_GetObjectItemCaseSensitive(root, "entries");
    if (!cJSON_IsArray(arr)) { cJSON_Delete(root); return; }

    bl->count = 0;

    cJSON *item;
    cJSON_ArrayForEach(item, arr) {
        if (bl->count >= MAX_BLOCKED_ENTRIES) break;

        BlockEntry *e = &bl->entries[bl->count];
        memset(e, 0, sizeof(*e));
        if (!json_get_wstring(item, "path", e->path, MAX_PATH) || !e->path[0])
            continue;
        json_get_wstring(item, "name", e->name, 260);

        bl->count++;
    }

    cJSON_Delete(root);
    table_rebuild(bl);
}

void blocklist_load(BlockList *bl)
{
    wchar_t json_path[MAX_PATH];
    if (!file_data_path(BLOCKLIST_FILE, json_path, MAX_PATH)) return;
    blocklist_load_from(bl, json_path);
}

void blocklist_save_to(const BlockList *bl, const wchar_t *json_path)
{
    if (!bl) return;

    cJSON *root = cJSON_CreateObject();
    if (!root) return;
    cJSON *arr = cJSON_AddArrayToObject(root, "entries");

    for (int i = 0; i < bl->count; i++) {
        const BlockEntry *e = &bl->entries[i];
        cJSON *obj = cJSON_CreateObject();
        json_add_wstring(obj, "path", e->path);
        json_add_wstring(obj, "name", e->name);
        cJSON_AddItemToArray(arr, obj);
    }

    json_write_file(root, json_path, false);
}

void blocklist_save(const BlockList *bl)
{
    wchar_t json_path[MAX_PATH];
    if (!file_data_path(BLOCKLIST_FILE, json_path, MAX_PATH)) return;
    blocklist_save_to(bl, json_path);
}
