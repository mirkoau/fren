#ifndef FREN_EXTRACT_H
#define FREN_EXTRACT_H

#include <stdint.h>
#include <wchar.h>
#include "doc_text.h"

/* Document formats and their extractors: pure functions from bytes to DocText. */

typedef enum { DOC_NONE, DOC_TEXT, DOC_MARKDOWN, DOC_CODE, DOC_HTML, DOC_DELIMITED,
               DOC_WORD, DOC_EXCEL, DOC_PPT, DOC_EPUB, DOC_PDF, DOC_FORMAT_COUNT } DocFormat;

/* From the extension alone. DOC_NONE for anything not listed, minified code and Office
 * lock files. */
DocFormat doc_format_for_path(const wchar_t *path);
/* Bumped whenever that format's output changes, so its files are extracted again. */
int       doc_format_version(DocFormat f);
uint64_t  doc_format_max_bytes(DocFormat f);

/* `out` must be zeroed; the caller frees it whatever the result. PDF isn't handled here
 * (it needs COM, see extract_pdf.c) and gives EX_FAILED. */
ExtractStatus extract_document(DocFormat f, const uint8_t *data, size_t len, DocText *out);

/* Only in the extraction worker, with COM initialized: it runs Windows' PDF filter. */
ExtractStatus extract_pdf(const uint8_t *data, size_t len, DocText *out);
bool extract_pdf_available(void);
/* Turns an extractor's result into the final status: empty, truncated or failed. */
ExtractStatus extract_finish(ExtractStatus st, const DocText *t);

/* One per file format, called by extract_document. */
ExtractStatus extract_plain(DocFormat f, const uint8_t *data, size_t len, DocText *out);
ExtractStatus extract_html(const uint8_t *data, size_t len, DocText *out);
struct ZipReader;
ExtractStatus extract_docx(struct ZipReader *z, DocText *out);
ExtractStatus extract_xlsx(struct ZipReader *z, DocText *out);
ExtractStatus extract_pptx(struct ZipReader *z, DocText *out);
ExtractStatus extract_epub(struct ZipReader *z, DocText *out);

/* Bytes of unknown encoding -> UTF-8: byte-order mark, then strict UTF-8, then the system
 * code page. Heap (caller frees), or NULL for binary data. */
char *text_to_utf8(const uint8_t *data, size_t len, size_t *out_len);
/* HTML markup already in UTF-8; shared with EPUB. */
void html_to_text(const char *html, size_t len, DocText *out);

#endif
