#define COBJMACROS
#include "extract.h"
#include <windows.h>
#include <filter.h>
#include <filterr.h>
#include <propsys.h>
#include <shlwapi.h>

/* Windows' own PDF filter (Windows.Data.Pdf.dll), created by its class id so a third-party
 * filter registered for .pdf is never loaded. */
#define PDF_CLSID_TEXT L"{6C337B26-3E38-4F98-813B-FBA18BAB64F5}"
static const CLSID PDF_CLSID = { 0x6C337B26, 0x3E38, 0x4F98, { 0x81, 0x3B, 0xFB, 0xA1, 0x8B, 0xAB, 0x64, 0xF5 } };
static const IID FILTER_IID = { 0x89BCB740, 0x6119, 0x101A, { 0xBC, 0xB7, 0x00, 0xDD, 0x01, 0x06, 0x55, 0xAF } };
static const IID INIT_STREAM_IID = { 0xB824B49D, 0x22AC, 0x4161, { 0xAC, 0x8A, 0x99, 0x16, 0xE8, 0xFA, 0x3F, 0x7F } };

bool extract_pdf_available(void)
{
    return RegGetValueW(HKEY_CLASSES_ROOT, L"CLSID\\" PDF_CLSID_TEXT L"\\InprocServer32", NULL,
                        RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, NULL, NULL, NULL) == ERROR_SUCCESS;
}

static bool needs_password(HRESULT hr)
{
    return hr == FILTER_E_PASSWORD || hr == HRESULT_FROM_WIN32(ERROR_WRONG_PASSWORD) ||
           hr == HRESULT_FROM_WIN32(ERROR_INVALID_PASSWORD);
}

static void append_chunk(IFilter *filter, DocText *out)
{
    wchar_t w[2048];
    char u[3 * ARRAYSIZE(w)];
    ULONG kept = 0;   /* 1: a high surrogate waits at w[0] for its other half */
    for (HRESULT hr = S_OK; hr != FILTER_S_LAST_TEXT && !out->truncated && !out->oom; ) {
        ULONG n = ARRAYSIZE(w) - 1 - kept;
        hr = IFilter_GetText(filter, &n, w + kept);
        if (FAILED(hr)) break;
        n += kept;
        kept = n > 0 && IS_HIGH_SURROGATE(w[n - 1]) && hr != FILTER_S_LAST_TEXT;
        int bytes = n > kept ? WideCharToMultiByte(CP_UTF8, 0, w, (int)(n - kept), u, sizeof u, NULL, NULL) : 0;
        doc_text_append(out, u, (size_t)bytes);
        if (kept) w[0] = w[n - 1];
    }
}

ExtractStatus extract_pdf(const uint8_t *data, size_t len, DocText *out)
{
    IFilter *filter = NULL;
    IInitializeWithStream *init = NULL;
    IStream *stream = NULL;
    ExtractStatus st = EX_FAILED;
    ULONG flags = 0;

    HRESULT hr = CoCreateInstance(&PDF_CLSID, NULL, CLSCTX_INPROC_SERVER, &FILTER_IID, (void **)&filter);
    if (FAILED(hr)) goto cleanup;
    hr = IFilter_QueryInterface(filter, &INIT_STREAM_IID, (void **)&init);
    if (FAILED(hr)) goto cleanup;
    stream = SHCreateMemStream(data, (UINT)len);
    if (!stream) goto cleanup;
    hr = IInitializeWithStream_Initialize(init, stream, STGM_READ);
    if (SUCCEEDED(hr))
        hr = IFilter_Init(filter, IFILTER_INIT_CANON_PARAGRAPHS | IFILTER_INIT_HARD_LINE_BREAKS |
                                  IFILTER_INIT_CANON_HYPHENS | IFILTER_INIT_CANON_SPACES, 0, NULL, &flags);

    /* One text chunk per page. */
    uint32_t page = 0;
    while (SUCCEEDED(hr) && !out->truncated && !out->oom) {
        STAT_CHUNK chunk;
        hr = IFilter_GetChunk(filter, &chunk);
        if (hr == FILTER_E_EMBEDDING_UNAVAILABLE || hr == FILTER_E_LINK_UNAVAILABLE) { hr = S_OK; continue; }
        if (FAILED(hr) || !(chunk.flags & CHUNK_TEXT)) continue;
        doc_text_mark(out, MARK_PAGE, ++page);
        append_chunk(filter, out);
        doc_text_append(out, "\n", 1);
    }
    /* Pages read before an error still count. */
    if (SUCCEEDED(hr) || hr == FILTER_E_END_OF_CHUNKS || page > 0) st = EX_OK;
    else if (needs_password(hr)) st = EX_PROTECTED;

cleanup:
    if (stream) IStream_Release(stream);
    if (init) IInitializeWithStream_Release(init);
    if (filter) IFilter_Release(filter);
    return extract_finish(st, out);
}
