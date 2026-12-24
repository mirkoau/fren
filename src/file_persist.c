#include "file_persist.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Image: header, roots, records, lookup table, names, each padded to 8 bytes, then a
 * checksum. The records and the table are used in place. */
#define MAGIC 0x464E5246u   /* "FRNF" little-endian */
#define VERSION 2u
#define MAX_FILE_BYTES (3ull << 30)
#define WRITE_BUF (256 * 1024)   /* a multiple of 8, so the checksum sees whole words */

typedef struct Header {
    uint32_t magic, version;
    uint64_t seq;
    uint32_t roots, count;
    uint32_t names_len, map_cap;
} Header;

typedef struct RootHead {        /* followed by the path, padded to 8 bytes */
    uint32_t path_len, volume_serial;
    uint64_t last_crawl;
    uint32_t root_rec, zero;
} RootHead;

static size_t pad8(size_t n) { return (n + 7) & ~(size_t)7; }

#define HASH_START 0xCBF29CE484222325ull

static uint64_t hash_words(uint64_t h, const uint8_t *p, size_t n)
{
    for (size_t i = 0; i + 8 <= n; i += 8) {
        uint64_t w;
        memcpy(&w, p + i, 8);
        h = (h ^ w) * 0x9E3779B97F4A7C15ull;
        h ^= h >> 32;
    }
    return h;
}

uint64_t file_persist_checksum(const uint8_t *data, size_t len)
{
    return hash_words(HASH_START, data, len);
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

void file_persist_slot_path(const wchar_t *path, int slot, wchar_t *out, int cap)
{
    _snwprintf(out, (size_t)cap, L"%ls.%d", path, slot);
    out[cap - 1] = L'\0';
}

/* ---------- writing ---------- */

typedef struct Writer {
    HANDLE   f;
    uint8_t *buf;
    size_t   n;
    uint64_t hash;
    bool     ok;
} Writer;

static void flush(Writer *w)
{
    DWORD done = 0;
    if (!w->ok || !w->n) return;
    w->hash = hash_words(w->hash, w->buf, w->n);
    if (!WriteFile(w->f, w->buf, (DWORD)w->n, &done, NULL) || done != w->n) w->ok = false;
    w->n = 0;
}

static void put(Writer *w, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    while (len) {
        size_t take = WRITE_BUF - w->n;
        if (take > len) take = len;
        memcpy(w->buf + w->n, p, take);
        w->n += take;
        p += take;
        len -= take;
        if (w->n == WRITE_BUF) flush(w);
    }
}

static void put_pad(Writer *w)
{
    static const uint8_t zeros[8] = { 0 };
    put(w, zeros, pad8(w->n) - w->n);
}

/* Everything but the opening of the file. remap[old id] = id in the image, FS_NONE = gone. */
static bool write_image(Writer *w, const FileStore *fs, const FileRootMeta *roots, int n_roots, uint64_t seq,
                        uint32_t *remap)
{
    Header h = { MAGIC, VERSION, seq, 0, 0, 0, 0 };
    uint64_t bytes = 0;
    for (uint32_t i = 0; i < fs->count; i++) {
        const FileRec *r = fs_rec(fs, i);
        bool gone = fs_deleted(fs, i) || (r->parent != FS_NONE && remap[r->parent] == FS_NONE);
        remap[i] = gone ? FS_NONE : h.count++;
        if (!gone) bytes += r->name_len;
    }
    if (bytes > UINT32_MAX) return false;
    h.names_len = (uint32_t)bytes;
    h.map_cap = fs_map_size(h.count);
    for (int i = 0; i < n_roots; i++)
        if (roots[i].root_rec < fs->count && remap[roots[i].root_rec] != FS_NONE) h.roots++;

    uint32_t *map = (uint32_t *)calloc(h.map_cap, sizeof(uint32_t));
    if (!map) return false;

    put(w, &h, sizeof(h));
    for (int i = 0; i < n_roots; i++) {
        const FileRootMeta *r = &roots[i];
        if (r->root_rec >= fs->count || remap[r->root_rec] == FS_NONE) continue;
        RootHead rh = { (uint32_t)wcslen(r->path), r->volume_serial, r->last_crawl, remap[r->root_rec], 0 };
        put(w, &rh, sizeof(rh));
        put(w, r->path, rh.path_len * sizeof(wchar_t));
        put_pad(w);
    }
    uint32_t off = 0;
    for (uint32_t i = 0; i < fs->count; i++) {
        if (remap[i] == FS_NONE) continue;
        FileRec r = *fs_rec(fs, i);
        r.parent = r.parent == FS_NONE ? FS_NONE : remap[r.parent];
        r.name_off = off;
        off += r.name_len;
        put(w, &r, sizeof(r));
        fs_map_insert(map, h.map_cap, r.parent, fs_name_bytes(fs, i), r.name_len, remap[i]);
    }
    put(w, map, (size_t)h.map_cap * sizeof(uint32_t));
    free(map);
    for (uint32_t i = 0; i < fs->count; i++)
        if (remap[i] != FS_NONE) put(w, fs_name_bytes(fs, i), fs_rec(fs, i)->name_len);
    put_pad(w);
    flush(w);
    uint64_t sum = w->hash;
    put(w, &sum, sizeof(sum));
    flush(w);
    return w->ok && FlushFileBuffers(w->f);
}

/* ---------- opening ---------- */

typedef struct Image {
    uint8_t *p;
    size_t   len;
    bool     mapped;
} Image;

static void image_close(Image *im)
{
    if (im->mapped) UnmapViewOfFile(im->p);
    else free(im->p);
    memset(im, 0, sizeof(*im));
}

/* Mapped from a local disk. From anywhere else it is read into memory: a mapped file on a
 * network drive that goes away would crash whoever touches it. */
static bool image_open(const wchar_t *file, Image *im)
{
    memset(im, 0, sizeof(*im));
    HANDLE f = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz;
    if (GetFileSizeEx(f, &sz) && sz.QuadPart >= (LONGLONG)sizeof(Header) + 8 &&
        (uint64_t)sz.QuadPart <= MAX_FILE_BYTES) {
        wchar_t vol[MAX_PATH];
        im->len = (size_t)sz.QuadPart;
        if (GetVolumePathNameW(file, vol, MAX_PATH) && GetDriveTypeW(vol) == DRIVE_FIXED) {
            HANDLE m = CreateFileMappingW(f, NULL, PAGE_READONLY, 0, 0, NULL);
            if (m) {
                im->p = (uint8_t *)MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0);
                im->mapped = im->p != NULL;
                CloseHandle(m);
            }
        }
        if (!im->p) {
            DWORD got = 0;
            im->p = (uint8_t *)malloc(im->len);
            if (im->p && (!ReadFile(f, im->p, (DWORD)im->len, &got, NULL) || got != im->len)) image_close(im);
        }
    }
    CloseHandle(f);   /* a view keeps the file open, and unwritable, by itself */
    return im->p != NULL;
}

/* Finds the parts of an image; everything they claim is checked against len. */
static bool parse(const uint8_t *buf, size_t len, Header *h, FileStore *fs, FileRootMeta *roots, int max_roots)
{
    if (len < sizeof(Header) + 8 || len % 8) return false;
    size_t end = len - 8, pos = sizeof(Header);
    memcpy(h, buf, sizeof(*h));
    if (h->magic != MAGIC || h->version != VERSION) return false;
    if (h->roots > FILE_PERSIST_MAX_ROOTS || (int)h->roots > max_roots) return false;
    if (h->map_cap != fs_map_size(h->count)) return false;

    for (uint32_t i = 0; i < h->roots; i++) {
        RootHead rh;
        if (end - pos < sizeof(rh)) return false;
        memcpy(&rh, buf + pos, sizeof(rh));
        pos += sizeof(rh);
        if (rh.path_len == 0 || rh.path_len >= FILE_ROOT_PATH_MAX) return false;
        size_t bytes = rh.path_len * sizeof(wchar_t);
        if (end - pos < pad8(bytes)) return false;
        memset(&roots[i], 0, sizeof(roots[i]));
        memcpy(roots[i].path, buf + pos, bytes);
        pos += pad8(bytes);
        roots[i].volume_serial = rh.volume_serial;
        roots[i].last_crawl = rh.last_crawl;
        roots[i].root_rec = rh.root_rec;
    }

    size_t recs = (size_t)h->count * sizeof(FileRec), map = (size_t)h->map_cap * sizeof(uint32_t);
    if (end - pos != recs + map + pad8(h->names_len)) return false;
    fs->base = (const FileRec *)(buf + pos);
    fs->base_map = (const uint32_t *)(buf + pos + recs);
    fs->base_map_cap = h->map_cap;
    fs->base_names = buf + pos + recs + map;
    fs->base_count = fs->count = fs->live = h->count;
    fs->base_dead = (uint8_t *)calloc((size_t)h->count / 8 + 1, 1);
    return fs->base_dead != NULL;
}

bool file_persist_load_buffer(const uint8_t *buf, size_t len, FileStore *fs, FileRootMeta *roots,
                              int max_roots, int *n_roots, uint64_t *seq, FileSerialFn serial_fn)
{
    Header h;
    uint64_t stored;
    int nr = 0;

    fs_init(fs);
    if (n_roots) *n_roots = 0;
    if (!serial_fn) serial_fn = file_persist_volume_serial;
    if (len < sizeof(Header) + 8 || len % 8) return false;
    memcpy(&stored, buf + len - 8, 8);
    if (file_persist_checksum(buf, len - 8) != stored) return false;
    if (!parse(buf, len, &h, fs, roots, max_roots)) goto fail;

    for (uint32_t i = 0; i < h.count; i++) {
        const FileRec *r = &fs->base[i];
        if (r->parent != FS_NONE && r->parent >= i) goto fail;
        if (r->name_len == 0 || r->name_len > FS_NAME_BYTES || (r->flags & FILE_REC_DELETED) ||
            (uint64_t)r->name_off + r->name_len > h.names_len) goto fail;
    }
    for (uint32_t i = 0; i < h.roots; i++)
        if (roots[i].root_rec >= h.count || fs->base[roots[i].root_rec].parent != FS_NONE) goto fail;

    for (uint32_t i = 0; i < h.roots; i++) {
        uint32_t cur = serial_fn(roots[i].path);
        if (cur == 0 || cur != roots[i].volume_serial) fs_mark_subtree_deleted(fs, roots[i].root_rec);
        else roots[nr++] = roots[i];
    }
    if (n_roots) *n_roots = nr;
    if (seq) *seq = h.seq;
    return true;

fail:
    fs_free(fs);
    fs_init(fs);
    return false;
}

static bool read_seq(const wchar_t *file, uint64_t *seq)
{
    Header h;
    DWORD got = 0;
    HANDLE f = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return false;
    bool ok = ReadFile(f, &h, sizeof(h), &got, NULL) && got == sizeof(h) && h.magic == MAGIC && h.version == VERSION;
    CloseHandle(f);
    *seq = h.seq;
    return ok;
}

bool file_persist_load(const wchar_t *path, FileStore *fs, FileRootMeta *roots, int max_roots,
                       int *n_roots, FileImage *img, FileSerialFn serial_fn)
{
    wchar_t file[2][MAX_PATH + 8];
    uint64_t seq[2] = { 0 };
    bool have[2];

    fs_init(fs);
    if (n_roots) *n_roots = 0;
    *img = (FileImage){ -1, 0 };
    for (int s = 0; s < 2; s++) {
        file_persist_slot_path(path, s, file[s], MAX_PATH + 8);
        have[s] = read_seq(file[s], &seq[s]);
    }
    int first = have[1] && (!have[0] || seq[1] > seq[0]);
    for (int k = 0; k < 2; k++) {
        int s = k ? !first : first;
        Image im;
        if (!have[s] || !image_open(file[s], &im)) continue;
        if (file_persist_load_buffer(im.p, im.len, fs, roots, max_roots, n_roots, &img->seq, serial_fn)) {
            fs->base_mem = im.p;
            fs->base_mapped = im.mapped;
            img->slot = s;
            return true;
        }
        image_close(&im);
    }
    return false;
}

bool file_persist_rewrite(const wchar_t *path, const FileStore *fs, FileRootMeta *roots, int *n_roots,
                          FileImage *img, FileStore *out)
{
    int slot = img->slot == 0 ? 1 : 0;
    wchar_t file[MAX_PATH + 8];
    Writer w = { INVALID_HANDLE_VALUE, NULL, 0, HASH_START, true };
    Image im = { 0 };
    Header h;
    FileRootMeta *nroots = NULL;
    uint32_t *remap = (uint32_t *)malloc((size_t)(fs->count ? fs->count : 1) * sizeof(uint32_t));
    bool ok = false;

    fs_init(out);
    if (!remap || *n_roots < 0 || *n_roots > FILE_PERSIST_MAX_ROOTS || wcslen(path) >= MAX_PATH) goto done;
    file_persist_slot_path(path, slot, file, MAX_PATH + 8);
    w.buf = (uint8_t *)malloc(WRITE_BUF);
    nroots = (FileRootMeta *)malloc(FILE_PERSIST_MAX_ROOTS * sizeof(FileRootMeta));
    if (!w.buf || !nroots) goto done;
    w.f = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (w.f == INVALID_HANDLE_VALUE) goto done;
    bool written = write_image(&w, fs, roots, *n_roots, img->seq + 1, remap);
    CloseHandle(w.f);

    /* Just written, so not read back to verify: that would bring all of it into memory. */
    if (written && image_open(file, &im) && parse(im.p, im.len, &h, out, nroots, FILE_PERSIST_MAX_ROOTS)) {
        out->base_mem = im.p;
        out->base_mapped = im.mapped;
        out->generation = fs->generation + 1;
        memcpy(roots, nroots, h.roots * sizeof(FileRootMeta));
        *n_roots = (int)h.roots;
        *img = (FileImage){ slot, img->seq + 1 };
        ok = true;
    } else {
        free(out->base_dead);
        image_close(&im);
        fs_init(out);
        DeleteFileW(file);
    }

done:
    free(nroots);
    free(w.buf);
    free(remap);
    return ok;
}

void file_persist_drop_others(const wchar_t *path, const FileImage *img)
{
    wchar_t file[MAX_PATH + 8];
    if (img->slot < 0) return;
    file_persist_slot_path(path, !img->slot, file, MAX_PATH + 8);
    DeleteFileW(file);
    DeleteFileW(path);
}
