#include "ooxml.h"
#include <stdlib.h>
#include <string.h>
#include "markup.h"

#define MAX_RELS 20000

bool zip_resolve(const char *base, const char *ref, char *out, size_t cap)
{
    size_t n = 0;
    if (*ref == '/') {
        ref++;
    } else {
        const char *slash = strrchr(base, '/');
        n = slash ? (size_t)(slash - base) : 0;
        if (n >= cap) return false;
        memcpy(out, base, n);
    }
    while (*ref) {
        size_t seg = strcspn(ref, "/");
        if (seg == 2 && !memcmp(ref, "..", 2)) {
            if (n == 0) return false;
            while (n > 0 && out[n - 1] != '/') n--;
            if (n > 0) n--;
        } else if (seg > 0 && !(seg == 1 && *ref == '.')) {
            if (n + seg + 2 > cap) return false;
            if (n) out[n++] = '/';
            memcpy(out + n, ref, seg);
            n += seg;
        }
        ref += seg;
        if (*ref == '/') ref++;
    }
    out[n] = '\0';
    return n > 0;
}

void ooxml_rels_load(ZipReader *z, const char *part, OoxmlRels *out)
{
    memset(out, 0, sizeof(*out));
    const char *slash = strrchr(part, '/');
    size_t dir = slash ? (size_t)(slash - part) + 1 : 0;
    char name[320];
    if (strlen(part) + 12 > sizeof name) return;
    memcpy(name, part, dir);
    name[dir] = '\0';
    strcat(name, "_rels/");
    strcat(name, part + dir);
    strcat(name, ".rels");

    size_t len = 0;
    char *xml = zip_read_entry(z, name, &len);
    if (!xml) return;
    int cap = 0;
    Markup m;
    markup_init(&m, xml, len, false);
    for (MarkupEvent e; (e = markup_next(&m)) != MK_END && out->count < MAX_RELS; ) {
        if (e != MK_OPEN || !markup_is(&m, "Relationship")) continue;
        OoxmlRel r;
        char type[256], target[256];
        if (!markup_attr(&m, "Id", r.id, sizeof r.id) || !markup_attr(&m, "Target", target, sizeof target) ||
            !zip_resolve(part, target, r.target, sizeof r.target)) continue;
        r.type[0] = '\0';
        if (markup_attr(&m, "Type", type, sizeof type)) {
            const char *t = strrchr(type, '/');
            t = t ? t + 1 : type;
            if (strlen(t) < sizeof r.type) strcpy(r.type, t);
        }
        if (out->count == cap) {
            cap = cap ? cap * 2 : 16;
            OoxmlRel *p = (OoxmlRel *)realloc(out->items, (size_t)cap * sizeof(OoxmlRel));
            if (!p) break;
            out->items = p;
        }
        out->items[out->count++] = r;
    }
    free(xml);
}

void ooxml_rels_free(OoxmlRels *r)
{
    free(r->items);
    memset(r, 0, sizeof(*r));
}

const char *ooxml_rel_by_id(const OoxmlRels *r, const char *id)
{
    for (int i = 0; i < r->count; i++) if (!strcmp(r->items[i].id, id)) return r->items[i].target;
    return NULL;
}

const char *ooxml_rel_by_type(const OoxmlRels *r, const char *type)
{
    for (int i = 0; i < r->count; i++) if (!strcmp(r->items[i].type, type)) return r->items[i].target;
    return NULL;
}
