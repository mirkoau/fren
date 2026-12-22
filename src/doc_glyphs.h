#ifndef FREN_DOC_GLYPHS_H
#define FREN_DOC_GLYPHS_H

#include "extract.h"

/* Outlines for gfx_path. The first is 20x20, to be stroked 1.2 wide; the second 14x14, filled. */
const char *doc_glyph(DocFormat f, const wchar_t *path);
extern const char DOC_GLYPH_TAG[];

#endif
