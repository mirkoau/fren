#include "file_persist.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAGIC 0x464E5246u   /* "FRNF" little-endian */
#define VERSION 1u
#define MIN_FILE_BYTES 28            /* header, padding, checksum */
#define MAX_FILE_BYTES (3ull << 30)

typedef struct Writer {
    FILE    *f;
    uint32_t hash;
    uint64_t pos;
    bool     ok;
} Writer;

static uint32_t fnv_update(uint32_t h, const void *data, size_t n)
{
    const uint8_t *p = (const uint8_t *)data;
    for (size_t i = 0; i < n; i++) {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

static void wr(Writer *w, const void *data, size_t n)
{
    if (!w->ok || n == 0) return;
    if (fwrite(data, 1, n, w->f) != n) { w->ok = false; return; }
    w->hash = fnv_update(w->hash, data, n);
    w->pos += n;
}

static void wr_u32(Writer *w, uint32_t v) { wr(w, &v, 4); }
static void wr_u64(Writer *w, uint64_t v) { wr(w, &v, 8); }

static void wr_pad(Writer *w, int align)
{
    static const uint8_t zeros[8] = { 0 };
    size_t pad = (size_t)((align - (int)(w->pos % (uint64_t)align)) % align);
    wr(w, zeros, pad);
}

uint32_t file_persist_volume_serial(const wchar_t *root_path)
{
    wchar_t vol[MAX_PATH];
    if (!root_path || !root_path[0]) return 0;
    if (root_path[1] == L':') {
        vol[0] = root_path[0]; vol[1] = L':'; vol[2] = L'\\'; vol[3] = L'\0';
    } else {
        wcsncpy(vol, root_path, MAX_PATH - 2);
        vol[MAX_PATH - 2] = L'\0';
        size_t n = wcslen(vol);
        if (n == 0 || vol[n - 1] != L'\\') { vol[n] = L'\\'; vol[n + 1] = L'\0'; }
    }
    DWORD serial = 0;
    if (!GetVolumeInformationW(vol, NULL, 0, &serial, NULL, NULL, NULL, 0)) return 0;
    return serial;
}

/* drop[i] = deleted, or its parent is dropped. Parents always precede children. */
static void compute_drop(const FileRec *recs, uint32_t count, uint8_t *drop)
{
    for (uint32_t i = 0; i < count; i++) {
        bool d = (recs[i].flags & FILE_REC_DELETED) != 0;
        if (recs[i].parent != FS_NONE && drop[recs[i].parent]) d = true;
        if (d) drop[i] = 1;
    }
}

/* Builds the filtered/remapped record array. Returns NULL on OOM. */
static FileRec *filter_recs(const FileRec *recs, uint32_t count, const uint8_t *drop,
                            uint32_t *remap, uint32_t *kept_out)
{
    uint32_t kept = 0;
    for (uint32_t i = 0; i < count; i++)
        if (!drop[i]) kept++;
    FileRec *out = (FileRec *)malloc((size_t)(kept ? kept : 1) * sizeof(FileRec));
    if (!out) return NULL;
    uint32_t k = 0;
    for (uint32_t i = 0; i < count; i++) {
        remap[i] = FS_NONE;
        if (drop[i]) continue;
        out[k] = recs[i];
        if (out[k].parent != FS_NONE) out[k].parent = remap[out[k].parent];
        remap[i] = k++;
    }
    *kept_out = kept;
    return out;
}

bool file_persist_save(const wchar_t *path, const FileStore *fs, const FileRootMeta *roots,
                       int n_roots)
{
    bool ok = false;
    uint8_t *drop = NULL;
    uint32_t *remap = NULL;
    FileRec *filtered = NULL;
    const FileRec *out_recs = fs->recs;
    uint32_t out_count = fs->count;
    wchar_t tmp[MAX_PATH + 8];
    Writer w = { 0 };
    int kept_roots = 0;

    if (n_roots < 0 || n_roots > FILE_PERSIST_MAX_ROOTS) return false;
    if (wcslen(path) >= MAX_PATH) return false;
    swprintf(tmp, MAX_PATH + 8, L"%ls.tmp", path);

    drop = (uint8_t *)calloc(fs->count ? fs->count : 1, 1);
    remap = (uint32_t *)malloc((size_t)(fs->count ? fs->count : 1) * sizeof(uint32_t));
    if (!drop || !remap) goto cleanup;
    compute_drop(fs->recs, fs->count, drop);
    {
        bool any = false;
        for (uint32_t i = 0; i < fs->count; i++) if (drop[i]) { any = true; break; }
        if (any) {
            filtered = filter_recs(fs->recs, fs->count, drop, remap, &out_count);
            if (!filtered) goto cleanup;
            out_recs = filtered;
        } else {
            for (uint32_t i = 0; i < fs->count; i++) remap[i] = i;
        }
    }

    for (int i = 0; i < n_roots; i++) {
        if (wcslen(roots[i].path) >= FILE_ROOT_PATH_MAX) goto cleanup;
        if (roots[i].root_rec < fs->count && !drop[roots[i].root_rec]) kept_roots++;
    }

    w.f = _wfopen(tmp, L"wb");
    if (!w.f) goto cleanup;
    w.hash = 2166136261u;
    w.ok = true;

    wr_u32(&w, MAGIC);
    wr_u32(&w, VERSION);
    wr_u32(&w, (uint32_t)kept_roots);
    wr_u32(&w, out_count);
    wr_u32(&w, fs->names_len);
    for (int i = 0; i < n_roots; i++) {
        const FileRootMeta *r = &roots[i];
        if (r->root_rec >= fs->count || drop[r->root_rec]) continue;
        uint32_t plen = (uint32_t)wcslen(r->path);
        uint32_t padded = (plen + 1) & ~1u;   /* keep entries 4-byte multiples */
        wchar_t pbuf[FILE_ROOT_PATH_MAX + 2] = { 0 };
        memcpy(pbuf, r->path, plen * sizeof(wchar_t));
        wr_u32(&w, plen);
        wr(&w, pbuf, padded * sizeof(wchar_t));
        wr_u32(&w, r->volume_serial);
        wr_u32(&w, remap[r->root_rec]);
        wr_u64(&w, r->last_crawl);
    }
    wr_pad(&w, 8);
    wr(&w, out_recs, (size_t)out_count * sizeof(FileRec));
    wr(&w, fs->names, (size_t)fs->names_len * sizeof(wchar_t));
    uint32_t sum = w.hash;
    if (w.ok && fwrite(&sum, 4, 1, w.f) != 1) w.ok = false;
    if (fclose(w.f) != 0) w.ok = false;
    w.f = NULL;
    if (!w.ok) { DeleteFileW(tmp); goto cleanup; }
    ok = MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
    if (!ok) DeleteFileW(tmp);

cleanup:
    if (w.f) { fclose(w.f); DeleteFileW(tmp); }
    free(filtered);
    free(remap);
    free(drop);
    return ok;
}

typedef struct Cur {
    const uint8_t *p;
    size_t         pos, end;
    bool           bad;
} Cur;

static const void *cur_take(Cur *c, size_t n)
{
    if (c->bad || c->pos > c->end || n > c->end - c->pos) { c->bad = true; return NULL; }
    const void *r = c->p + c->pos;
    c->pos += n;
    return r;
}

static uint32_t cur_u32(Cur *c)
{
    const void *p = cur_take(c, 4);
    uint32_t v = 0;
    if (p) memcpy(&v, p, 4);
    return v;
}

static uint64_t cur_u64(Cur *c)
{
    const void *p = cur_take(c, 8);
    uint64_t v = 0;
    if (p) memcpy(&v, p, 8);
    return v;
}

static uint8_t *read_whole(const wchar_t *path, size_t *len_out)
{
    FILE *f = _wfopen(path, L"rb");
    if (!f) return NULL;
    uint8_t *buf = NULL;
    if (_fseeki64(f, 0, SEEK_END) != 0) goto fail;
    __int64 sz = _ftelli64(f);
    if (sz < MIN_FILE_BYTES || (unsigned __int64)sz > MAX_FILE_BYTES) goto fail;
    if (_fseeki64(f, 0, SEEK_SET) != 0) goto fail;
    buf = (uint8_t *)malloc((size_t)sz);
    if (!buf || fread(buf, 1, (size_t)sz, f) != (size_t)sz) { free(buf); buf = NULL; goto fail; }
    fclose(f);
    *len_out = (size_t)sz;
    return buf;
fail:
    fclose(f);
    return buf;
}

bool file_persist_load_buffer(const uint8_t *buf, size_t len, FileStore *fs, FileRootMeta *roots,
                              int max_roots, int *n_roots, FileSerialFn serial_fn)
{
    bool ok = false;
    FileRec *rec_copy = NULL;
    uint8_t *drop = NULL;
    uint32_t *remap = NULL;
    const FileRec *use_recs;
    uint32_t use_count;
    int nr = 0;

    fs_init(fs);
    if (n_roots) *n_roots = 0;
    if (!serial_fn) serial_fn = file_persist_volume_serial;

    if (len < MIN_FILE_BYTES) return false;
    uint32_t stored;
    memcpy(&stored, buf + len - 4, 4);
    if (fnv_update(2166136261u, buf, len - 4) != stored) goto cleanup;

    Cur c = { buf, 0, len - 4, false };
    if (cur_u32(&c) != MAGIC || cur_u32(&c) != VERSION) goto cleanup;
    uint32_t file_roots = cur_u32(&c);
    uint32_t count = cur_u32(&c);
    uint32_t names_len = cur_u32(&c);
    if (c.bad || file_roots > FILE_PERSIST_MAX_ROOTS || (int)file_roots > max_roots) goto cleanup;

    FileRootMeta *tmp_roots = (FileRootMeta *)calloc(file_roots ? file_roots : 1, sizeof(FileRootMeta));
    if (!tmp_roots) goto cleanup;
    for (uint32_t i = 0; i < file_roots && !c.bad; i++) {
        uint32_t plen = cur_u32(&c);
        if (plen == 0 || plen >= FILE_ROOT_PATH_MAX) { c.bad = true; break; }
        uint32_t padded = (plen + 1) & ~1u;
        const wchar_t *pp = (const wchar_t *)cur_take(&c, (size_t)padded * sizeof(wchar_t));
        if (!pp) break;
        memcpy(tmp_roots[i].path, pp, plen * sizeof(wchar_t));
        tmp_roots[i].volume_serial = cur_u32(&c);
        tmp_roots[i].root_rec = cur_u32(&c);
        tmp_roots[i].last_crawl = cur_u64(&c);
    }
    if (c.bad) { free(tmp_roots); goto cleanup; }
    c.pos = (c.pos + 7) & ~(size_t)7;

    size_t recs_bytes = (size_t)count * sizeof(FileRec);
    size_t names_bytes = (size_t)names_len * sizeof(wchar_t);
    const FileRec *recs = (const FileRec *)cur_take(&c, recs_bytes);
    const wchar_t *names = (const wchar_t *)cur_take(&c, names_bytes);
    if (c.bad || c.pos != c.end) { free(tmp_roots); goto cleanup; }
    if (!recs && count) { free(tmp_roots); goto cleanup; }

    for (uint32_t i = 0; i < file_roots; i++) {
        if (tmp_roots[i].root_rec >= count || recs[tmp_roots[i].root_rec].parent != FS_NONE) {
            free(tmp_roots);
            goto cleanup;
        }
    }

    drop = (uint8_t *)calloc(count ? count : 1, 1);
    remap = (uint32_t *)malloc((size_t)(count ? count : 1) * sizeof(uint32_t));
    if (!drop || !remap) { free(tmp_roots); goto cleanup; }

    /* Structural validation first so the forward pass below can trust parents. */
    for (uint32_t i = 0; i < count; i++) {
        if (recs[i].parent != FS_NONE && recs[i].parent >= i) { free(tmp_roots); goto cleanup; }
    }

    bool any_drop = false;
    for (uint32_t i = 0; i < file_roots; i++) {
        uint32_t cur = serial_fn(tmp_roots[i].path);
        if (cur == 0 || cur != tmp_roots[i].volume_serial) {
            drop[tmp_roots[i].root_rec] = 1;
            any_drop = true;
        }
    }
    use_recs = recs;
    use_count = count;
    if (any_drop) {
        compute_drop(recs, count, drop);
        rec_copy = filter_recs(recs, count, drop, remap, &use_count);
        if (!rec_copy) { free(tmp_roots); goto cleanup; }
        use_recs = rec_copy;
    } else {
        for (uint32_t i = 0; i < count; i++) remap[i] = i;
    }

    for (uint32_t i = 0; i < file_roots; i++) {
        if (drop[tmp_roots[i].root_rec]) continue;
        tmp_roots[i].root_rec = remap[tmp_roots[i].root_rec];
        roots[nr++] = tmp_roots[i];
    }
    free(tmp_roots);

    if (!fs_init_from_raw(fs, use_recs, use_count, names, names_len)) {
        nr = 0;
        goto cleanup;
    }
    ok = true;

cleanup:
    if (!ok) fs_init(fs);
    else if (fs->count) fs_trim(fs);
    if (n_roots) *n_roots = ok ? nr : 0;
    free(rec_copy);
    free(remap);
    free(drop);
    return ok;
}

bool file_persist_load(const wchar_t *path, FileStore *fs, FileRootMeta *roots, int max_roots,
                       int *n_roots, FileSerialFn serial_fn)
{
    size_t len = 0;
    fs_init(fs);
    if (n_roots) *n_roots = 0;
    uint8_t *buf = read_whole(path, &len);
    if (!buf) return false;
    bool ok = file_persist_load_buffer(buf, len, fs, roots, max_roots, n_roots, serial_fn);
    free(buf);
    return ok;
}
