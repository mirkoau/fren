/* fren_svc.exe - the optional "fren-indexer" LocalSystem service.
 *
 * Indexes every fixed NTFS volume from its MFT (FSCTL_ENUM_USN_DATA) and keeps the
 * index live by tailing the USN change journal, then answers filename queries from
 * fren.exe over a per-user named pipe. It only ever handles NAMES: it never opens a
 * file's contents, and every result row is checked against the requesting user's own
 * access (ImpersonateNamedPipeClient + GetFileAttributesW) before it is returned.
 *
 * It never changes machine state on its own: it does not create USN journals itself.
 * (The named-pipe query side arrives in the next commit.) */
#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <stdarg.h>
#include <wctype.h>
#include <stdlib.h>
#include <string.h>
#include "usn_parse.h"
#include "usn_index.h"
#include "svc_proto.h"

#define READ_BUF_SIZE      (64 * 1024)

/* ---- shared state ------------------------------------------------------- */

static HANDLE g_stop;                       /* manual-reset: service is stopping */
static SRWLOCK g_lock = SRWLOCK_INIT;       /* guards every Volume.ix */
static SERVICE_STATUS_HANDLE g_ssh;
static SERVICE_STATUS g_status;

typedef struct Volume {
    wchar_t       letter;
    volatile LONG state;                    /* SVC_VOL_* */
    volatile LONG files;
    volatile LONG create_requested;         /* set only by a confirmed CREATE_JOURNAL request */
    HANDLE        wake;
    HANDLE        thread;
    UsnIndex      ix;
} Volume;

static Volume g_vol[SVC_MAX_VOLUMES];
static int    g_nvol;

static void dbg(const wchar_t *fmt, ...)
{
    wchar_t buf[256];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf(buf, 255, fmt, ap);
    va_end(ap);
    buf[255] = L'\0';
    OutputDebugStringW(buf);
}

static bool stopping(void) { return WaitForSingleObject(g_stop, 0) == WAIT_OBJECT_0; }
static bool wait_stop(DWORD ms) { return WaitForSingleObject(g_stop, ms) == WAIT_OBJECT_0; }

/* ---- per-volume USN indexing -------------------------------------------- */

static bool root_frn_of(wchar_t letter, uint64_t *frn)
{
    wchar_t root[4] = { letter, L':', L'\\', L'\0' };
    HANDLE h = CreateFileW(root, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION bi;
    bool ok = GetFileInformationByHandle(h, &bi) != 0;
    CloseHandle(h);
    if (ok) *frn = ((uint64_t)bi.nFileIndexHigh << 32) | bi.nFileIndexLow;
    return ok;
}

static void set_state(Volume *v, LONG s) { InterlockedExchange(&v->state, s); }

/* Replaces the volume's index with `fresh`; the old one is freed outside the lock. */
static void publish_index(Volume *v, UsnIndex *fresh)
{
    UsnIndex old;
    AcquireSRWLockExclusive(&g_lock);
    old = v->ix;
    v->ix = *fresh;
    ReleaseSRWLockExclusive(&g_lock);
    memset(fresh, 0, sizeof(*fresh));
    InterlockedExchange(&v->files, (LONG)v->ix.fs.live);
    usn_index_free(&old);
}

static void drop_index(Volume *v)
{
    UsnIndex empty;
    usn_index_init(&empty);
    publish_index(v, &empty);
    InterlockedExchange(&v->files, 0);
}

/* Enumerates the whole MFT into a fresh index. false = failed or stopping. */
static bool enumerate_volume(Volume *v, HANDLE h, const USN_JOURNAL_DATA_V0 *jd, uint8_t *buf)
{
    uint64_t root_frn;
    wchar_t root_name[4] = { v->letter, L':', L'\\', L'\0' };
    if (!root_frn_of(v->letter, &root_frn)) return false;

    UsnIndex tmp;
    usn_index_init(&tmp);
    if (!usn_index_begin(&tmp, root_name, root_frn)) { usn_index_free(&tmp); return false; }

    MFT_ENUM_DATA_V0 med = { 0 };
    med.StartFileReferenceNumber = 0;
    med.LowUsn = 0;
    med.HighUsn = jd->NextUsn;
    bool ok = false;
    for (;;) {
        DWORD got = 0;
        if (stopping()) break;
        if (!DeviceIoControl(h, FSCTL_ENUM_USN_DATA, &med, sizeof(med), buf, READ_BUF_SIZE, &got, NULL)) {
            ok = (GetLastError() == ERROR_HANDLE_EOF);
            break;
        }
        uint64_t next;
        if (!usn_buffer_header(buf, got, &next)) break;
        size_t off = 8;
        bool bad = false;
        while (off < got) {
            UsnRec r;
            size_t used = 0;
            int rc = usn_parse_record(buf + off, got - off, &r, &used);
            if (rc < 0) { bad = true; break; }
            if (rc == 1 && !usn_index_enum_add(&tmp, &r)) { bad = true; break; }
            off += used;
        }
        if (bad) break;
        med.StartFileReferenceNumber = next;
    }
    if (ok) ok = usn_index_enum_finish(&tmp);
    if (!ok) { usn_index_free(&tmp); return false; }
    publish_index(v, &tmp);
    return true;
}

static bool create_journal(HANDLE h)
{
    /* Only reached after a confirmed CREATE_JOURNAL request (see handle_create). */
    CREATE_USN_JOURNAL_DATA cd = { 0x02000000, 0x00400000 };
    DWORD got;
    return DeviceIoControl(h, FSCTL_CREATE_USN_JOURNAL, &cd, sizeof(cd), NULL, 0, &got, NULL) != 0;
}

/* One pass: query journal, enumerate, tail. Returns when the index must be rebuilt, the
 * volume went away, or the service is stopping. */
static void run_volume(Volume *v, HANDLE h, uint8_t *buf)
{
    USN_JOURNAL_DATA_V0 jd;
    DWORD got;

    for (;;) {
        if (stopping()) return;
        if (DeviceIoControl(h, FSCTL_QUERY_USN_JOURNAL, NULL, 0, &jd, sizeof(jd), &got, NULL)) break;
        DWORD e = GetLastError();
        if (e != ERROR_JOURNAL_NOT_ACTIVE && e != ERROR_JOURNAL_DELETE_IN_PROGRESS) {
            set_state(v, SVC_VOL_ERROR);
            wait_stop(10000);
            return;
        }
        set_state(v, SVC_VOL_JOURNAL_ABSENT);
        drop_index(v);
        HANDLE ev[2] = { g_stop, v->wake };
        DWORD w = WaitForMultipleObjects(2, ev, FALSE, 3000);
        if (w == WAIT_OBJECT_0) return;
        if (InterlockedExchange(&v->create_requested, 0) && create_journal(h))
            dbg(L"fren_svc: USN journal created on %c: after confirmed request\n", v->letter);
    }

    set_state(v, SVC_VOL_ENUMERATING);
    if (!enumerate_volume(v, h, &jd, buf)) {
        if (!stopping()) { set_state(v, SVC_VOL_ERROR); wait_stop(10000); }
        return;
    }
    set_state(v, SVC_VOL_READY);

    /* Tail from the USN captured *before* the enumeration so nothing in between is
     * missed; replayed events are idempotent (usn_index_apply ignores known state). */
    READ_USN_JOURNAL_DATA_V0 rd = { 0 };
    rd.StartUsn = jd.NextUsn;
    rd.ReasonMask = USN_REASON_FILE_CREATE | USN_REASON_FILE_DELETE |
                    USN_REASON_RENAME_OLD_NAME | USN_REASON_RENAME_NEW_NAME;
    rd.ReturnOnlyOnClose = 0;
    rd.Timeout = 0;
    rd.BytesToWaitFor = 0;          /* poll: return immediately, we sleep between reads */
    rd.UsnJournalID = jd.UsnJournalID;
    ULONGLONG last_id_check = GetTickCount64();

    while (!stopping()) {
        if (!DeviceIoControl(h, FSCTL_READ_USN_JOURNAL, &rd, sizeof(rd), buf, READ_BUF_SIZE, &got, NULL)) {
            DWORD e = GetLastError();
            /* journal wrapped past our position, or it was deleted/recreated */
            if (e == ERROR_JOURNAL_ENTRY_DELETED || e == ERROR_JOURNAL_NOT_ACTIVE) return;
            set_state(v, SVC_VOL_ERROR);
            wait_stop(5000);
            return;
        }
        uint64_t next;
        if (!usn_buffer_header(buf, got, &next)) return;

        bool reenum = false;
        if (got > 8) {
            AcquireSRWLockExclusive(&g_lock);
            size_t off = 8;
            while (off < got) {
                UsnRec r;
                size_t used = 0;
                int rc = usn_parse_record(buf + off, got - off, &r, &used);
                if (rc < 0) { reenum = true; break; }
                if (rc == 1) usn_index_apply(&v->ix, &r);
                off += used;
            }
            if (v->ix.needs_reenum || fs_needs_compact(&v->ix.fs)) reenum = true;
            InterlockedExchange(&v->files, (LONG)v->ix.fs.live);
            ReleaseSRWLockExclusive(&g_lock);
            /* A rebuild happens off-lock and swaps in by pointer, which keeps searches
             * unblocked; so deleted-record slack is cleared by re-enumerating too. */
            if (reenum) return;
        }
        rd.StartUsn = (USN)next;

        if (got <= 8) {
            if (wait_stop(500)) return;
            if (GetTickCount64() - last_id_check > 10000) {
                USN_JOURNAL_DATA_V0 cur;
                last_id_check = GetTickCount64();
                if (!DeviceIoControl(h, FSCTL_QUERY_USN_JOURNAL, NULL, 0, &cur, sizeof(cur), &got, NULL) ||
                    cur.UsnJournalID != jd.UsnJournalID)
                    return;   /* journal id changed: re-enumerate */
            }
        }
    }
}

static DWORD WINAPI volume_proc(LPVOID p)
{
    Volume *v = (Volume *)p;
    wchar_t dev[8] = { L'\\', L'\\', L'.', L'\\', v->letter, L':', L'\0' };
    uint8_t *buf = (uint8_t *)malloc(READ_BUF_SIZE);
    while (buf && !stopping()) {
        /* Raw volume handle: needed by the USN ioctls, used for nothing but those. */
        HANDLE h = CreateFileW(dev, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                               OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE) {
            set_state(v, SVC_VOL_ERROR);
            if (wait_stop(15000)) break;
            continue;
        }
        run_volume(v, h, buf);
        CloseHandle(h);
    }
    free(buf);
    return 0;
}

static void discover_volumes(void)
{
    wchar_t drives[512];
    DWORD n = GetLogicalDriveStringsW(512, drives);
    if (n == 0 || n > 512) return;
    for (const wchar_t *d = drives; *d && g_nvol < SVC_MAX_VOLUMES; d += wcslen(d) + 1) {
        if (GetDriveTypeW(d) != DRIVE_FIXED) continue;
        wchar_t fsname[32] = L"";
        if (!GetVolumeInformationW(d, NULL, 0, NULL, NULL, NULL, fsname, 32)) continue;
        if (_wcsicmp(fsname, L"NTFS") != 0) continue;   /* fren's own crawler covers the rest */
        wchar_t letter = (wchar_t)towupper(d[0]);
        if (letter < L'A' || letter > L'Z') continue;
        Volume *v = &g_vol[g_nvol];
        memset(v, 0, sizeof(*v));
        v->letter = letter;
        v->state = SVC_VOL_ENUMERATING;
        usn_index_init(&v->ix);
        v->wake = CreateEventW(NULL, FALSE, FALSE, NULL);
        if (!v->wake) continue;
        g_nvol++;
    }
}

/* ---- service plumbing ---------------------------------------------------- */

static void report(DWORD state, DWORD wait_hint)
{
    g_status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    g_status.dwCurrentState = state;
    g_status.dwControlsAccepted = (state == SERVICE_START_PENDING) ? 0
                                 : (SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN);
    g_status.dwWaitHint = wait_hint;
    static DWORD check = 1;
    g_status.dwCheckPoint = (state == SERVICE_RUNNING || state == SERVICE_STOPPED) ? 0 : check++;
    SetServiceStatus(g_ssh, &g_status);
}

static DWORD WINAPI ctrl_handler(DWORD ctrl, DWORD type, LPVOID data, LPVOID ctx)
{
    (void)type; (void)data; (void)ctx;
    switch (ctrl) {
    case SERVICE_CONTROL_STOP:
    case SERVICE_CONTROL_SHUTDOWN:
        report(SERVICE_STOP_PENDING, 15000);
        SetEvent(g_stop);
        return NO_ERROR;
    case SERVICE_CONTROL_INTERROGATE:
        return NO_ERROR;
    default:
        return ERROR_CALL_NOT_IMPLEMENTED;
    }
}

static void WINAPI service_main(DWORD argc, LPWSTR *argv)
{
    (void)argc; (void)argv;
    g_ssh = RegisterServiceCtrlHandlerExW(SVC_SERVICE_NAME, ctrl_handler, NULL);
    if (!g_ssh) return;
    report(SERVICE_START_PENDING, 10000);
    g_stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!g_stop) { report(SERVICE_STOPPED, 0); return; }

    discover_volumes();
    for (int i = 0; i < g_nvol; i++)
        g_vol[i].thread = CreateThread(NULL, 0, volume_proc, &g_vol[i], 0, NULL);
    report(SERVICE_RUNNING, 0);

    WaitForSingleObject(g_stop, INFINITE);

    HANDLE th[SVC_MAX_VOLUMES];
    int nth = 0;
    for (int i = 0; i < g_nvol; i++) if (g_vol[i].thread) th[nth++] = g_vol[i].thread;
    if (nth) WaitForMultipleObjects((DWORD)nth, th, TRUE, 12000);
    report(SERVICE_STOPPED, 0);
}

int wmain(void)
{
    wchar_t name[] = SVC_SERVICE_NAME;
    SERVICE_TABLE_ENTRYW table[] = { { name, service_main }, { NULL, NULL } };
    if (!StartServiceCtrlDispatcherW(table)) {
        fwprintf(stderr, L"fren_svc is a Windows service and cannot be run directly.\n"
                         L"Install it with: fren.exe --install-service\n");
        return 1;
    }
    return 0;
}
