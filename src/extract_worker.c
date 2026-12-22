#include "extract_worker.h"
#include <windows.h>
#include <objbase.h>
#include <stdio.h>
#include <stdlib.h>
#include "extract_proto.h"

#define SWITCH L"--extract-worker "

bool extract_worker_is_cmdline(const wchar_t *args)
{
    return args && !wcsncmp(args, SWITCH, wcslen(SWITCH));
}

static bool pipe_io(HANDLE pipe, void *buf, size_t n, bool write)
{
    uint8_t *p = (uint8_t *)buf;
    while (n > 0) {
        DWORD part = n > (1u << 20) ? 1u << 20 : (DWORD)n, done = 0;
        if (!(write ? WriteFile(pipe, p, part, &done, NULL) : ReadFile(pipe, p, part, &done, NULL)) || !done) return false;
        p += done;
        n -= done;
    }
    return true;
}

/* The whole file, at most `size` bytes (it may have shrunk since). */
static uint8_t *read_input(HANDLE file, size_t size, size_t *len)
{
    LARGE_INTEGER zero = {0};
    uint8_t *data = (uint8_t *)malloc(size + 1);
    *len = 0;
    if (!data || !SetFilePointerEx(file, zero, NULL, FILE_BEGIN)) { free(data); return NULL; }
    while (*len < size) {
        DWORD got = 0;
        if (!ReadFile(file, data + *len, (DWORD)(size - *len), &got, NULL)) { free(data); return NULL; }
        if (!got) break;
        *len += got;
    }
    return data;
}

#ifdef FREN_TESTS
static ExtractStatus report_limits(HANDLE file, const char *path, DocText *out)
{
    char line[200];
    wchar_t w[MAX_PATH] = L"", cmd[] = L"cmd.exe /c exit";
    BYTE label[64];
    DWORD n = 0;
    HANDLE token = NULL;
    OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token);
    GetTokenInformation(token, TokenIntegrityLevel, label, sizeof label, &n);
    MultiByteToWideChar(CP_UTF8, 0, path, -1, w, MAX_PATH);
    HANDLE h = CreateFileW(w, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_FLAG_DELETE_ON_CLOSE, NULL);
    bool wrote = WriteFile(file, "x", 1, &n, NULL);
    STARTUPINFOW si = { .cb = sizeof si };
    PROCESS_INFORMATION pi;
    bool spawned = CreateProcessW(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
    sprintf_s(line, sizeof line, "integrity %lx, create %s, input %s, spawn %s",
              *GetSidSubAuthority(((TOKEN_MANDATORY_LABEL *)label)->Label.Sid, 0),
              h == INVALID_HANDLE_VALUE ? "denied" : "allowed", wrote ? "allowed" : "denied",
              spawned ? "allowed" : "denied");
    doc_text_append(out, line, strlen(line));
    return EX_OK;
}
#endif

static ExtractStatus extract(const EpRequest *r, HANDLE file, DocText *out)
{
    size_t len = 0;
    uint8_t *data = read_input(file, (size_t)r->size, &len);
    if (!data) return EX_FAILED;
    data[len] = 0;
    ExtractStatus st;
#ifdef FREN_TESTS
    if (r->format == DOC_TEST_CRASH) *(volatile int *)NULL = 1;
    if (r->format == DOC_TEST_HANG) Sleep(INFINITE);
    if (r->format == DOC_TEST_ALLOC) { free(data); return VirtualAlloc(NULL, 600u << 20, MEM_COMMIT, PAGE_READWRITE) ? EX_OK : EX_FAILED; }
    if (r->format == DOC_TEST_LIMITS) { st = report_limits(file, (const char *)data, out); free(data); return st; }
#endif
    st = r->format == DOC_PDF ? extract_pdf(data, len, out)
                              : extract_document((DocFormat)r->format, data, len, out);
    free(data);
    return st;
}

int extract_worker_main(const wchar_t *args)
{
    HANDLE pipe = (HANDLE)(uintptr_t)_wcstoui64(args + wcslen(SWITCH), NULL, 10);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (FAILED(CoInitializeEx(NULL, COINIT_MULTITHREADED))) return 1;

    uint8_t in[EP_REQUEST_BYTES], head[EP_REPLY_BYTES];
    EpRequest req;
    while (pipe_io(pipe, in, sizeof in, false) && ep_request_decode(in, &req)) {
        HANDLE file = (HANDLE)(uintptr_t)req.handle;
        DocText t = {0};
        EpReply rep = { extract(&req, file, &t), 0, 0 };
        CloseHandle(file);

        uint8_t *marks = NULL;
        if (rep.status == EX_OK || rep.status == EX_TRUNCATED) {
            rep.text_len = (uint32_t)t.len;
            rep.mark_count = (uint32_t)t.mark_count;
            marks = (uint8_t *)malloc((size_t)t.mark_count * EP_MARK_BYTES + 1);
            if (!marks) return 1;
            ep_marks_encode(t.marks, t.mark_count, marks);
        }
        ep_reply_encode(&rep, head);
        bool ok = pipe_io(pipe, head, sizeof head, true) && pipe_io(pipe, t.text, rep.text_len, true) &&
                  pipe_io(pipe, marks, (size_t)rep.mark_count * EP_MARK_BYTES, true);
        free(marks);
        doc_text_free(&t);
        if (!ok) return 1;
    }
    return 0;
}
