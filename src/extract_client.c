#include "extract_client.h"
#include <objbase.h>
#include <sddl.h>
#include <stdio.h>
#include <stdlib.h>
#include "extract_proto.h"

#define WORKER_MEMORY   (512u << 20)
#define FILES_PER_WORKER 200
#define IDLE_MS         30000
#define MAX_CRASHES     3
#define PAUSE_MS        (10 * 60 * 1000)

struct ExtractClient {
    HANDLE    process, job, pipe;   /* NULL while no worker runs */
    HANDLE    io_event;
    int       files, crashes;
    ULONGLONG last_used, paused_until;
};

typedef enum { IO_DONE, IO_BROKEN, IO_TIMEOUT, IO_CANCELLED } IoResult;

ExtractClient *extract_client_create(void)
{
    ExtractClient *c = (ExtractClient *)calloc(1, sizeof(*c));
    if (!c) return NULL;
    c->io_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!c->io_event) { free(c); return NULL; }
    return c;
}

static void close_handle(HANDLE *h)
{
    if (*h) CloseHandle(*h);
    *h = NULL;
}

static void stop_worker(ExtractClient *c)
{
    if (c->process) {
        TerminateProcess(c->process, 1);
        WaitForSingleObject(c->process, 2000);   /* until then it still has the user's file open */
    }
    close_handle(&c->pipe);
    close_handle(&c->process);
    close_handle(&c->job);
    c->files = 0;
}

void extract_client_destroy(ExtractClient *c)
{
    if (!c) return;
    stop_worker(c);
    CloseHandle(c->io_event);
    free(c);
}

/* fren's own token without privileges, at low integrity. */
static HANDLE worker_token(void)
{
    HANDLE own = NULL, low = NULL;
    TOKEN_MANDATORY_LABEL label = { .Label.Attributes = SE_GROUP_INTEGRITY };
    bool ok = OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY |
                                                    TOKEN_ADJUST_DEFAULT, &own) &&
              CreateRestrictedToken(own, DISABLE_MAX_PRIVILEGE, 0, NULL, 0, NULL, 0, NULL, &low) &&
              ConvertStringSidToSidW(L"S-1-16-4096", &label.Label.Sid) &&
              SetTokenInformation(low, TokenIntegrityLevel, &label, sizeof label + GetLengthSid(label.Label.Sid));
    if (label.Label.Sid) LocalFree(label.Label.Sid);
    close_handle(&own);
    if (!ok) close_handle(&low);
    return low;
}

static HANDLE worker_job(void)
{
    HANDLE job = CreateJobObjectW(NULL, NULL);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim = {
        .BasicLimitInformation = {
            .LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS |
                          JOB_OBJECT_LIMIT_PROCESS_MEMORY | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION,
            .ActiveProcessLimit = 1,
        },
        .ProcessMemoryLimit = WORKER_MEMORY,
    };
    if (job && !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &lim, sizeof lim)) close_handle(&job);
    return job;
}

/* A connected pair: our end is overlapped, so a stuck worker can be timed out; the worker's
 * is plain and inheritable. */
static bool worker_pipe(HANDLE *ours, HANDLE *theirs)
{
    GUID id;
    wchar_t name[80];
    SECURITY_ATTRIBUTES inherit = { sizeof inherit, NULL, TRUE };
    if (FAILED(CoCreateGuid(&id))) return false;
    swprintf(name, ARRAYSIZE(name), L"\\\\.\\pipe\\fren-extract-%08lx%04x%04x%016llx", id.Data1, id.Data2, id.Data3,
             *(const unsigned long long *)(const void *)id.Data4);
    HANDLE h = CreateNamedPipeW(name, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                PIPE_TYPE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, 1, 1 << 16, 1 << 16, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    HANDLE t = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0, &inherit, OPEN_EXISTING, 0, NULL);
    if (t == INVALID_HANDLE_VALUE) { CloseHandle(h); return false; }
    *ours = h;
    *theirs = t;
    return true;
}

static bool start_worker(ExtractClient *c)
{
    HANDLE theirs = NULL, token = worker_token();
    PROCESS_INFORMATION pi = {0};
    union { LPPROC_THREAD_ATTRIBUTE_LIST list; void *mem; } attr = {0};
    bool attr_ready = false, ok = false;
    wchar_t exe[MAX_PATH], cwd[MAX_PATH], cmd[MAX_PATH + 64];
    SIZE_T size = 0;

    c->job = worker_job();
    DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH);
    if (!token || !c->job || n == 0 || n >= MAX_PATH || !GetSystemDirectoryW(cwd, MAX_PATH) ||
        !worker_pipe(&c->pipe, &theirs)) goto cleanup;

    InitializeProcThreadAttributeList(NULL, 1, 0, &size);
    attr.mem = malloc(size);
    if (!attr.mem || !InitializeProcThreadAttributeList(attr.list, 1, 0, &size)) goto cleanup;
    attr_ready = true;
    if (!UpdateProcThreadAttribute(attr.list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &theirs, sizeof theirs, NULL, NULL))
        goto cleanup;

    STARTUPINFOEXW si = { .StartupInfo.cb = sizeof si, .lpAttributeList = attr.list };
    swprintf(cmd, ARRAYSIZE(cmd), L"\"%s\" --extract-worker %llu", exe, (unsigned long long)(uintptr_t)theirs);
    if (!CreateProcessAsUserW(token, exe, cmd, NULL, NULL, TRUE,
                              CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS,
                              NULL, cwd, &si.StartupInfo, &pi)) goto cleanup;
    c->process = pi.hProcess;
    /* It must be in the job before it runs anything. */
    ok = AssignProcessToJobObject(c->job, pi.hProcess) && ResumeThread(pi.hThread) != (DWORD)-1;

cleanup:
    if (pi.hThread) CloseHandle(pi.hThread);
    if (attr_ready) DeleteProcThreadAttributeList(attr.list);
    free(attr.mem);
    close_handle(&theirs);   /* so the pipe breaks when the worker dies */
    close_handle(&token);
    if (!ok) stop_worker(c);
    return ok;
}

static IoResult transfer(ExtractClient *c, void *buf, size_t n, bool write, ULONGLONG deadline, HANDLE cancel)
{
    uint8_t *p = (uint8_t *)buf;
    while (n > 0) {
        OVERLAPPED ov = { .hEvent = c->io_event };
        DWORD part = n > (1u << 20) ? 1u << 20 : (DWORD)n, done = 0;
        BOOL ok = write ? WriteFile(c->pipe, p, part, NULL, &ov) : ReadFile(c->pipe, p, part, NULL, &ov);
        if (!ok && GetLastError() != ERROR_IO_PENDING) return IO_BROKEN;
        HANDLE wait[2] = { c->io_event, cancel };
        ULONGLONG now = GetTickCount64();
        DWORD w = WaitForMultipleObjects(cancel ? 2 : 1, wait, FALSE, now < deadline ? (DWORD)(deadline - now) : 0);
        if (w != WAIT_OBJECT_0) {
            CancelIoEx(c->pipe, &ov);
            GetOverlappedResult(c->pipe, &ov, &done, TRUE);   /* `ov` and `buf` are in use until then */
            return w == WAIT_OBJECT_0 + 1 ? IO_CANCELLED : IO_TIMEOUT;
        }
        if (!GetOverlappedResult(c->pipe, &ov, &done, FALSE) || !done) return IO_BROKEN;
        p += done;
        n -= done;
    }
    return IO_DONE;
}

static void count_crash(ExtractClient *c)
{
    if (++c->crashes < MAX_CRASHES) return;
    c->crashes = 0;
    c->paused_until = GetTickCount64() + PAUSE_MS;
}

ExtractStatus extract_client_run(ExtractClient *c, DocFormat f, HANDLE file, uint64_t size,
                                 DWORD timeout_ms, HANDLE cancel, DocText *out)
{
    if (size > EP_MAX_FILE) return EX_FAILED;
    if (extract_client_paused(c)) return EX_NOT_RUN;
    if (c->files >= FILES_PER_WORKER) stop_worker(c);
    if (!c->process && !start_worker(c)) { count_crash(c); return EX_NOT_RUN; }
    ULONGLONG deadline = GetTickCount64() + timeout_ms;
    c->files++;

    HANDLE remote = NULL;
    if (!DuplicateHandle(GetCurrentProcess(), file, c->process, &remote, FILE_GENERIC_READ, FALSE, 0)) {
        bool died = WaitForSingleObject(c->process, 0) == WAIT_OBJECT_0;
        stop_worker(c);
        if (died) count_crash(c);
        return EX_NOT_RUN;
    }

    EpRequest req = { (uint32_t)f, size, (uint64_t)(uintptr_t)remote };
    uint8_t q[EP_REQUEST_BYTES], h[EP_REPLY_BYTES], *body = NULL;
    EpReply rep = {0};
    ep_request_encode(&req, q);
    IoResult io = transfer(c, q, sizeof q, true, deadline, cancel);
    if (io == IO_DONE) io = transfer(c, h, sizeof h, false, deadline, cancel);
    if (io == IO_DONE && !ep_reply_decode(h, &rep)) io = IO_BROKEN;
    if (io == IO_DONE && ep_body_bytes(&rep) > 0) {
        size_t n = ep_body_bytes(&rep);
        body = (uint8_t *)malloc(n);
        if (!body) { stop_worker(c); return EX_NOT_RUN; }
        io = transfer(c, body, n, false, deadline, cancel);
        if (io == IO_DONE && !ep_body_decode(&rep, body, n, out)) io = IO_BROKEN;
        free(body);
    }
    c->last_used = GetTickCount64();
    if (io == IO_DONE) { c->crashes = 0; return rep.status; }

    stop_worker(c);
    if (io == IO_CANCELLED) return EX_NOT_RUN;
    if (io == IO_TIMEOUT) return EX_TIMEOUT;
    count_crash(c);
    return EX_FAILED;
}

void extract_client_idle(ExtractClient *c)
{
    if (c->process && GetTickCount64() - c->last_used >= IDLE_MS) stop_worker(c);
}

bool extract_client_paused(const ExtractClient *c)
{
    return GetTickCount64() < c->paused_until;
}
