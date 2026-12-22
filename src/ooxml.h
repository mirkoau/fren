#ifndef FREN_OOXML_H
#define FREN_OOXML_H

#include "zip_read.h"

/* Relationships of an Office part: r:id -> part name. */
typedef struct { char id[64]; char type[24]; char target[256]; } OoxmlRel;   /* type = last path segment */
typedef struct { OoxmlRel *items; int count; } OoxmlRels;

/* Relationships of `part` ("ppt/slides/slide1.xml"); targets become full entry names.
 * Empty when the part has none. */
void ooxml_rels_load(ZipReader *z, const char *part, OoxmlRels *out);
void ooxml_rels_free(OoxmlRels *r);
const char *ooxml_rel_by_id(const OoxmlRels *r, const char *id);
const char *ooxml_rel_by_type(const OoxmlRels *r, const char *type);

/* Resolves `ref` against the folder of `base`. A leading '/' means the archive root.
 * False when it leaves the root or doesn't fit. */
bool zip_resolve(const char *base, const char *ref, char *out, size_t cap);

#endif
