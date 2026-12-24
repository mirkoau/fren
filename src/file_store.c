#include "file_store.h"
#include "fold.h"
#include <stdlib.h>
#include <string.h>

#define MAP_TOMB UINT32_MAX
#define MAP_MIN_CAP 64
#define MAX_PATH_DEPTH 4096

static uint32_t hash_start(uint32_t parent)
{
    uint32_t h = 2166136261u;
    for (int i = 0; i < 4; i++) {
        h ^= (parent >> (i * 8)) & 0xFF;
        h *= 16777619u;
    }
    return h;
}

static uint32_t hash_folded(uint32_t parent, const wchar_t *folded, int len)
{
    uint32_t h = hash_start(parent);
    for (int i = 0; i < len; i++) {
        h ^= (uint16_t)folded[i];
        h *= 16777619u;
    }
    h ^= h >> 15;
    return h;
}

static uint32_t hash_unfolded(uint32_t parent, const wchar_t *name, int len)
{
    uint32_t h = hash_start(parent);
    for (int i = 0; i < len; i++) {
        h ^= (uint16_t)fold_char(name[i]);
        h *= 16777619u;
    }
    h ^= h >> 15;
    return h;
}

static uint32_t rec_hash(const FileStore *fs, uint32_t rec)
{
    const FileRec *r = &fs->recs[rec];
    return hash_folded(r->parent, fs->folded + r->name_off, r->name_len);
}

static void map_insert_raw(uint32_t *map, uint32_t cap, uint32_t h, uint32_t rec)
{
    uint32_t i = h & (cap - 1);
    while (map[i] != 0) i = (i + 1) & (cap - 1);
    map[i] = rec + 1;
}

static bool map_rebuild(FileStore *fs, uint32_t want)
{
    uint32_t cap = MAP_MIN_CAP;
    while (cap < want * 2) cap <<= 1;
    uint32_t *map = (uint32_t *)calloc(cap, sizeof(uint32_t));
    if (!map) return false;
    uint32_t used = 0;
    for (uint32_t i = 0; i < fs->count; i++) {
        if (fs->recs[i].flags & FILE_REC_DELETED) continue;
        map_insert_raw(map, cap, rec_hash(fs, i), i);
        used++;
    }
    free(fs->map);
    fs->map = map;
    fs->map_cap = cap;
    fs->map_used = used;
    return true;
}

static uint32_t ext_hash_of(const wchar_t *name, int len, uint16_t flags)
{
    if (flags & FILE_REC_DIR) return 0;
    int dot = -1;
    for (int i = len - 1; i > 0; i--) {
        if (name[i] == L'.') { dot = i; break; }
    }
    if (dot < 0 || dot == len - 1) return 0;
    uint32_t h = 2166136261u;
    for (int i = dot + 1; i < len; i++) {
        h ^= (uint16_t)fold_char(name[i]);
        h *= 16777619u;
    }
    return h ? h : 1;
}

void fs_init(FileStore *fs)
{
    memset(fs, 0, sizeof(*fs));
}

void fs_free(FileStore *fs)
{
    free(fs->recs);
    free(fs->names);
    free(fs->folded);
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

static bool grow_recs(FileStore *fs)
{
    if (fs->count < fs->cap) return true;
    return set_recs_cap(fs, grown_cap(fs->cap, fs->count + 1, 1024));
}

static bool set_names_cap(FileStore *fs, uint32_t ncap)
{
    if (ncap <= fs->names_cap) return true;
    wchar_t *n = (wchar_t *)realloc(fs->names, (size_t)ncap * sizeof(wchar_t));
    if (!n) return false;
    fs->names = n;
    wchar_t *f = (wchar_t *)realloc(fs->folded, (size_t)ncap * sizeof(wchar_t));
    if (!f) return false;
    fs->folded = f;
    fs->names_cap = ncap;
    return true;
}

static bool grow_names(FileStore *fs, uint32_t need)
{
    if (need <= fs->names_cap) return true;
    return set_names_cap(fs, grown_cap(fs->names_cap, need, 8192));
}

uint32_t fs_add(FileStore *fs, uint32_t parent, const wchar_t *name, int len, uint16_t flags)
{
    if (!name || len <= 0 || len > 0xFFFF) return FS_NONE;
    if (parent != FS_NONE && parent >= fs->count) return FS_NONE;
    if (fs->count >= FS_NONE - 1) return FS_NONE;
    if ((uint64_t)fs->names_len + (uint64_t)len > UINT32_MAX) return FS_NONE;
    if (!grow_recs(fs) || !grow_names(fs, fs->names_len + (uint32_t)len)) return FS_NONE;
    if ((fs->map_used + 1) * 2 > fs->map_cap && !map_rebuild(fs, fs->map_used + 1)) return FS_NONE;

    uint32_t id = fs->count;
    FileRec *r = &fs->recs[id];
    r->parent = parent;
    r->name_off = fs->names_len;
    r->name_len = (uint16_t)len;
    r->flags = (uint16_t)(flags & ~FILE_REC_DELETED);
    r->ext_hash = ext_hash_of(name, len, r->flags);
    memcpy(fs->names + fs->names_len, name, (size_t)len * sizeof(wchar_t));
    fold_chars(fs->folded + fs->names_len, name, len);
    fs->names_len += (uint32_t)len;
    fs->count++;
    fs->live++;
    map_insert_raw(fs->map, fs->map_cap, rec_hash(fs, id), id);
    fs->map_used++;
    return id;
}

void fs_trim(FileStore *fs)
{
    if (fs->count && fs->cap > fs->count) {
        FileRec *r = (FileRec *)realloc(fs->recs, (size_t)fs->count * sizeof(FileRec));
        if (r) { fs->recs = r; fs->cap = fs->count; }
    }
    if (fs->names_len && fs->names_cap > fs->names_len) {
        wchar_t *n = (wchar_t *)realloc(fs->names, (size_t)fs->names_len * sizeof(wchar_t));
        if (n) fs->names = n;
        wchar_t *f = (wchar_t *)realloc(fs->folded, (size_t)fs->names_len * sizeof(wchar_t));
        if (f) fs->folded = f;
        if (n || f) fs->names_cap = fs->names_len;   /* never more than the smaller pool holds */
    }
}

void fs_mark_deleted(FileStore *fs, uint32_t rec)
{
    if (rec >= fs->count) return;
    FileRec *r = &fs->recs[rec];
    if (r->flags & FILE_REC_DELETED) return;

    uint32_t i = rec_hash(fs, rec) & (fs->map_cap - 1);
    while (fs->map[i] != 0) {
        if (fs->map[i] == rec + 1) { fs->map[i] = MAP_TOMB; break; }
        i = (i + 1) & (fs->map_cap - 1);
    }
    r->flags |= FILE_REC_DELETED;
    fs->live--;
}

void fs_mark_subtree_deleted(FileStore *fs, uint32_t rec)
{
    if (rec >= fs->count) return;
    fs_mark_deleted(fs, rec);
    for (uint32_t i = rec + 1; i < fs->count; i++) {
        uint32_t p = fs->recs[i].parent;
        if (p != FS_NONE && p >= rec && (fs->recs[p].flags & FILE_REC_DELETED))
            fs_mark_deleted(fs, i);
    }
}

bool fs_rename(FileStore *fs, uint32_t rec, uint32_t new_parent, const wchar_t *name, int len)
{
    if (rec >= fs->count || (fs->recs[rec].flags & FILE_REC_DELETED)) return false;
    if (!name || len <= 0 || len > 0xFFFF) return false;
    if (new_parent == FS_NONE || new_parent >= rec) return false;   /* keeps parent < child */
    if ((uint64_t)fs->names_len + (uint64_t)len > UINT32_MAX) return false;
    if (!grow_names(fs, fs->names_len + (uint32_t)len)) return false;
    if ((fs->map_used + 1) * 2 > fs->map_cap && !map_rebuild(fs, fs->map_used + 1)) return false;

    FileRec *r = &fs->recs[rec];
    uint32_t i = rec_hash(fs, rec) & (fs->map_cap - 1);
    while (fs->map[i] != 0) {
        if (fs->map[i] == rec + 1) { fs->map[i] = MAP_TOMB; break; }
        i = (i + 1) & (fs->map_cap - 1);
    }
    r->parent = new_parent;
    r->name_off = fs->names_len;   /* the old name stays in the pool until a re-enumeration */
    r->name_len = (uint16_t)len;
    r->ext_hash = ext_hash_of(name, len, r->flags);
    memcpy(fs->names + fs->names_len, name, (size_t)len * sizeof(wchar_t));
    fold_chars(fs->folded + fs->names_len, name, len);
    fs->names_len += (uint32_t)len;
    map_insert_raw(fs->map, fs->map_cap, rec_hash(fs, rec), rec);
    fs->map_used++;
    return true;
}

int fs_full_path(const FileStore *fs, uint32_t rec, wchar_t *out, int cap)
{
    if (rec >= fs->count || cap <= 0) return -1;

    int total = 0;
    int steps = 0;
    for (uint32_t r = rec; r != FS_NONE; r = fs->recs[r].parent) {
        if (++steps > MAX_PATH_DEPTH) return -1;
        const FileRec *fr = &fs->recs[r];
        total += fr->name_len;
        if (fr->parent != FS_NONE) {
            const FileRec *p = &fs->recs[fr->parent];
            if (fs->names[p->name_off + p->name_len - 1] != L'\\') total++;
        }
    }
    if (total + 1 > cap) return -1;

    int pos = total;
    out[pos] = L'\0';
    for (uint32_t r = rec; r != FS_NONE; r = fs->recs[r].parent) {
        const FileRec *fr = &fs->recs[r];
        pos -= fr->name_len;
        memcpy(out + pos, fs->names + fr->name_off, (size_t)fr->name_len * sizeof(wchar_t));
        if (fr->parent != FS_NONE) {
            const FileRec *p = &fs->recs[fr->parent];
            if (fs->names[p->name_off + p->name_len - 1] != L'\\') out[--pos] = L'\\';
        }
    }
    return total;
}

uint32_t fs_find_child(const FileStore *fs, uint32_t parent, const wchar_t *name, int len)
{
    if (!fs->map || len <= 0 || len > 0xFFFF) return FS_NONE;
    uint32_t i = hash_unfolded(parent, name, len) & (fs->map_cap - 1);
    while (fs->map[i] != 0) {
        uint32_t v = fs->map[i];
        if (v != MAP_TOMB) {
            uint32_t rec = v - 1;
            const FileRec *r = &fs->recs[rec];
            if (r->parent == parent && r->name_len == len) {
                const wchar_t *f = fs->folded + r->name_off;
                int k = 0;
                while (k < len && f[k] == fold_char(name[k])) k++;
                if (k == len) return rec;
            }
        }
        i = (i + 1) & (fs->map_cap - 1);
    }
    return FS_NONE;
}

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
    uint32_t chars = 0;
    for (uint32_t i = 0; i < fs->count; i++)
        if (!(fs->recs[i].flags & FILE_REC_DELETED)) chars += fs->recs[i].name_len;
    set_recs_cap(&nf, fs->live);
    set_names_cap(&nf, chars);

    for (uint32_t i = 0; i < fs->count; i++) {
        const FileRec *r = &fs->recs[i];
        remap[i] = FS_NONE;
        if (r->flags & FILE_REC_DELETED) continue;
        uint32_t np = FS_NONE;
        if (r->parent != FS_NONE) {
            np = remap[r->parent];
            if (np == FS_NONE) continue;   /* orphan of a dropped parent */
        }
        uint32_t id = fs_add(&nf, np, fs->names + r->name_off, r->name_len, r->flags);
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
    if (src->count == 0) return FS_NONE;
    uint32_t base = dst->count;
    uint32_t name_base = dst->names_len;
    if ((uint64_t)base + src->count >= FS_NONE - 1) return FS_NONE;
    if ((uint64_t)name_base + src->names_len > UINT32_MAX) return FS_NONE;

    /* Reserve everything up front so a failure leaves dst untouched. */
    if (!set_recs_cap(dst, base + src->count)) return FS_NONE;
    if (!set_names_cap(dst, name_base + src->names_len)) return FS_NONE;
    if (!map_rebuild(dst, dst->map_used + src->live + 1)) return FS_NONE;

    memcpy(dst->names + name_base, src->names, (size_t)src->names_len * sizeof(wchar_t));
    memcpy(dst->folded + name_base, src->folded, (size_t)src->names_len * sizeof(wchar_t));
    for (uint32_t i = 0; i < src->count; i++) {
        FileRec r = src->recs[i];
        r.parent = (r.parent == FS_NONE) ? new_root_parent : r.parent + base;
        r.name_off += name_base;
        dst->recs[base + i] = r;
    }
    dst->count += src->count;
    dst->names_len += src->names_len;
    dst->live += src->live;
    for (uint32_t i = base; i < dst->count; i++) {
        if (dst->recs[i].flags & FILE_REC_DELETED) continue;
        map_insert_raw(dst->map, dst->map_cap, rec_hash(dst, i), i);
        dst->map_used++;
    }
    return base;
}

bool fs_init_from_raw(FileStore *fs, const FileRec *recs, uint32_t count,
                      const wchar_t *names, uint32_t names_len)
{
    fs_init(fs);
    for (uint32_t i = 0; i < count; i++) {
        const FileRec *r = &recs[i];
        if (r->parent != FS_NONE && r->parent >= i) return false;
        if (r->name_len == 0 || (uint64_t)r->name_off + r->name_len > names_len) return false;
    }
    if (count) {
        fs->recs = (FileRec *)malloc((size_t)count * sizeof(FileRec));
        if (!fs->recs) return false;
        memcpy(fs->recs, recs, (size_t)count * sizeof(FileRec));
        fs->cap = count;
    }
    if (names_len) {
        fs->names = (wchar_t *)malloc((size_t)names_len * sizeof(wchar_t));
        fs->folded = (wchar_t *)malloc((size_t)names_len * sizeof(wchar_t));
        if (!fs->names || !fs->folded) { fs_free(fs); return false; }
        memcpy(fs->names, names, (size_t)names_len * sizeof(wchar_t));
        fold_chars(fs->folded, names, (int)names_len);
        fs->names_cap = names_len;
        fs->names_len = names_len;
    }
    fs->count = count;
    fs->live = count;
    for (uint32_t i = 0; i < count; i++)
        if (fs->recs[i].flags & FILE_REC_DELETED) fs->live--;
    if (!map_rebuild(fs, fs->live + 1)) { fs_free(fs); return false; }
    return true;
}
