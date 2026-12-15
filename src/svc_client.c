#include "svc_client.h"
#include <sddl.h>
#include <string.h>
#include <stdlib.h>

#define XACT_TIMEOUT_MS 2000
#define POLL_MS         15
#define STATUS_MAX_AGE  2000

/* ---- identity ----------------------------------------------------------- */

static bool user_sid_string(wchar_t *out, size_t cap)
{
    static wchar_t cached[SVC_SID_MAX];
    static volatile LONG have = 0;
    if (!have) {
        HANDLE tok = NULL;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return false;
        BYTE buf[SECURITY_MAX_SID_SIZE + 16];
        DWORD len = 0;
        bool ok = false;
        if (GetTokenInformation(tok, TokenUser, buf, sizeof(buf), &len)) {
            LPWSTR s = NULL;
            if (ConvertSidToStringSidW(((TOKEN_USER *)buf)->User.Sid, &s)) {
                if (wcslen(s) < SVC_SID_MAX) { wcscpy(cached, s); ok = true; }
                LocalFree(s);
            }
        }
        CloseHandle(tok);
        if (!ok) return false;
        InterlockedExchange(&have, 1);
    }
    if (wcslen(cached) + 1 > cap) return false;
    wcscpy(out, cached);
    return true;
}

static bool pipe_name(wchar_t *out, size_t cap)
{
    wchar_t sid[SVC_SID_MAX];
    return user_sid_string(sid, SVC_SID_MAX) && svc_pipe_name(sid, out, cap);
}

bool svc_client_pipe_exists(void)
{
    wchar_t name[256];
    if (!pipe_name(name, 256)) return false;
    if (WaitNamedPipeW(name, 1)) return true;
    DWORD e = GetLastError();
    return e == ERROR_SEM_TIMEOUT || e == ERROR_PIPE_BUSY;   /* exists, all instances busy */
}

/* ---- is the pipe's server the real service? ----------------------------------- */

/* The pipe name is predictable, so before sending anything (and so before the server can
 * impersonate us) prove the process serving it is the service the SCM runs:
 *   - the SCM says fren-indexer is RUNNING with exactly this process id,
 *   - it is registered as an own-process service under LocalSystem (SYSTEM), and
 *   - if the process image can be queried, it equals the registered binary path (which
 *     the installer places under %ProgramFiles%, writable only by administrators).
 * SCM facts are used instead of opening the process token because a standard user
 * normally cannot open a SYSTEM process's token; QueryServiceStatusEx needs only
 * SERVICE_QUERY_STATUS. Any doubt -> not genuine (fail closed). */
static bool server_is_genuine(HANDLE pipe)
{
    ULONG pid = 0;
    if (!GetNamedPipeServerProcessId(pipe, &pid) || pid == 0) return false;

    bool ok = false;
    wchar_t registered[MAX_PATH] = L"";
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!scm) return false;
    SC_HANDLE svc = OpenServiceW(scm, SVC_SERVICE_NAME, SERVICE_QUERY_STATUS | SERVICE_QUERY_CONFIG);
    if (svc) {
        SERVICE_STATUS_PROCESS sp;
        DWORD need = 0;
        BYTE buf[4096];
        if (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, (LPBYTE)&sp, sizeof(sp), &need) &&
            sp.dwCurrentState == SERVICE_RUNNING && sp.dwProcessId == pid &&
            QueryServiceConfigW(svc, (QUERY_SERVICE_CONFIGW *)buf, sizeof(buf), &need)) {
            const QUERY_SERVICE_CONFIGW *cfg = (const QUERY_SERVICE_CONFIGW *)buf;
            if (cfg->lpServiceStartName && _wcsicmp(cfg->lpServiceStartName, L"LocalSystem") == 0 &&
                cfg->dwServiceType == SERVICE_WIN32_OWN_PROCESS && cfg->lpBinaryPathName) {
                const wchar_t *p = cfg->lpBinaryPathName;
                size_t n = wcslen(p);
                if (n >= 2 && p[0] == L'"' && p[n - 1] == L'"') { p++; n -= 2; }
                if (n > 0 && n < MAX_PATH) {
                    memcpy(registered, p, n * sizeof(wchar_t));
                    registered[n] = L'\0';
                    ok = true;
                }
            }
        }
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
    if (!ok) return false;

    HANDLE ph = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (ph) {
        wchar_t image[MAX_PATH];
        DWORD len = MAX_PATH;
        ok = QueryFullProcessImageNameW(ph, 0, image, &len) && _wcsicmp(image, registered) == 0;
        CloseHandle(ph);
    }
    return ok;
}

/* ---- transport ------------------------------------------------------------ */

static HANDLE connect_pipe(void)
{
    wchar_t name[256];
    if (!pipe_name(name, 256)) return INVALID_HANDLE_VALUE;
    HANDLE h = INVALID_HANDLE_VALUE;
    for (int attempt = 0; attempt < 2 && h == INVALID_HANDLE_VALUE; attempt++) {
        /* No FILE_CREATE_PIPE_INSTANCE (the DACL doesn't grant it); impersonation level so
         * the service can check *our* access to each candidate path. */
        h = CreateFileW(name, FILE_READ_DATA | FILE_WRITE_DATA | FILE_WRITE_ATTRIBUTES, 0, NULL,
                        OPEN_EXISTING,
                        FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IMPERSONATION, NULL);
        if (h == INVALID_HANDLE_VALUE) {
            if (GetLastError() != ERROR_PIPE_BUSY || !WaitNamedPipeW(name, 200)) break;
        }
    }
    if (h == INVALID_HANDLE_VALUE) return h;
    if (!server_is_genuine(h)) { CloseHandle(h); return INVALID_HANDLE_VALUE; }
    DWORD mode = PIPE_READMODE_MESSAGE;
    if (!SetNamedPipeHandleState(h, &mode, NULL, NULL)) { CloseHandle(h); return INVALID_HANDLE_VALUE; }
    return h;
}

/* Waits for an overlapped op, polling `gen_ptr` so a superseded query is abandoned. */
static bool finish(HANDLE h, OVERLAPPED *ov, BOOL started, DWORD *bytes,
                   const volatile LONG *gen_ptr, LONG gen)
{
    if (!started) {
        if (GetLastError() != ERROR_IO_PENDING) return false;
        ULONGLONG deadline = GetTickCount64() + XACT_TIMEOUT_MS;
        for (;;) {
            if (WaitForSingleObject(ov->hEvent, POLL_MS) == WAIT_OBJECT_0) break;
            if ((gen_ptr && *gen_ptr != gen) || GetTickCount64() > deadline) {
                CancelIoEx(h, ov);
                GetOverlappedResult(h, ov, bytes, TRUE);
                return false;
            }
        }
    }
    return GetOverlappedResult(h, ov, bytes, FALSE) != 0;
}

/* One request/response exchange. Returns the reply size, or -1. */
static int transact(HANDLE h, const void *req, size_t n, void *resp, size_t cap,
                    const volatile LONG *gen_ptr, LONG gen)
{
    HANDLE ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!ev) return -1;
    int result = -1;
    OVERLAPPED ov = { 0 };
    DWORD io = 0;

    ov.hEvent = ev;
    if (finish(h, &ov, WriteFile(h, req, (DWORD)n, &io, &ov), &io, gen_ptr, gen) && io == n) {
        OVERLAPPED rov = { 0 };
        rov.hEvent = ev;
        ResetEvent(ev);
        io = 0;
        /* A reply larger than `cap` fails with ERROR_MORE_DATA and is treated as an error. */
        if (finish(h, &rov, ReadFile(h, resp, (DWORD)cap, &io, &rov), &io, gen_ptr, gen))
            result = (int)io;
    }
    CloseHandle(ev);
    return result;
}

int svc_client_query(const wchar_t *query, uint32_t ui_gen, SvcRow *rows, int max,
                     const volatile LONG *gen_ptr, LONG gen)
{
    if (max < 1) return -1;
    if (max > SVC_MAX_ROWS) max = SVC_MAX_ROWS;
    uint8_t req[SVC_REQ_MAX_MSG];
    size_t rn = svc_encode_query(ui_gen, (uint32_t)max, query, req, sizeof(req));
    if (rn == 0) return -1;

    uint8_t *resp = (uint8_t *)malloc(SVC_MAX_MSG);
    if (!resp) return -1;
    int result = -1;
    HANDLE h = connect_pipe();
    if (h != INVALID_HANDLE_VALUE) {
        int n = transact(h, req, rn, resp, SVC_MAX_MSG, gen_ptr, gen);
        if (n > 0) {
            uint32_t rgen = 0;
            int rc = svc_decode_results(resp, (size_t)n, &rgen, rows, max);
            if (rc >= 0 && rgen == ui_gen) result = rc;
        }
        CloseHandle(h);
    }
    free(resp);
    return result;
}

/* ---- status + create-journal (background) ----------------------------------- */

static SRWLOCK g_lock = SRWLOCK_INIT;
static SvcStatusInfo g_info = { .last_create = -1 };
static ULONGLONG g_info_time;
static volatile LONG g_refreshing;

static bool service_installed(void)
{
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!scm) return false;
    SC_HANDLE svc = OpenServiceW(scm, SVC_SERVICE_NAME, SERVICE_QUERY_STATUS);
    bool ok = svc != NULL;
    if (svc) CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return ok;
}

static DWORD WINAPI refresh_proc(LPVOID unused)
{
    (void)unused;
    SvcStatusInfo s;
    memset(&s, 0, sizeof(s));
    s.installed = service_installed();
    if (s.installed && svc_client_pipe_exists()) {
        uint8_t req[SVC_HEADER_SIZE + 8];
        uint8_t *resp = (uint8_t *)malloc(SVC_MAX_MSG);
        size_t rn = svc_encode_status_req(req, sizeof(req));
        HANDLE h = resp && rn ? connect_pipe() : INVALID_HANDLE_VALUE;
        if (h != INVALID_HANDLE_VALUE) {
            int n = transact(h, req, rn, resp, SVC_MAX_MSG, NULL, 0);
            if (n > 0) {
                int c = svc_decode_status(resp, (size_t)n, s.vol, SVC_MAX_VOLUMES);
                if (c >= 0) { s.n = c; s.reachable = true; }
            }
            CloseHandle(h);
        }
        free(resp);
    }
    AcquireSRWLockExclusive(&g_lock);
    s.last_create = g_info.last_create;
    g_info = s;
    g_info_time = GetTickCount64();
    ReleaseSRWLockExclusive(&g_lock);
    InterlockedExchange(&g_refreshing, 0);
    return 0;
}

static void kick_refresh(void)
{
    if (InterlockedCompareExchange(&g_refreshing, 1, 0) != 0) return;
    HANDLE t = CreateThread(NULL, 0, refresh_proc, NULL, 0, NULL);
    if (t) CloseHandle(t);
    else InterlockedExchange(&g_refreshing, 0);
}

void svc_client_status_get(SvcStatusInfo *out)
{
    AcquireSRWLockShared(&g_lock);
    *out = g_info;
    ULONGLONG age = GetTickCount64() - g_info_time;
    bool stale = g_info_time == 0 || age > STATUS_MAX_AGE;
    ReleaseSRWLockShared(&g_lock);
    if (stale) kick_refresh();
}

static DWORD WINAPI create_proc(LPVOID p)
{
    wchar_t letter = (wchar_t)(INT_PTR)p;
    int code = -1;
    uint8_t req[SVC_HEADER_SIZE + 8], resp[64];
    size_t rn = svc_encode_create_req(letter, req, sizeof(req));
    HANDLE h = rn ? connect_pipe() : INVALID_HANDLE_VALUE;
    if (h != INVALID_HANDLE_VALUE) {
        int n = transact(h, req, rn, resp, sizeof(resp), NULL, 0);
        wchar_t rl;
        uint32_t rc;
        if (n > 0 && svc_decode_create_resp(resp, (size_t)n, &rl, &rc) && rl == letter) code = (int)rc;
        CloseHandle(h);
    }
    AcquireSRWLockExclusive(&g_lock);
    g_info.last_create = code;
    g_info_time = 0;   /* force a fresh STATUS soon */
    ReleaseSRWLockExclusive(&g_lock);
    return 0;
}

void svc_client_create_journal_async(wchar_t letter)
{
    HANDLE t = CreateThread(NULL, 0, create_proc, (LPVOID)(INT_PTR)letter, 0, NULL);
    if (t) CloseHandle(t);
}
