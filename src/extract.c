#include "extract.h"
#include <string.h>
#include "zip_read.h"

/* Space-separated, lowercase. */
static const struct { DocFormat f; const wchar_t *exts; } FORMATS[] = {
    { DOC_TEXT,      L" txt rst log tex srt " },
    { DOC_MARKDOWN,  L" md markdown " },
    { DOC_DELIMITED, L" csv tsv " },
    { DOC_CODE,      L" c h cc cpp cxx hpp cs java kt go rs py pyw rb php pl lua r swift dart js jsx mjs"
                     L" cjs ts tsx vue svelte css scss less sql sh bash ps1 psm1 bat cmd cmake gradle"
                     L" json jsonc yaml yml toml ini cfg conf xml xaml props csproj vcxproj " },
    { DOC_HTML,      L" html htm xhtml " },
    { DOC_WORD,      L" docx docm " },
    { DOC_EXCEL,     L" xlsx xlsm " },
    { DOC_PPT,       L" pptx pptm " },
    { DOC_EPUB,      L" epub " },
    { DOC_PDF,       L" pdf " },
};

#define EXT_MAX 8

DocFormat doc_format_for_path(const wchar_t *path)
{
    const wchar_t *slash = wcsrchr(path, L'\\');
    const wchar_t *name = slash ? slash + 1 : path;
    const wchar_t *dot = wcsrchr(name, L'.');
    if (!dot || dot == name || !wcsncmp(name, L"~$", 2)) return DOC_NONE;
    size_t n = wcslen(dot + 1);
    if (n == 0 || n > EXT_MAX) return DOC_NONE;

    if (dot - name > 4 && !_wcsnicmp(dot - 4, L".min", 4) &&
        (!_wcsicmp(dot, L".js") || !_wcsicmp(dot, L".css"))) return DOC_NONE;

    wchar_t key[EXT_MAX + 3] = L" ";
    for (size_t i = 0; i < n; i++) {
        wchar_t c = dot[1 + i];
        if (c == L' ') return DOC_NONE;
        key[1 + i] = c >= L'A' && c <= L'Z' ? (wchar_t)(c + 32) : c;
    }
    key[1 + n] = L' ';
    key[2 + n] = L'\0';
    for (size_t i = 0; i < sizeof FORMATS / sizeof FORMATS[0]; i++)
        if (wcsstr(FORMATS[i].exts, key)) return FORMATS[i].f;
    return DOC_NONE;
}

int doc_format_version(DocFormat f)
{
    static const int VERSION[DOC_FORMAT_COUNT] = {
        [DOC_TEXT] = 1, [DOC_MARKDOWN] = 1, [DOC_CODE] = 1, [DOC_HTML] = 1, [DOC_DELIMITED] = 1,
        [DOC_WORD] = 1, [DOC_EXCEL] = 1, [DOC_PPT] = 1, [DOC_EPUB] = 1, [DOC_PDF] = 1,
    };
    return (unsigned)f < DOC_FORMAT_COUNT ? VERSION[f] : 0;
}

uint64_t doc_format_max_bytes(DocFormat f)
{
    switch (f) {
    case DOC_WORD: case DOC_EXCEL: case DOC_PPT: case DOC_EPUB: case DOC_PDF:
        return 50u << 20;
    case DOC_TEXT: case DOC_MARKDOWN: case DOC_CODE: case DOC_HTML: case DOC_DELIMITED:
        return 5u << 20;
    default:
        return 0;
    }
}

static bool has_visible_text(const DocText *t)
{
    for (size_t i = 0; i < t->len; i++)
        if (t->text[i] != ' ' && t->text[i] != '\n' && t->text[i] != '\t') return true;
    return false;
}

ExtractStatus extract_finish(ExtractStatus st, const DocText *t)
{
    if (t->oom) return EX_FAILED;
    if (st != EX_OK) return st;
    if (!has_visible_text(t)) return EX_EMPTY;
    return t->truncated ? EX_TRUNCATED : EX_OK;
}

/* Office and EPUB files. A part over the size limits is left out: what was read before it
 * still counts, as truncated. */
static ExtractStatus extract_zipped(DocFormat f, const uint8_t *data, size_t len, DocText *out)
{
    static const uint8_t OLE[] = { 0xD0, 0xCF, 0x11, 0xE0 };   /* how Office stores an encrypted file */
    if (f != DOC_EPUB && len >= sizeof OLE && !memcmp(data, OLE, sizeof OLE)) return EX_PROTECTED;
    ZipReader *z = zip_open(data, len);
    if (!z) return EX_FAILED;
    ExtractStatus st = f == DOC_WORD  ? extract_docx(z, out)
                     : f == DOC_EXCEL ? extract_xlsx(z, out)
                     : f == DOC_PPT   ? extract_pptx(z, out)
                                      : extract_epub(z, out);
    if (st == EX_OK && zip_over_budget(z)) {
        if (!has_visible_text(out)) st = EX_FAILED;
        else out->truncated = true;
    }
    zip_close(z);
    return st;
}

ExtractStatus extract_document(DocFormat f, const uint8_t *data, size_t len, DocText *out)
{
    ExtractStatus st;
    switch (f) {
    case DOC_TEXT: case DOC_MARKDOWN: case DOC_CODE: case DOC_DELIMITED:
        st = extract_plain(f, data, len, out);
        break;
    case DOC_HTML:
        st = extract_html(data, len, out);
        break;
    case DOC_WORD: case DOC_EXCEL: case DOC_PPT: case DOC_EPUB:
        st = extract_zipped(f, data, len, out);
        break;
    default:
        st = EX_FAILED;
    }
    return extract_finish(st, out);
}
