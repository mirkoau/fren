#include "usn_index.h"
#include "fold.h"
#include <stdlib.h>
#include <string.h>

#define FM_TOMB    UINT32_MAX
#define FM_MIN_CAP 1024
#define MAX_CHAIN  2048   /* deepest parent chain followed while ordering an enumeration */

static uint32_t frn_hash(uint64_t k)
{
    k ^= k >> 33; k *= 0xff51afd7ed558ccdULL;
    k ^= k >> 33; k *= 0xc4ceb9fe1a85ec53ULL;
    k ^= k >> 33;
    return (uint32_t)k;
}

void usn_index_init(UsnIndex *ix)
{
    memset(ix, 0, sizeof(*ix));
    fs_init(&ix->fs);
    ix->root_rec = FS_NONE;
}

static void free_scratch(UsnIndex *ix)
{
    free(ix->pend);
    free(ix->pend_names);
    ix->pend = NULL; ix->pend_names = NULL;
    ix->pend_n = ix->pend_cap = ix->pn_len = ix->pn_cap = 0;
}

void usn_index_free(UsnIndex *ix)
{
    fs_free(&ix->fs);
    free(ix->frns);
    free(ix->fm);
    free_scratch(ix);
    memset(ix, 0, sizeof(*ix));
    ix->root_rec = FS_NONE;
}

void usn_index_move(UsnIndex *dst, UsnIndex *src)
{
    usn_index_free(dst);
    *dst = *src;
    memset(src, 0, sizeof(*src));
    src->root_rec = FS_NONE;
}

static bool fm_rebuild(UsnIndex *ix, uint32_t want)
{
    uint32_t cap = FM_MIN_CAP;
    while (cap < want * 2) cap <<= 1;
    uint32_t *fm = (uint32_t *)calloc(cap, sizeof(uint32_t));
    if (!fm) return false;
    uint32_t used = 0;
    for (uint32_t i = 0; i < ix->fs.count; i++) {
        if (ix->fs.recs[i].flags & FILE_REC_DELETED) continue;
        uint32_t s = frn_hash(ix->frns[i]) & (cap - 1);
        while (fm[s] != 0) s = (s + 1) & (cap - 1);
        fm[s] = i + 1;
        used++;
    }
    free(ix->fm);
    ix->fm = fm;
    ix->fm_cap = cap;
    ix->fm_used = used;
    return true;
}

/* Slot holding `frn` (live or stale), or UINT32_MAX. */
static uint32_t fm_slot(const UsnIndex *ix, uint64_t frn)
{
    if (!ix->fm) return UINT32_MAX;
    uint32_t s = frn_hash(frn) & (ix->fm_cap - 1);
    while (ix->fm[s] != 0) {
        uint32_t v = ix->fm[s];
        if (v != FM_TOMB && v - 1 < ix->fs.count && ix->frns[v - 1] == frn) return s;
        s = (s + 1) & (ix->fm_cap - 1);
    }
    return UINT32_MAX;
}

uint32_t usn_index_find(const UsnIndex *ix, uint64_t frn)
{
    uint32_t s = fm_slot(ix, frn);
    if (s == UINT32_MAX) return FS_NONE;
    uint32_t rec = ix->fm[s] - 1;
    return (ix->fs.recs[rec].flags & FILE_REC_DELETED) ? FS_NONE : rec;
}

static bool fm_set(UsnIndex *ix, uint64_t frn, uint32_t rec)
{
    uint32_t s = fm_slot(ix, frn);
    if (s != UINT32_MAX) { ix->fm[s] = rec + 1; return true; }
    if ((ix->fm_used + 1) * 2 > ix->fm_cap && !fm_rebuild(ix, ix->fm_used + 1)) return false;
    s = frn_hash(frn) & (ix->fm_cap - 1);
    while (ix->fm[s] != 0 && ix->fm[s] != FM_TOMB) s = (s + 1) & (ix->fm_cap - 1);
    if (ix->fm[s] == 0) ix->fm_used++;
    ix->fm[s] = rec + 1;
    return true;
}

static void fm_remove(UsnIndex *ix, uint64_t frn)
{
    uint32_t s = fm_slot(ix, frn);
    if (s != UINT32_MAX) ix->fm[s] = FM_TOMB;
}

static uint16_t flags_from_attrs(uint32_t a)
{
    uint16_t f = 0;
    if (a & USNP_ATTR_DIRECTORY) f |= FILE_REC_DIR;
    if (a & USNP_ATTR_HIDDEN)    f |= FILE_REC_HIDDEN;
    if (a & USNP_ATTR_SYSTEM)    f |= FILE_REC_SYSTEM;
    return f;
}

/* fs_add + the parallel FRN array + the FRN map. */
static uint32_t add_rec(UsnIndex *ix, uint32_t parent, uint64_t frn,
                        const wchar_t *name, int len, uint16_t flags)
{
    uint32_t id = fs_add(&ix->fs, parent, name, len, flags);
    if (id == FS_NONE) return FS_NONE;
    if (id >= ix->frns_cap) {
        uint32_t ncap = ix->frns_cap ? ix->frns_cap * 2 : 4096;
        while (ncap <= id) ncap *= 2;
        uint64_t *n = (uint64_t *)realloc(ix->frns, (size_t)ncap * sizeof(uint64_t));
        if (!n) { fs_mark_deleted(&ix->fs, id); return FS_NONE; }
        ix->frns = n;
        ix->frns_cap = ncap;
    }
    ix->frns[id] = frn;
    if (!fm_set(ix, frn, id)) { fs_mark_deleted(&ix->fs, id); return FS_NONE; }
    return id;
}

bool usn_index_begin(UsnIndex *ix, const wchar_t *root_name, uint64_t root_frn)
{
    usn_index_free(ix);
    fs_init(&ix->fs);
    ix->root_rec = add_rec(ix, FS_NONE, root_frn, root_name, (int)wcslen(root_name), FILE_REC_DIR);
    return ix->root_rec != FS_NONE;
}

bool usn_index_enum_add(UsnIndex *ix, const UsnRec *r)
{
    if (r->name_len <= 0) return false;
    /* The MFT lists the root directory itself ("."); the root record already stands for it. */
    if (ix->root_rec != FS_NONE && r->frn == ix->frns[ix->root_rec]) return true;
    if (ix->pend_n >= ix->pend_cap) {
        uint32_t nc = ix->pend_cap ? ix->pend_cap * 2 : 65536;
        UsnPending *p = (UsnPending *)realloc(ix->pend, (size_t)nc * sizeof(UsnPending));
        if (!p) return false;
        ix->pend = p;
        ix->pend_cap = nc;
    }
    if (ix->pn_len + (uint32_t)r->name_len > ix->pn_cap) {
        uint32_t nc = ix->pn_cap ? ix->pn_cap * 2 : 1u << 20;
        while (nc < ix->pn_len + (uint32_t)r->name_len) nc *= 2;
        wchar_t *p = (wchar_t *)realloc(ix->pend_names, (size_t)nc * sizeof(wchar_t));
        if (!p) return false;
        ix->pend_names = p;
        ix->pn_cap = nc;
    }
    memcpy(ix->pend_names + ix->pn_len, r->name, (size_t)r->name_len * sizeof(wchar_t));
    ix->pend[ix->pend_n++] = (UsnPending){ r->frn, r->parent_frn, r->attrs,
                                           ix->pn_len, (uint16_t)r->name_len };
    ix->pn_len += (uint32_t)r->name_len;
    return true;
}

bool usn_index_enum_finish(UsnIndex *ix)
{
    uint32_t n = ix->pend_n;
    bool ok = false;
    uint32_t *rec_of = NULL, *tab = NULL, *stack = NULL;
    uint32_t cap = 64;
    while (cap < n * 2) cap <<= 1;

    if (ix->root_rec == FS_NONE) goto done;
    rec_of = (uint32_t *)malloc((size_t)(n ? n : 1) * sizeof(uint32_t));
    tab = (uint32_t *)calloc(cap, sizeof(uint32_t));       /* frn -> pend index + 1 */
    stack = (uint32_t *)malloc(MAX_CHAIN * sizeof(uint32_t));
    if (!rec_of || !tab || !stack) goto done;
    for (uint32_t i = 0; i < n; i++) {
        rec_of[i] = FS_NONE;
        uint32_t s = frn_hash(ix->pend[i].frn) & (cap - 1);
        while (tab[s] != 0 && ix->pend[tab[s] - 1].frn != ix->pend[i].frn) s = (s + 1) & (cap - 1);
        tab[s] = i + 1;   /* a duplicate FRN keeps the later record */
    }

    for (uint32_t i = 0; i < n; i++) {
        if (rec_of[i] != FS_NONE) continue;
        int depth = 0;
        uint32_t cur = i, parent_rec = ix->root_rec;
        for (;;) {
            stack[depth++] = cur;
            uint64_t pf = ix->pend[cur].parent;
            uint32_t s = frn_hash(pf) & (cap - 1);
            uint32_t pidx = UINT32_MAX;
            while (tab[s] != 0) {
                if (ix->pend[tab[s] - 1].frn == pf) { pidx = tab[s] - 1; break; }
                s = (s + 1) & (cap - 1);
            }
            if (pidx == UINT32_MAX || pidx == cur) break;           /* root / unknown / self */
            if (rec_of[pidx] != FS_NONE) { parent_rec = rec_of[pidx]; break; }
            if (depth >= MAX_CHAIN) break;                          /* cycle or absurd depth */
            cur = pidx;
        }
        for (int k = depth - 1; k >= 0; k--) {
            uint32_t node = stack[k];
            if (rec_of[node] == FS_NONE) {
                const UsnPending *p = &ix->pend[node];
                uint32_t id = add_rec(ix, parent_rec, p->frn, ix->pend_names + p->name_off,
                                      p->name_len, flags_from_attrs(p->attrs));
                if (id == FS_NONE) goto done;
                rec_of[node] = id;
            }
            parent_rec = rec_of[node];
        }
    }
    fs_trim(&ix->fs);
    ok = true;
done:
    free(rec_of); free(tab); free(stack);
    free_scratch(ix);
    return ok;
}

static bool same_name(const FileStore *fs, uint32_t rec, const wchar_t *name, int len)
{
    const FileRec *r = &fs->recs[rec];
    if (r->name_len != len) return false;
    const wchar_t *f = fs->folded + r->name_off;
    for (int i = 0; i < len; i++)
        if (f[i] != fold_char(name[i])) return false;
    return true;
}

UsnApplyResult usn_index_apply(UsnIndex *ix, const UsnRec *r)
{
    if (r->reason & USNP_REASON_FILE_DELETE) {
        uint32_t rec = usn_index_find(ix, r->frn);
        if (rec == FS_NONE || rec == ix->root_rec) return USN_APPLY_IGNORED;
        if (ix->fs.recs[rec].flags & FILE_REC_DIR) fs_mark_subtree_deleted(&ix->fs, rec);
        else fs_mark_deleted(&ix->fs, rec);
        fm_remove(ix, r->frn);
        return USN_APPLY_REMOVED;
    }
    if (!(r->reason & (USNP_REASON_FILE_CREATE | USNP_REASON_RENAME_NEW)))
        return USN_APPLY_IGNORED;

    uint32_t parent = usn_index_find(ix, r->parent_frn);
    if (parent == FS_NONE) { ix->needs_reenum = true; return USN_APPLY_REENUM; }

    uint32_t rec = usn_index_find(ix, r->frn);
    if (rec == FS_NONE) {
        uint32_t id = add_rec(ix, parent, r->frn, r->name, r->name_len, flags_from_attrs(r->attrs));
        if (id == FS_NONE) { ix->needs_reenum = true; return USN_APPLY_REENUM; }
        return USN_APPLY_ADDED;
    }
    if (ix->fs.recs[rec].parent == parent && same_name(&ix->fs, rec, r->name, r->name_len))
        return USN_APPLY_IGNORED;   /* replayed (events overlap the enumeration) */

    if (fs_rename(&ix->fs, rec, parent, r->name, r->name_len)) return USN_APPLY_RENAMED;

    /* Moved under a record that sits later in the store. A plain file can simply be
     * re-added; a directory can't change parent without breaking parent < child. */
    if (!(ix->fs.recs[rec].flags & FILE_REC_DIR)) {
        fs_mark_deleted(&ix->fs, rec);
        fm_remove(ix, r->frn);
        uint32_t id = add_rec(ix, parent, r->frn, r->name, r->name_len, flags_from_attrs(r->attrs));
        if (id != FS_NONE) return USN_APPLY_RENAMED;
    }
    ix->needs_reenum = true;
    return USN_APPLY_REENUM;
}

bool usn_index_compact(UsnIndex *ix)
{
    if (!fs_needs_compact(&ix->fs)) return false;
    uint32_t count = ix->fs.count, gen = ix->fs.generation;
    uint8_t *keep = (uint8_t *)calloc(count ? count : 1, 1);
    uint64_t *nf = (uint64_t *)malloc((size_t)(count ? count : 1) * sizeof(uint64_t));
    if (!keep || !nf) { free(keep); free(nf); return false; }

    /* mirror fs_compact's rule: live records whose parent survived */
    uint32_t kept = 0;
    for (uint32_t i = 0; i < count; i++) {
        const FileRec *r = &ix->fs.recs[i];
        if (r->flags & FILE_REC_DELETED) continue;
        if (r->parent != FS_NONE && !keep[r->parent]) continue;
        keep[i] = 1;
        nf[kept++] = ix->frns[i];
    }
    fs_compact(&ix->fs);
    if (ix->fs.generation == gen) { free(keep); free(nf); return false; }   /* OOM: untouched */
    if (ix->fs.count != kept) {
        free(keep); free(nf);
        ix->needs_reenum = true;
        return true;
    }
    free(ix->frns);
    ix->frns = nf;
    ix->frns_cap = kept;
    ix->root_rec = 0;
    free(keep);
    if (!fm_rebuild(ix, ix->fs.live + 1)) ix->needs_reenum = true;
    return true;
}
