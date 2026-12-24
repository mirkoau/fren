#include "index_cache.h"
#include "file_util.h"
#include "json_io.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define INDEX_CACHE_MAGIC    "FRNI"
#define INDEX_CACHE_VERSION  4
#define INDEX_CACHE_FILE     L"index.bin"
#define INDEX_CACHE_JSON     L"index.json"   /* legacy (versions 1-2) */
#define JSON_VERSION_CURRENT 2
#define HEADER_SIZE          20              /* magic + version + count + hash */
#define RECORD_FIXED_SIZE    14              /* type, source, 6 x u16 lengths */

/* Field capacities (chars, excluding NUL): the loader rejects any length that
 * could not have come from a real IndexEntry. */
#define NAME_MAX_CH   259
#define PATH_MAX_CH   (MAX_PATH - 1)
#define COMP_MAX_CH   127
#define DESC_MAX_CH   255
#define ALT_MAX_CH    63

/* Content hash of the last snapshot saved or loaded, and where, so an
 * unchanged index isn't rewritten every build. Indexer thread only. */
static uint64_t g_last_hash;
static wchar_t  g_last_path[MAX_PATH];

static uint64_t fnv1a64(const unsigned char *p, size_t n)
{
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}

static bool file_exists(const wchar_t *path)
{
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

/* ------------------------------------------------------------------ */
/*  save                                                              */
/* ------------------------------------------------------------------ */

static size_t wlen_clamped(const wchar_t *s, size_t cap)
{
    size_t n = wcslen(s);
    return n > cap ? cap : n;
}

unsigned char *index_cache_serialize(const Index *idx, size_t *len_out)
{
    size_t total = HEADER_SIZE;
    for (int i = 0; i < idx->count; i++) {
        const IndexEntry *e = &idx->entries[i];
        total += RECORD_FIXED_SIZE
               + 2 * (wlen_clamped(e->name, NAME_MAX_CH) + wlen_clamped(e->path, PATH_MAX_CH)
                      + wlen_clamped(e->company, COMP_MAX_CH) + wlen_clamped(e->description, DESC_MAX_CH)
                      + wlen_clamped(e->icon_src, PATH_MAX_CH) + wlen_clamped(e->alt_name, ALT_MAX_CH));
    }

    unsigned char *buf = (unsigned char *)malloc(total);
    if (!buf) return NULL;

    unsigned char *w = buf + HEADER_SIZE;
    for (int i = 0; i < idx->count; i++) {
        const IndexEntry *e = &idx->entries[i];
        const wchar_t *str[6] = { e->name, e->path, e->company, e->description, e->icon_src, e->alt_name };
        const size_t   cap[6] = { NAME_MAX_CH, PATH_MAX_CH, COMP_MAX_CH, DESC_MAX_CH, PATH_MAX_CH, ALT_MAX_CH };
        uint16_t len[6];
        for (int f = 0; f < 6; f++) len[f] = (uint16_t)wlen_clamped(str[f], cap[f]);

        *w++ = (unsigned char)e->type;
        *w++ = (unsigned char)e->source;
        memcpy(w, len, sizeof(len)); w += sizeof(len);
        for (int f = 0; f < 6; f++) {
            memcpy(w, str[f], (size_t)len[f] * 2);
            w += (size_t)len[f] * 2;
        }
    }

    uint64_t hash = fnv1a64(buf + HEADER_SIZE, total - HEADER_SIZE);
    uint32_t version = INDEX_CACHE_VERSION, count = (uint32_t)idx->count;
    memcpy(buf, INDEX_CACHE_MAGIC, 4);
    memcpy(buf + 4, &version, 4);
    memcpy(buf + 8, &count, 4);
    memcpy(buf + 12, &hash, 8);
    *len_out = total;
    return buf;
}

bool index_cache_save_to(const Index *idx, const wchar_t *bin_path)
{
    if (!idx) return false;
    size_t total = 0;
    unsigned char *buf = index_cache_serialize(idx, &total);
    if (!buf) return false;
    uint64_t hash;
    memcpy(&hash, buf + 12, 8);

    bool written = false;
    if (hash == g_last_hash && _wcsicmp(g_last_path, bin_path) == 0 && file_exists(bin_path)) {
        /* Unchanged since the last save/load at this path. */
    } else if (file_write_atomic(bin_path, (const char *)buf, total)) {
        g_last_hash = hash;
        wcsncpy(g_last_path, bin_path, MAX_PATH - 1);
        g_last_path[MAX_PATH - 1] = L'\0';
        written = true;
    }
    free(buf);
    return written;
}

void index_cache_save(const Index *idx)
{
    wchar_t path[MAX_PATH];
    if (!file_data_path(INDEX_CACHE_FILE, path, MAX_PATH)) return;
    index_cache_save_to(idx, path);

    /* Migration: once index.bin exists the legacy JSON snapshot is dead weight. */
    if (file_exists(path)) {
        wchar_t json[MAX_PATH];
        if (file_data_path(INDEX_CACHE_JSON, json, MAX_PATH)) DeleteFileW(json);
    }
}

/* ------------------------------------------------------------------ */
/*  load                                                              */
/* ------------------------------------------------------------------ */

/* Read `n` UTF-16 chars at *r into dst (capacity dst_cap incl. NUL). */
static void take_string(const unsigned char **r, size_t n, wchar_t *dst)
{
    memcpy(dst, *r, n * 2);
    dst[n] = L'\0';
    *r += n * 2;
}

/* Records only; the header's hash has been checked by the caller. */
static bool parse_records(Index *idx, const unsigned char *r, const unsigned char *end, uint32_t count)
{
    for (uint32_t i = 0; i < count; i++) {
        if ((size_t)(end - r) < RECORD_FIXED_SIZE) return false;
        IndexEntry *e = &idx->entries[idx->count];
        memset(e, 0, sizeof(*e));
        e->type = r[0];
        e->source = (EntrySource)r[1];
        uint16_t l[6];
        memcpy(l, r + 2, sizeof(l));
        r += RECORD_FIXED_SIZE;

        if (l[0] > NAME_MAX_CH || l[1] > PATH_MAX_CH || l[2] > COMP_MAX_CH ||
            l[3] > DESC_MAX_CH || l[4] > PATH_MAX_CH || l[5] > ALT_MAX_CH) return false;
        size_t need = 2 * ((size_t)l[0] + l[1] + l[2] + l[3] + l[4] + l[5]);
        if ((size_t)(end - r) < need) return false;

        take_string(&r, l[0], e->name);
        take_string(&r, l[1], e->path);
        take_string(&r, l[2], e->company);
        take_string(&r, l[3], e->description);
        take_string(&r, l[4], e->icon_src);
        take_string(&r, l[5], e->alt_name);

        if (e->path[0]) idx->count++;   /* path is the launch unit; skip empty */
    }
    return r == end;   /* no trailing garbage */
}

bool index_cache_load_buffer(Index *idx, const unsigned char *data, size_t len)
{
    idx->count = 0;   /* all fail-soft paths land at 0 */
    if (len < HEADER_SIZE || memcmp(data, INDEX_CACHE_MAGIC, 4) != 0) return false;

    uint32_t version, count;
    uint64_t hash;
    memcpy(&version, data + 4, 4);
    memcpy(&count, data + 8, 4);
    memcpy(&hash, data + 12, 8);
    if (version != INDEX_CACHE_VERSION || count > MAX_INDEX_ENTRIES) return false;
    if (fnv1a64(data + HEADER_SIZE, len - HEADER_SIZE) != hash) return false;

    if (!index_reserve(idx, (int)count) || !parse_records(idx, data + HEADER_SIZE, data + len, count)) {
        idx->count = 0;
        return false;
    }
    index_finalize(idx);
    return true;
}

bool index_cache_load_from(Index *idx, const wchar_t *bin_path)
{
    if (!idx) return false;
    idx->count = 0;

    size_t len = 0;
    unsigned char *data = (unsigned char *)file_read_all(bin_path, &len);
    if (!data) return false;

    bool ok = index_cache_load_buffer(idx, data, len);
    if (ok) {
        memcpy(&g_last_hash, data + 12, 8);
        wcsncpy(g_last_path, bin_path, MAX_PATH - 1);
        g_last_path[MAX_PATH - 1] = L'\0';
    }
    free(data);
    return ok && idx->count > 0;
}

bool index_cache_load_json_from(Index *idx, const wchar_t *json_path)
{
    if (!idx) return false;
    idx->count = 0;

    cJSON *root = json_read_file(json_path);
    if (!root) return false;

    cJSON *jver = cJSON_GetObjectItemCaseSensitive(root, "version");
    if (!cJSON_IsNumber(jver) || (jver->valueint != JSON_VERSION_CURRENT && jver->valueint != 1)) {
        cJSON_Delete(root);
        return false;
    }

    cJSON *arr = cJSON_GetObjectItemCaseSensitive(root, "entries");
    int n = cJSON_GetArraySize(arr);
    if (!cJSON_IsArray(arr) || !index_reserve(idx, n < MAX_INDEX_ENTRIES ? n : MAX_INDEX_ENTRIES)) {
        cJSON_Delete(root);
        return false;
    }

    cJSON *item;
    cJSON_ArrayForEach(item, arr) {
        if (idx->count >= idx->cap) break;

        IndexEntry *e = &idx->entries[idx->count];
        memset(e, 0, sizeof(*e));

        if (!json_get_wstring(item, "path", e->path, MAX_PATH) || !e->path[0])
            continue;

        json_get_wstring(item, "name", e->name, 260);
        json_get_wstring(item, "company", e->company, 128);
        json_get_wstring(item, "description", e->description, 256);
        json_get_wstring(item, "icon_src", e->icon_src, MAX_PATH);

        cJSON *jt = cJSON_GetObjectItemCaseSensitive(item, "type");
        cJSON *js = cJSON_GetObjectItemCaseSensitive(item, "source");
        if (cJSON_IsNumber(jt)) e->type = jt->valueint;
        if (cJSON_IsNumber(js)) e->source = (EntrySource)js->valueint;

        idx->count++;
    }

    cJSON_Delete(root);
    index_finalize(idx);
    return idx->count > 0;
}

bool index_cache_load(Index *idx)
{
    wchar_t path[MAX_PATH];
    if (!file_data_path(INDEX_CACHE_FILE, path, MAX_PATH)) return false;
    if (file_exists(path)) return index_cache_load_from(idx, path);

    /* No binary snapshot yet: migrate the legacy JSON one (deleted on next save). */
    wchar_t json[MAX_PATH];
    if (file_data_path(INDEX_CACHE_JSON, json, MAX_PATH) && file_exists(json))
        return index_cache_load_json_from(idx, json);
    idx->count = 0;
    return false;
}
