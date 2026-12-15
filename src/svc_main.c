/* fren_svc.exe - the optional "fren-indexer" LocalSystem service.
 *
 * Indexes every fixed NTFS volume from its MFT (FSCTL_ENUM_USN_DATA) and keeps the
 * index live by tailing the USN change journal, then answers filename queries from
 * fren.exe over a per-user named pipe. It only ever handles NAMES: it never opens a
 * file's contents, and every result row is checked against the requesting user's own
 * access (ImpersonateNamedPipeClient + GetFileAttributesW) before it is returned.
 *
 * It never changes machine state on its own: it does not create USN journals unless a
 * confirmed CREATE_JOURNAL request arrives from an elevated administrator's fren. */
#include <windows.h>
#include <winioctl.h>
#include <sddl.h>
#include <wtsapi32.h>
#include <stdio.h>
#include <stdarg.h>
#include <wctype.h>
#include <stdlib.h>
#include <string.h>
#include "usn_parse.h"
#include "usn_index.h"
#include "svc_proto.h"
#include "svc_policy.h"
#include "file_search.h"

/* Known limitation: a listener (and its pipe) lives until the service stops - it is not
 * torn down at logoff - so at most 16 distinct users are served per boot. */
#define MAX_LISTENERS      16
#define MAX_CONNS_PER_USER 4
#define IO_TIMEOUT_MS      5000
#define CAND_MAX           FILE_SEARCH_MAX_K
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

    /* The volume has a journal: any CREATE request that raced with it is stale and must not
     * linger (it would otherwise fire if the journal is later deleted). */
    InterlockedExchange(&v->create_requested, 0);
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

/* ---- search + user filtering -------------------------------------------- */

typedef struct Cand {
    int      score;
    uint16_t flags;
    wchar_t  path[SVC_PATH_MAX];
} Cand;

typedef struct Top { int score; int vol; uint32_t rec; } Top;

/* Best CAND_MAX records across all volumes, paths resolved. Pure CPU under the shared
 * lock: no file system access happens here. */
static int collect_candidates(const wchar_t *query, Cand *out)
{
    Top top[CAND_MAX];
    int ntop = 0;
    FileHit hits[FILE_SEARCH_MAX_K];

    AcquireSRWLockShared(&g_lock);
    for (int vi = 0; vi < g_nvol; vi++) {
        const FileStore *fs = &g_vol[vi].ix.fs;
        if (fs->count == 0) continue;
        int n = file_search_run(fs, query, hits, FILE_SEARCH_MAX_K, NULL);
        for (int i = 0; i < n; i++) {
            int pos = ntop;
            while (pos > 0 && top[pos - 1].score < hits[i].score) pos--;
            if (pos >= CAND_MAX) continue;
            int last = ntop < CAND_MAX ? ntop : CAND_MAX - 1;
            memmove(&top[pos + 1], &top[pos], (size_t)(last - pos) * sizeof(Top));
            top[pos] = (Top){ hits[i].score, vi, hits[i].rec };
            if (ntop < CAND_MAX) ntop++;
        }
    }
    int n = 0;
    for (int i = 0; i < ntop; i++) {
        const FileStore *fs = &g_vol[top[i].vol].ix.fs;
        Cand *c = &out[n];
        if (fs_full_path(fs, top[i].rec, c->path, SVC_PATH_MAX) <= 0) continue;
        c->score = top[i].score;
        c->flags = fs->recs[top[i].rec].flags & (FILE_REC_DIR | FILE_REC_HIDDEN | FILE_REC_SYSTEM);
        n++;
    }
    ReleaseSRWLockShared(&g_lock);
    return n;
}

/* ---- pipe server --------------------------------------------------------- */

typedef struct Listener {
    wchar_t        sid_str[SVC_SID_MAX];
    PSID           sid;
    wchar_t        pipe_name[256];
    SECURITY_ATTRIBUTES sa;
    HANDLE         thread;
    volatile LONG  conns;
    bool           used;
} Listener;

static Listener g_listen[MAX_LISTENERS];

typedef struct ConnArgs { HANDLE pipe; Listener *l; } ConnArgs;

/* Set when RevertToSelf() ever fails on this thread: the thread may still carry the
 * client's token, so the connection loop must stop and let the thread exit. */
static __declspec(thread) bool t_tainted;

static bool revert_checked(void)
{
    if (RevertToSelf()) return true;
    t_tainted = true;
    return false;
}

/* Impersonates the pipe's client and checks the thread token is the user this pipe
 * belongs to. On success the thread is impersonating and *tok holds the token; the
 * caller must revert_checked() and CloseHandle(*tok). */
static bool impersonate_verified(HANDLE pipe, PSID expected, HANDLE *tok)
{
    *tok = NULL;
    if (!ImpersonateNamedPipeClient(pipe)) return false;
    HANDLE t = NULL;
    bool ok = false;
    if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &t)) {
        BYTE ubuf[SECURITY_MAX_SID_SIZE + 16];
        DWORD len = 0;
        if (GetTokenInformation(t, TokenUser, ubuf, sizeof(ubuf), &len)) {
            TOKEN_USER *tu = (TOKEN_USER *)ubuf;
            ok = EqualSid(tu->User.Sid, expected) != 0;
        }
    }
    if (!ok) {
        if (t) CloseHandle(t);
        revert_checked();
        return false;
    }
    *tok = t;
    return true;
}

/* True only for an elevated administrator: the Administrators SID must be present AND
 * enabled (a UAC-filtered token lists it deny-only) AND the token must be elevated, not
 * the limited half of a split token. Attribute/elevation logic is svc_policy.c. */
static bool token_may_create_journal(HANDLE tok)
{
    BYTE sidbuf[SECURITY_MAX_SID_SIZE];
    DWORD sl = sizeof(sidbuf);
    if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, sidbuf, &sl)) return false;

    TOKEN_ELEVATION el = { 0 };
    TOKEN_ELEVATION_TYPE ty = TokenElevationTypeLimited;
    DWORD got = 0;
    if (!GetTokenInformation(tok, TokenElevation, &el, sizeof(el), &got)) return false;
    if (!GetTokenInformation(tok, TokenElevationType, &ty, sizeof(ty), &got)) return false;

    DWORD need = 0;
    GetTokenInformation(tok, TokenGroups, NULL, 0, &need);
    if (need == 0 || need > 64 * 1024) return false;
    TOKEN_GROUPS *g = (TOKEN_GROUPS *)malloc(need);
    bool present = false;
    DWORD attrs = 0;
    if (g && GetTokenInformation(tok, TokenGroups, g, need, &need)) {
        for (DWORD i = 0; i < g->GroupCount; i++) {
            if (EqualSid(g->Groups[i].Sid, sidbuf)) { present = true; attrs = g->Groups[i].Attributes; break; }
        }
    }
    free(g);
    return svc_token_may_create_journal(present, attrs, (int)ty, el.TokenIsElevated != 0);
}

/* Waits for an overlapped op; false on timeout/stop/error (op cancelled). */
static bool io_finish(HANDLE pipe, OVERLAPPED *ov, BOOL started, DWORD *bytes, DWORD *err)
{
    *err = 0;
    if (!started) {
        DWORD e = GetLastError();
        if (e != ERROR_IO_PENDING) { *err = e; return false; }
        HANDLE ev[2] = { g_stop, ov->hEvent };
        DWORD w = WaitForMultipleObjects(2, ev, FALSE, IO_TIMEOUT_MS);
        if (w != WAIT_OBJECT_0 + 1) {
            CancelIoEx(pipe, ov);
            GetOverlappedResult(pipe, ov, bytes, TRUE);
            *err = ERROR_TIMEOUT;
            return false;
        }
    }
    if (!GetOverlappedResult(pipe, ov, bytes, FALSE)) { *err = GetLastError(); return false; }
    return true;
}

/* One request message. Returns the byte count, or -1 on error/timeout/oversize. */
static int read_message(HANDLE pipe, HANDLE ev, uint8_t *buf, DWORD cap)
{
    OVERLAPPED ov = { 0 };
    ov.hEvent = ev;
    ResetEvent(ev);
    DWORD got = 0, err = 0;
    BOOL ok = ReadFile(pipe, buf, cap, &got, &ov);
    if (!io_finish(pipe, &ov, ok, &got, &err)) return -1;   /* ERROR_MORE_DATA lands here: oversized */
    return (int)got;
}

static bool write_message(HANDLE pipe, HANDLE ev, const void *buf, size_t n)
{
    OVERLAPPED ov = { 0 };
    ov.hEvent = ev;
    ResetEvent(ev);
    DWORD put = 0, err = 0;
    BOOL ok = WriteFile(pipe, buf, (DWORD)n, &put, &ov);
    return io_finish(pipe, &ov, ok, &put, &err) && put == n;
}

static bool send_error(HANDLE pipe, HANDLE ev, uint32_t code)
{
    uint8_t b[32];
    size_t n = svc_encode_error(code, b, sizeof(b));
    return n && write_message(pipe, ev, b, n);
}

/* QUERY: search, then keep only rows the requesting user may see. Returns false to
 * drop the connection. */
static bool handle_query(HANDLE pipe, HANDLE ev, Listener *l, const SvcQuery *q, uint8_t *out)
{
    Cand *cands = (Cand *)malloc(sizeof(Cand) * CAND_MAX);
    SvcRow *rows = (SvcRow *)malloc(sizeof(SvcRow) * SVC_MAX_ROWS);
    bool alive = false;
    if (!cands || !rows) goto done;

    int nc = collect_candidates(q->text, cands);
    int nr = 0;

    HANDLE tok;
    if (!impersonate_verified(pipe, l->sid, &tok)) {
        alive = !t_tainted && send_error(pipe, ev, SVC_ERR_FILTER_FAILED);   /* fail closed: no rows */
        goto done;
    }
    for (int i = 0; i < nc && nr < (int)q->max; i++) {
        /* Attributes only; as the client, so their ACLs decide. Contents are never opened.
         * The \\?\ form is passed through as-is: no Win32 normalization of the name. */
        wchar_t np[SVC_PATH_MAX + 4];
        if (wcslen(cands[i].path) + 5 > SVC_PATH_MAX + 4) continue;
        wcscpy(np, L"\\\\?\\");
        wcscat(np, cands[i].path);
        if (GetFileAttributesW(np) == INVALID_FILE_ATTRIBUTES) continue;
        wcscpy(rows[nr].path, cands[i].path);
        rows[nr].flags = cands[i].flags;
        nr++;
    }
    CloseHandle(tok);
    if (!revert_checked()) goto done;   /* alive stays false: the connection thread exits */

    size_t n = svc_encode_results(q->gen, rows, nr, out, SVC_MAX_MSG);
    alive = n && write_message(pipe, ev, out, n);
done:
    free(cands);
    free(rows);
    return alive;
}

static bool handle_status(HANDLE pipe, HANDLE ev, uint8_t *out)
{
    SvcVolume v[SVC_MAX_VOLUMES];
    for (int i = 0; i < g_nvol; i++) {
        v[i].letter = g_vol[i].letter;
        v[i].state = (uint16_t)g_vol[i].state;
        v[i].files = (uint64_t)(uint32_t)g_vol[i].files;
    }
    size_t n = svc_encode_status(v, g_nvol, out, SVC_MAX_MSG);
    return n && write_message(pipe, ev, out, n);
}

/* CREATE_JOURNAL: the only request that can change machine state. Needs the explicit
 * confirmation token (decoder), a client that is an administrator account, and a volume
 * that currently reports "journal absent". The service never does this on its own. */
static bool handle_create(HANDLE pipe, HANDLE ev, Listener *l, wchar_t letter, uint8_t *out)
{
    uint32_t code = SVC_CREATE_ACCEPTED;
    Volume *vol = NULL;
    for (int i = 0; i < g_nvol; i++)
        if (g_vol[i].letter == letter) vol = &g_vol[i];

    HANDLE tok;
    bool admin = false;
    if (impersonate_verified(pipe, l->sid, &tok)) {
        admin = token_may_create_journal(tok);
        CloseHandle(tok);
        if (!revert_checked()) return false;   /* thread may still carry the token: drop and exit */
    }
    if (t_tainted) return false;
    if (!vol) code = SVC_CREATE_BAD_VOLUME;
    else if (!admin) code = SVC_CREATE_NOT_ALLOWED;
    else if (vol->state != SVC_VOL_JOURNAL_ABSENT) code = SVC_CREATE_NOT_ABSENT;
    else {
        InterlockedExchange(&vol->create_requested, 1);
        SetEvent(vol->wake);
    }
    size_t n = svc_encode_create_resp(letter, code, out, SVC_MAX_MSG);
    return n && write_message(pipe, ev, out, n);
}

static DWORD WINAPI conn_proc(LPVOID p)
{
    ConnArgs a = *(ConnArgs *)p;
    free(p);
    HANDLE ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    uint8_t *in = (uint8_t *)malloc(SVC_REQ_MAX_MSG);
    uint8_t *out = (uint8_t *)malloc(SVC_MAX_MSG);
    SvcQuery *q = (SvcQuery *)malloc(sizeof(SvcQuery));

    if (ev && in && out && q) {
        for (int served = 0; served < 32 && !stopping(); served++) {
            int n = read_message(a.pipe, ev, in, SVC_REQ_MAX_MSG);
            if (n <= 0) break;
            int type = svc_msg_type(in, (size_t)n);
            bool ok = false;
            wchar_t letter;
            if (type == SVC_REQ_QUERY && svc_decode_query(in, (size_t)n, q))
                ok = handle_query(a.pipe, ev, a.l, q, out);
            else if (type == SVC_REQ_STATUS && svc_decode_status_req(in, (size_t)n))
                ok = handle_status(a.pipe, ev, out);
            else if (type == SVC_REQ_CREATE_JOURNAL && svc_decode_create_req(in, (size_t)n, &letter))
                ok = handle_create(a.pipe, ev, a.l, letter, out);
            else
                send_error(a.pipe, ev, SVC_ERR_BAD_REQUEST);   /* then drop: the peer is confused or hostile */
            if (!ok || t_tainted) break;
        }
    }
    free(in); free(out); free(q);
    if (ev) CloseHandle(ev);
    /* No FlushFileBuffers: it blocks until the client has read everything, which a
     * hostile client never does. The loop above already waited (bounded) for the client
     * to read its reply and close, so just tear down. */
    DisconnectNamedPipe(a.pipe);
    CloseHandle(a.pipe);
    InterlockedDecrement(&a.l->conns);
    return 0;
}

/* DACL: this user's SID may read/write the pipe (no FILE_CREATE_PIPE_INSTANCE, so it
 * can't host instances of it) and SYSTEM has full control; nobody else gets anything.
 * 0x00120183 = READ_CONTROL | SYNCHRONIZE | FILE_READ_DATA | FILE_WRITE_DATA |
 *              FILE_WRITE_ATTRIBUTES(for SetNamedPipeHandleState) | FILE_READ_ATTRIBUTES. */
static bool build_pipe_security(Listener *l)
{
    wchar_t sddl[256];
    _snwprintf(sddl, 255, L"D:P(A;;0x00120183;;;%s)(A;;GA;;;SY)", l->sid_str);
    sddl[255] = L'\0';
    PSECURITY_DESCRIPTOR sd = NULL;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sd, NULL)) return false;
    l->sa.nLength = sizeof(l->sa);
    l->sa.lpSecurityDescriptor = sd;
    l->sa.bInheritHandle = FALSE;
    return true;
}

static HANDLE create_instance(Listener *l, bool first)
{
    DWORD open = PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | (first ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0);
    return CreateNamedPipeW(l->pipe_name, open,
                            PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                            MAX_CONNS_PER_USER + 2, SVC_MAX_MSG, SVC_REQ_MAX_MSG, 0, &l->sa);
}

static DWORD WINAPI listener_proc(LPVOID p)
{
    Listener *l = (Listener *)p;
    HANDLE ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    HANDLE pipe = INVALID_HANDLE_VALUE;

    while (ev && !stopping()) {
        if (pipe == INVALID_HANDLE_VALUE) {
            /* FIRST_PIPE_INSTANCE whenever we hold no instance at all (the listener's own
             * is gone and no connection thread has one open), so creation fails if anyone
             * else owns the name and we never join a foreign pipe. While connection
             * threads still hold instances the name is ours, so a plain instance is fine. */
            bool none_held = InterlockedCompareExchange(&l->conns, 0, 0) == 0;
            pipe = create_instance(l, none_held);
            if (pipe == INVALID_HANDLE_VALUE) { if (wait_stop(l->conns ? 200 : 5000)) break; continue; }
        }
        OVERLAPPED ov = { 0 };
        ov.hEvent = ev;
        ResetEvent(ev);
        BOOL c = ConnectNamedPipe(pipe, &ov);
        DWORD e = c ? 0 : GetLastError();
        if (!c && e == ERROR_IO_PENDING) {
            HANDLE h[2] = { g_stop, ev };
            if (WaitForMultipleObjects(2, h, FALSE, INFINITE) != WAIT_OBJECT_0 + 1) {
                CancelIoEx(pipe, &ov);
                break;
            }
        } else if (!c && e != ERROR_PIPE_CONNECTED) {
            CloseHandle(pipe);
            pipe = INVALID_HANDLE_VALUE;
            if (wait_stop(1000)) break;
            continue;
        }
        /* Next instance first, so the name never disappears (and can't be squatted). */
        HANDLE next = INVALID_HANDLE_VALUE;
        for (int tries = 0; tries < 3 && next == INVALID_HANDLE_VALUE; tries++) {
            next = create_instance(l, false);   /* we hold `pipe`, so the name is ours */
            if (next == INVALID_HANDLE_VALUE) Sleep(20);
        }
        /* If that failed the connected client is still served; the loop top re-creates a
         * listening instance (with FIRST_PIPE_INSTANCE if nothing is held by then). */
        if (l->conns >= MAX_CONNS_PER_USER) {
            DisconnectNamedPipe(pipe);
            CloseHandle(pipe);
        } else {
            ConnArgs *a = (ConnArgs *)malloc(sizeof(ConnArgs));
            InterlockedIncrement(&l->conns);
            HANDLE t = a ? (a->pipe = pipe, a->l = l, CreateThread(NULL, 0, conn_proc, a, 0, NULL)) : NULL;
            if (t) CloseHandle(t);
            else { InterlockedDecrement(&l->conns); free(a); DisconnectNamedPipe(pipe); CloseHandle(pipe); }
        }
        pipe = next;
    }
    if (pipe != INVALID_HANDLE_VALUE) CloseHandle(pipe);
    if (ev) CloseHandle(ev);
    return 0;
}

static bool have_listener(const wchar_t *sid_str)
{
    for (int i = 0; i < MAX_LISTENERS; i++)
        if (g_listen[i].used && wcscmp(g_listen[i].sid_str, sid_str) == 0) return true;
    return false;
}

static void start_listener_for(PSID sid, const wchar_t *sid_str)
{
    if (have_listener(sid_str)) return;
    for (int i = 0; i < MAX_LISTENERS; i++) {
        Listener *l = &g_listen[i];
        if (l->used) continue;
        memset(l, 0, sizeof(*l));
        wcsncpy(l->sid_str, sid_str, SVC_SID_MAX - 1);
        if (!svc_pipe_name(l->sid_str, l->pipe_name, 256)) return;
        DWORD sl = GetLengthSid(sid);
        l->sid = LocalAlloc(LPTR, sl);
        if (!l->sid || !CopySid(sl, l->sid, sid) || !build_pipe_security(l)) {
            if (l->sid) LocalFree(l->sid);
            memset(l, 0, sizeof(*l));
            return;
        }
        l->used = true;
        l->thread = CreateThread(NULL, 0, listener_proc, l, 0, NULL);
        if (!l->thread) {
            LocalFree(l->sid);
            LocalFree(l->sa.lpSecurityDescriptor);
            memset(l, 0, sizeof(*l));
        }
        return;
    }
}

/* One pipe per interactive user: found by listing the sessions that have a logged-on user. */
static void scan_sessions(void)
{
    PWTS_SESSION_INFOW si = NULL;
    DWORD count = 0;
    if (!WTSEnumerateSessionsW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &si, &count)) return;
    for (DWORD i = 0; i < count; i++) {
        if (si[i].State != WTSActive && si[i].State != WTSDisconnected) continue;
        HANDLE tok = NULL;
        if (!WTSQueryUserToken(si[i].SessionId, &tok)) continue;
        BYTE ubuf[SECURITY_MAX_SID_SIZE + 16];
        DWORD len = 0;
        if (GetTokenInformation(tok, TokenUser, ubuf, sizeof(ubuf), &len)) {
            PSID sid = ((TOKEN_USER *)ubuf)->User.Sid;
            LPWSTR str = NULL;
            if (ConvertSidToStringSidW(sid, &str)) {
                start_listener_for(sid, str);
                LocalFree(str);
            }
        }
        CloseHandle(tok);
    }
    WTSFreeMemory(si);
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

    do {
        scan_sessions();
    } while (!wait_stop(5000));

    HANDLE th[SVC_MAX_VOLUMES + MAX_LISTENERS];
    int nth = 0;
    for (int i = 0; i < g_nvol; i++) if (g_vol[i].thread) th[nth++] = g_vol[i].thread;
    for (int i = 0; i < MAX_LISTENERS; i++) if (g_listen[i].thread) th[nth++] = g_listen[i].thread;
    if (nth) WaitForMultipleObjects((DWORD)nth, th, TRUE, 12000);
    for (int i = 0; i < 50; i++) {
        LONG open = 0;
        for (int k = 0; k < MAX_LISTENERS; k++) open += g_listen[k].conns;
        if (open <= 0) break;
        Sleep(100);   /* connection threads notice g_stop within their IO wait */
    }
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
