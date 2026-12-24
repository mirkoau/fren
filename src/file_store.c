#include "file_store.h"
#include "fold.h"
#include <windows.h>
#include <stdlib.h>
#include <string.h>

#define MAP_TOMB UINT32_MAX
#define MAP_MIN_CAP 64
#define MAX_PATH_DEPTH 4096

/* ---------- names ---------- */

int fs_encode_name(const wchar_t *name, int len, uint8_t *out)
{
    uint8_t *o = out;
    for (int i = 0; i < len; i++) {
        unsigned c = (uint16_t)name[i];
        if (c < 0x80) {
            *o++ = (uint8_t)c;
        } else if (c < 0x800) {
            *o++ = (uint8_t)(0xC0 | c >> 6);
            *o++ = (uint8_t)(0x80 | (c & 0x3F));
        } else {
            *o++ = (uint8_t)(0xE0 | c >> 12);
            *o++ = (uint8_t)(0x80 | (c >> 6 & 0x3F));
            *o++ = (uint8_t)(0x80 | (c & 0x3F));
        }
    }
    return (int)(o - out);
}

/* One character past ASCII; damaged bytes give a wrong character, never a wild read. */
static wchar_t decode_wide(const uint8_t *b, int n, int *i)
{
    unsigned c = b[(*i)++];
    int more = c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    if (more > n - *i) more = n - *i;
    c &= more == 2 ? 0x0F : more == 1 ? 0x1F : 0xFF;
    while (more-- > 0) c = c << 6 | (b[(*i)++] & 0x3F);
    return (wchar_t)c;
}

int fs_decode_name(const uint8_t *b, int n, wchar_t *out)
{
    int k = 0;
    for (int i = 0; i < n;)
        out[k++] = b[i] < 0x80 ? (wchar_t)b[i++] : decode_wide(b, n, &i);
    return k;
}

int fs_decode_folded(const uint8_t *b, int n, wchar_t *out)
{
    int k = 0;
    for (int i = 0; i < n;) {
        unsigned c = b[i];
        if (c < 0x80) {
            out[k++] = (wchar_t)(c + (c - 'A' < 26u ? 32 : 0));
            i++;
        } else {
            out[k++] = fold_char(decode_wide(b, n, &i));
        }
    }
    return k;
}

uint32_t fs_char_mask(const wchar_t *f, int len)
{
    uint32_t m = 0;
    for (int i = 0; i < len; i++) {
        unsigned c = (uint16_t)f[i];
        if (c - 'a' < 26u)      m |= 1u << (c - 'a');
        else if (c - '0' < 10u) m |= 1u << (26 + (c & 3));
        else if (c >= 0x80)     m |= 1u << 31;
        else if (c != '.')      m |= 1u << 30;
    }
    return m;
}

int fs_name(const FileStore *fs, uint32_t rec, wchar_t *out, int cap)
{
    wchar_t buf[FS_NAME_BYTES];
    int n = fs_decode_name(fs_name_bytes(fs, rec), fs_rec(fs, rec)->name_len, buf);
    if (n > cap - 1) n = cap - 1;
    memcpy(out, buf, (size_t)n * sizeof(wchar_t));
    out[n] = L'\0';
    return n;
}

/* ---------- lookup tables ---------- */

static uint32_t hash_folded(uint32_t parent, const wchar_t *folded, int len)
{
    uint32_t h = 2166136261u;
    for (int i = 0; i < 4; i++) {
        h ^= (parent >> (i * 8)) & 0xFF;
        h *= 16777619u;
    }
    for (int i = 0; i < len; i++) {
        h ^= (uint16_t)folded[i];
        h *= 16777619u;
    }
    h ^= h >> 15;
    return h;
}

static uint32_t hash_bytes(uint32_t parent, const uint8_t *name, int name_len)
{
    wchar_t f[FS_NAME_BYTES];
    return hash_folded(parent, f, fs_decode_folded(name, name_len, f));
}

static uint32_t rec_hash(const FileStore *fs, uint32_t rec)
{
    const FileRec *r = fs_rec(fs, rec);
    return hash_bytes(r->parent, fs_name_bytes(fs, rec), r->name_len);
}

uint32_t fs_map_size(uint32_t count)
{
    uint32_t cap = MAP_MIN_CAP;
    while ((uint64_t)cap * 3 / 4 < (uint64_t)count + 1 && cap < 1u << 31) cap <<= 1;
    return cap;
}

static bool map_insert(uint32_t *map, uint32_t cap, uint32_t h, uint32_t rec)
{
    uint32_t i = h & (cap - 1);
    while (map[i] != 0 && map[i] != MAP_TOMB) i = (i + 1) & (cap - 1);
    bool fresh = map[i] == 0;
    map[i] = rec + 1;
    return fresh;
}

void fs_map_insert(uint32_t *map, uint32_t cap, uint32_t parent, const uint8_t *name, int name_len,
                   uint32_t rec)
{
    map_insert(map, cap, hash_bytes(parent, name, name_len), rec);
}

static bool map_rebuild(FileStore *fs, uint32_t want)
{
    uint32_t cap = MAP_MIN_CAP;
    while (cap < want * 2) cap <<= 1;
    uint32_t *map = (uint32_t *)calloc(cap, sizeof(uint32_t));
    if (!map) return false;
    uint32_t used = 0;
    for (uint32_t i = fs->base_count; i < fs->count; i++) {
        if (fs_deleted(fs, i)) continue;
        map_insert(map, cap, rec_hash(fs, i), i);
        used++;
    }
    free(fs->map);
    fs->map = map;
    fs->map_cap = cap;
    fs->map_used = used;
    return true;
}

/* ---------- building ---------- */

void fs_init(FileStore *fs)
{
    memset(fs, 0, sizeof(*fs));
}

void fs_free(FileStore *fs)
{
    if (fs->base_mapped) UnmapViewOfFile(fs->base_mem);
    else free(fs->base_mem);
    free(fs->base_dead);
    free(fs->recs);
    free(fs->names);
    free(fs->map);
    uint32_t gen = fs->generation;
    memset(fs, 0, sizeof(*fs));
    fs->generation = gen;
}

/* Doubles while small, then adds 1/16: a store of a whole drive that gains one file must
 * not reserve room for a second drive. */
static uint32_t grown_cap(uint32_t cap, uint32_t need, uint32_t first)
{
    uint64_t n = !cap ? first : cap < 65536 ? (uint64_t)cap * 2 : (uint64_t)cap + cap / 16;
    if (n < need) n = need;
    return n > UINT32_MAX ? UINT32_MAX : (uint32_t)n;
}

static bool set_recs_cap(FileStore *fs, uint32_t ncap)
{
    if (ncap <= fs->cap) return true;
    FileRec *r = (FileRec *)realloc(fs->recs, (size_t)ncap * sizeof(FileRec));
    if (!r) return false;
    fs->recs = r;
    fs->cap = ncap;
    return true;
}

static bool set_names_cap(FileStore *fs, uint32_t ncap)
{
    if (ncap <= fs->names_cap) return true;
    uint8_t *n = (uint8_t *)realloc(fs->names, ncap);
    if (!n) return false;
    fs->names = n;
    fs->names_cap = ncap;
    return true;
}

uint32_t fs_add(FileStore *fs, uint32_t parent, const wchar_t *name, int len, uint16_t flags)
{
    if (!name || len <= 0 || len > FS_NAME_MAX) return FS_NONE;
    if (parent != FS_NONE && parent >= fs->count) return FS_NONE;
    if (fs->count >= FS_NONE - 1) return FS_NONE;

    uint8_t enc[FS_NAME_BYTES];
    wchar_t folded[FS_NAME_MAX];
    uint32_t n = (uint32_t)fs_encode_name(name, len, enc);
    fold_chars(folded, name, len);

    uint32_t t = fs->count - fs->base_count;
    if (n > UINT32_MAX - fs->names_len) return FS_NONE;
    if (t == fs->cap && !set_recs_cap(fs, grown_cap(fs->cap, t + 1, 1024))) return FS_NONE;
    if (fs->names_len + n > fs->names_cap &&
        !set_names_cap(fs, grown_cap(fs->names_cap, fs->names_len + n, 8192))) return FS_NONE;
    if (fs->map && (fs->map_used + 1) * 2 > fs->map_cap && !map_rebuild(fs, fs->map_used + 1)) return FS_NONE;

    uint32_t id = fs->count;
    fs->recs[t] = (FileRec){ parent, fs->names_len, (uint16_t)n, (uint16_t)(flags & ~FILE_REC_DELETED),
                             fs_char_mask(folded, len) };
    memcpy(fs->names + fs->names_len, enc, n);
    fs->names_len += n;
    fs->count++;
    fs->live++;
    if (fs->map && map_insert(fs->map, fs->map_cap, hash_folded(parent, folded, len), id)) fs->map_used++;
    return id;
}

void fs_trim(FileStore *fs)
{
    uint32_t t = fs->count - fs->base_count;
    if (t && fs->cap > t) {
        FileRec *r = (FileRec *)realloc(fs->recs, (size_t)t * sizeof(FileRec));
        if (r) { fs->recs = r; fs->cap = t; }
    }
    if (fs->names_len && fs->names_cap > fs->names_len) {
        uint8_t *n = (uint8_t *)realloc(fs->names, fs->names_len);
        if (n) { fs->names = n; fs->names_cap = fs->names_len; }
    }
}

/* ---------- deleting, paths, lookups ---------- */

void fs_mark_deleted(FileStore *fs, uint32_t rec)
{
    if (rec >= fs->count || fs_deleted(fs, rec)) return;
    fs->live--;
    if (rec < fs->base_count) {
        fs->base_dead[rec >> 3] |= (uint8_t)(1u << (rec & 7));
        return;
    }
    if (fs->map) {
        uint32_t i = rec_hash(fs, rec) & (fs->map_cap - 1);
        while (fs->map[i] != 0) {
            if (fs->map[i] == rec + 1) { fs->map[i] = MAP_TOMB; break; }
            i = (i + 1) & (fs->map_cap - 1);
        }
    }
    fs->recs[rec - fs->base_count].flags |= FILE_REC_DELETED;
}

void fs_mark_subtree_deleted(FileStore *fs, uint32_t rec)
{
    if (rec >= fs->count) return;
    fs_mark_deleted(fs, rec);
    for (uint32_t i = rec + 1; i < fs->count; i++) {
        uint32_t p = fs_rec(fs, i)->parent;
        if (p != FS_NONE && p >= rec && fs_deleted(fs, p)) fs_mark_deleted(fs, i);
    }
}

int fs_full_path(const FileStore *fs, uint32_t rec, wchar_t *out, int cap)
{
    if (rec >= fs->count || cap <= 0) return -1;

    /* Built from the end of `out` backwards, then moved to its start. */
    int pos = cap - 1;
    int steps = 0;
    for (uint32_t r = rec; r != FS_NONE; r = fs_rec(fs, r)->parent) {
        if (++steps > MAX_PATH_DEPTH) return -1;
        wchar_t name[FS_NAME_BYTES];
        int n = fs_decode_name(fs_name_bytes(fs, r), fs_rec(fs, r)->name_len, name);
        if (r != rec && name[n - 1] != L'\\') {
            if (pos == 0) return -1;
            out[--pos] = L'\\';
        }
        if (n > pos) return -1;
        pos -= n;
        memcpy(out + pos, name, (size_t)n * sizeof(wchar_t));
    }
    int len = cap - 1 - pos;
    memmove(out, out + pos, (size_t)len * sizeof(wchar_t));
    out[len] = L'\0';
    return len;
}

static uint32_t find_in(const FileStore *fs, const uint32_t *map, uint32_t cap, uint32_t h,
                        uint32_t parent, const wchar_t *folded, int len, uint32_t mask)
{
    uint32_t i = h & (cap - 1);
    for (uint32_t probes = 0; map[i] != 0 && probes < cap; probes++) {
        uint32_t rec = map[i] - 1;
        if (map[i] != MAP_TOMB && rec < fs->count) {
            const FileRec *r = fs_rec(fs, rec);
            if (r->parent == parent && r->mask == mask && !fs_deleted(fs, rec)) {
                wchar_t f[FS_NAME_BYTES];
                if (fs_decode_folded(fs_name_bytes(fs, rec), r->name_len, f) == len &&
                    wmemcmp(f, folded, (size_t)len) == 0) return rec;
            }
        }
        i = (i + 1) & (cap - 1);
    }
    return FS_NONE;
}

uint32_t fs_find_child(FileStore *fs, uint32_t parent, const wchar_t *name, int len)
{
    if (len <= 0 || len > FS_NAME_MAX) return FS_NONE;
    wchar_t folded[FS_NAME_MAX];
    fold_chars(folded, name, len);
    uint32_t h = hash_folded(parent, folded, len);
    uint32_t mask = fs_char_mask(folded, len);

    uint32_t rec = FS_NONE;
    if (fs->base_map) rec = find_in(fs, fs->base_map, fs->base_map_cap, h, parent, folded, len, mask);
    if (rec != FS_NONE || fs->count == fs->base_count) return rec;
    if (!fs->map && !map_rebuild(fs, fs->count - fs->base_count + 1)) return FS_NONE;
    return find_in(fs, fs->map, fs->map_cap, h, parent, folded, len, mask);
}

/* ---------- whole stores ---------- */

bool fs_needs_compact(const FileStore *fs)
{
    return (uint64_t)(fs->count - fs->live) * 4 > fs->count;
}

void fs_compact(FileStore *fs)
{
    FileStore nf;
    fs_init(&nf);
    uint32_t *remap = (uint32_t *)malloc((size_t)(fs->count ? fs->count : 1) * sizeof(uint32_t));
    if (!remap) return;

    /* Exact size up front: no growth copies, no slack. A failure shows up in fs_add. */
    uint32_t bytes = 0;
    for (uint32_t i = 0; i < fs->count; i++)
        if (!fs_deleted(fs, i)) bytes += fs_rec(fs, i)->name_len;
    set_recs_cap(&nf, fs->live);
    set_names_cap(&nf, bytes);

    for (uint32_t i = 0; i < fs->count; i++) {
        const FileRec *r = fs_rec(fs, i);
        remap[i] = FS_NONE;
        if (fs_deleted(fs, i)) continue;
        uint32_t np = FS_NONE;
        if (r->parent != FS_NONE) {
            np = remap[r->parent];
            if (np == FS_NONE) continue;   /* orphan of a dropped parent */
        }
        wchar_t name[FS_NAME_BYTES];
        int n = fs_decode_name(fs_name_bytes(fs, i), r->name_len, name);
        uint32_t id = fs_add(&nf, np, name, n, r->flags);
        if (id == FS_NONE) {               /* OOM: keep the old store intact */
            fs_free(&nf);
            free(remap);
            return;
        }
        remap[i] = id;
    }
    free(remap);
    nf.generation = fs->generation + 1;
    fs_free(fs);
    *fs = nf;
}

uint32_t fs_append_store(FileStore *dst, const FileStore *src, uint32_t new_root_parent)
{
    if (src->count == 0 || src->base_count != 0) return FS_NONE;
    uint32_t base = dst->count;
    uint32_t tail = base - dst->base_count;
    uint32_t name_base = dst->names_len;
    if ((uint64_t)base + src->count >= FS_NONE - 1) return FS_NONE;
    if ((uint64_t)name_base + src->names_len > UINT32_MAX) return FS_NONE;

    /* Reserve everything up front so a failure leaves dst untouched. */
    if (!set_recs_cap(dst, tail + src->count)) return FS_NONE;
    if (!set_names_cap(dst, name_base + src->names_len)) return FS_NONE;

    memcpy(dst->names + name_base, src->names, src->names_len);
    for (uint32_t i = 0; i < src->count; i++) {
        FileRec r = src->recs[i];
        r.parent = (r.parent == FS_NONE) ? new_root_parent : r.parent + base;
        r.name_off += name_base;
        dst->recs[tail + i] = r;
    }
    dst->count += src->count;
    dst->names_len += src->names_len;
    dst->live += src->live;
    free(dst->map);   /* the next lookup builds it again */
    dst->map = NULL;
    dst->map_cap = dst->map_used = 0;
    return base;
}
