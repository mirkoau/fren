#include "svc_install.h"
#include "svc_proto.h"
#include "svc_policy.h"
#include "sha256.h"
#include "svc_hash.h"   /* generated at build time: #define FREN_SVC_SHA256 "<hex of the fren_svc.exe built with this fren.exe>" */
#include <shlobj.h>
#include <shellapi.h>
#include <aclapi.h>
#include <sddl.h>
#include <string.h>

#define COPY_CHUNK (64 * 1024)

static bool exe_dir_file(const wchar_t *name, wchar_t *out, size_t cap)
{
    wchar_t self[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, self, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return false;
    wchar_t *slash = wcsrchr(self, L'\\');
    if (!slash) return false;
    slash[1] = L'\0';
    if (wcslen(self) + wcslen(name) + 1 > cap) return false;
    wcscpy(out, self);
    wcscat(out, name);
    return true;
}

static bool install_paths(wchar_t *dir, wchar_t *exe)
{
    PWSTR pf = NULL;
    if (FAILED(SHGetKnownFolderPath(&FOLDERID_ProgramFiles, 0, NULL, &pf))) return false;
    bool ok = wcslen(pf) + 8 + wcslen(SVC_EXE_NAME) + 2 < MAX_PATH;
    if (ok) {
        wcscpy(dir, pf);
        wcscat(dir, L"\\fren");
        wcscpy(exe, dir);
        wcscat(exe, L"\\");
        wcscat(exe, SVC_EXE_NAME);
    }
    CoTaskMemFree(pf);
    return ok;
}

bool svc_install_request_elevated(bool install, bool wait, DWORD *exit_code)
{
    wchar_t self[MAX_PATH], sysdir[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, self, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return false;
    if (GetSystemDirectoryW(sysdir, MAX_PATH) == 0) return false;

    /* lpDirectory = system directory so the elevated child never starts in (or resolves
     * DLLs from) a user-writable folder. */
    SHELLEXECUTEINFOW sei = { .cbSize = sizeof(sei), .fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC,
                              .lpVerb = L"runas", .lpFile = self,
                              .lpParameters = install ? SVC_ARG_DO_INSTALL : SVC_ARG_DO_UNINSTALL,
                              .lpDirectory = sysdir, .nShow = SW_HIDE };
    if (!ShellExecuteExW(&sei) || !sei.hProcess) return false;   /* e.g. UAC prompt declined */
    if (wait) {
        DWORD code = 1;
        if (WaitForSingleObject(sei.hProcess, 60000) == WAIT_OBJECT_0) GetExitCodeProcess(sei.hProcess, &code);
        if (exit_code) *exit_code = code;
    }
    CloseHandle(sei.hProcess);
    return true;
}

/* ---- verification helpers ------------------------------------------------- */

/* Hashes the whole file behind `h` (from offset 0). */
static bool hash_handle(HANDLE h, uint8_t out[32])
{
    if (SetFilePointer(h, 0, NULL, FILE_BEGIN) == INVALID_SET_FILE_POINTER) return false;
    uint8_t *buf = (uint8_t *)malloc(COPY_CHUNK);
    if (!buf) return false;
    Sha256 s;
    sha256_init(&s);
    bool ok = true;
    for (;;) {
        DWORD got = 0;
        if (!ReadFile(h, buf, COPY_CHUNK, &got, NULL)) { ok = false; break; }
        if (got == 0) break;
        sha256_update(&s, buf, got);
    }
    free(buf);
    if (ok) sha256_final(&s, out);
    return ok;
}

/* Copies src (from offset 0) to dst, hashing exactly the bytes that were written. */
static bool copy_and_hash(HANDLE src, HANDLE dst, uint8_t out[32])
{
    if (SetFilePointer(src, 0, NULL, FILE_BEGIN) == INVALID_SET_FILE_POINTER) return false;
    uint8_t *buf = (uint8_t *)malloc(COPY_CHUNK);
    if (!buf) return false;
    Sha256 s;
    sha256_init(&s);
    bool ok = true;
    for (;;) {
        DWORD got = 0, put = 0;
        if (!ReadFile(src, buf, COPY_CHUNK, &got, NULL)) { ok = false; break; }
        if (got == 0) break;
        if (!WriteFile(dst, buf, got, &put, NULL) || put != got) { ok = false; break; }
        sha256_update(&s, buf, got);
    }
    free(buf);
    if (ok) sha256_final(&s, out);
    return ok;
}

static bool sid_matches_any(PSID sid, const PSID *trusted, int n)
{
    for (int i = 0; i < n; i++)
        if (trusted[i] && EqualSid(sid, trusted[i])) return true;
    return false;
}

/* The directory a LocalSystem binary lives in must be modifiable only by SYSTEM,
 * Administrators and TrustedInstaller: owner must be one of them and no other trustee may
 * hold an allow ACE with any write/delete/ACL/owner right. A NULL DACL (everyone) fails. */
static bool dir_is_admin_only(const wchar_t *dir)
{
    BYTE b_sys[SECURITY_MAX_SID_SIZE], b_adm[SECURITY_MAX_SID_SIZE], b_own[SECURITY_MAX_SID_SIZE];
    DWORD l1 = sizeof(b_sys), l2 = sizeof(b_adm), l3 = sizeof(b_own);
    if (!CreateWellKnownSid(WinLocalSystemSid, NULL, b_sys, &l1) ||
        !CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, b_adm, &l2) ||
        !CreateWellKnownSid(WinCreatorOwnerSid, NULL, b_own, &l3)) return false;
    PSID ti = NULL;
    if (!ConvertStringSidToSidW(L"S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464", &ti)) return false;
    PSID trusted[4] = { b_sys, b_adm, ti, b_own };

    PSID owner = NULL;
    PACL dacl = NULL;
    PSECURITY_DESCRIPTOR sd = NULL;
    bool ok = false;
    if (GetNamedSecurityInfoW(dir, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                              &owner, NULL, &dacl, NULL, &sd) == ERROR_SUCCESS &&
        owner && dacl && sid_matches_any(owner, trusted, 3)) {
        ok = true;
        for (DWORD i = 0; i < dacl->AceCount && ok; i++) {
            ACE_HEADER *ah = NULL;
            if (!GetAce(dacl, i, (LPVOID *)&ah)) { ok = false; break; }
            if (ah->AceType == ACCESS_ALLOWED_ACE_TYPE || ah->AceType == ACCESS_ALLOWED_CALLBACK_ACE_TYPE) {
                ACCESS_ALLOWED_ACE *ace = (ACCESS_ALLOWED_ACE *)ah;
                if (svc_acl_mask_is_write(ace->Mask) && !sid_matches_any((PSID)&ace->SidStart, trusted, 4))
                    ok = false;
            } else if (ah->AceType == ACCESS_ALLOWED_OBJECT_ACE_TYPE ||
                       ah->AceType == ACCESS_ALLOWED_CALLBACK_OBJECT_ACE_TYPE) {
                ok = false;   /* not expected on a directory; don't try to interpret it */
            }
        }
    }
    if (sd) LocalFree(sd);
    LocalFree(ti);
    return ok;
}

/* ---- install / uninstall --------------------------------------------------- */

#define SVC_ERR_NO_HASH   ERROR_NOT_SUPPORTED     /* this fren.exe has no embedded service hash */
#define SVC_ERR_BAD_HASH  ERROR_FILE_CORRUPT      /* fren_svc.exe doesn't match the embedded hash */
#define SVC_ERR_BAD_DIR   ERROR_INVALID_ACL       /* install directory is writable by non-admins */

static DWORD do_install(void)
{
    /* Fail closed on builds that couldn't embed a hash (the CMake step always does). */
    if (strlen(FREN_SVC_SHA256) != 64) return SVC_ERR_NO_HASH;

    wchar_t src[MAX_PATH], dir[MAX_PATH], exe[MAX_PATH];
    if (!exe_dir_file(SVC_EXE_NAME, src, MAX_PATH) || !install_paths(dir, exe)) return ERROR_BAD_PATHNAME;

    /* One handle for verify AND copy, opened so nobody can write to the file meanwhile
     * (FILE_SHARE_READ only): what was hashed is exactly what is copied. */
    HANDLE hs = CreateFileW(src, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hs == INVALID_HANDLE_VALUE) return GetLastError();

    DWORD err = ERROR_SUCCESS;
    uint8_t digest[32];
    HANDLE hd = INVALID_HANDLE_VALUE;
    SC_HANDLE scm = NULL, svc = NULL;
    bool dest_created = false;

    if (!hash_handle(hs, digest)) { err = GetLastError(); goto cleanup; }
    if (!sha256_matches_hex(digest, FREN_SVC_SHA256)) { err = SVC_ERR_BAD_HASH; goto cleanup; }

    scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE);
    if (!scm) { err = GetLastError(); goto cleanup; }
    SC_HANDLE probe = OpenServiceW(scm, SVC_SERVICE_NAME, SERVICE_QUERY_STATUS);
    if (probe) { CloseServiceHandle(probe); err = ERROR_SERVICE_EXISTS; goto cleanup; }

    if (!CreateDirectoryW(dir, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) { err = GetLastError(); goto cleanup; }
    if (!dir_is_admin_only(dir)) { err = SVC_ERR_BAD_DIR; goto cleanup; }

    hd = CreateFileW(exe, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hd == INVALID_HANDLE_VALUE) { err = GetLastError(); goto cleanup; }
    dest_created = true;
    uint8_t copied[32];
    if (!copy_and_hash(hs, hd, copied)) { err = GetLastError(); goto cleanup; }
    CloseHandle(hd);
    hd = INVALID_HANDLE_VALUE;
    if (memcmp(copied, digest, 32) != 0) { err = SVC_ERR_BAD_HASH; goto cleanup; }

    /* Re-verify what actually landed on disk, from a fresh read-only handle. */
    hd = CreateFileW(exe, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    uint8_t ondisk[32];
    if (hd == INVALID_HANDLE_VALUE) { err = GetLastError(); goto cleanup; }
    if (!hash_handle(hd, ondisk) || !sha256_matches_hex(ondisk, FREN_SVC_SHA256)) { err = SVC_ERR_BAD_HASH; goto cleanup; }
    CloseHandle(hd);
    hd = INVALID_HANDLE_VALUE;

    wchar_t cmd[MAX_PATH + 4];
    wcscpy(cmd, L"\"");
    wcscat(cmd, exe);
    wcscat(cmd, L"\"");
    svc = CreateServiceW(scm, SVC_SERVICE_NAME, L"fren file indexer", SERVICE_ALL_ACCESS,
                         SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL,
                         cmd, NULL, NULL, NULL, NULL /* LocalSystem */, NULL);
    if (!svc) { err = GetLastError(); goto cleanup; }
    dest_created = false;   /* the registered service now owns it */
    {
        SERVICE_DESCRIPTIONW d = { (LPWSTR)L"Indexes NTFS file names from the MFT/USN journal for fren's file search. Optional." };
        ChangeServiceConfig2W(svc, SERVICE_CONFIG_DESCRIPTION, &d);
        if (!StartServiceW(svc, 0, NULL) && GetLastError() != ERROR_SERVICE_ALREADY_RUNNING)
            err = GetLastError();
    }

cleanup:
    if (svc) CloseServiceHandle(svc);
    if (scm) CloseServiceHandle(scm);
    if (hd != INVALID_HANDLE_VALUE) CloseHandle(hd);
    CloseHandle(hs);
    if (dest_created) DeleteFileW(exe);   /* never leave an unverified or unregistered binary behind */
    return err;
}

static DWORD do_uninstall(void)
{
    wchar_t dir[MAX_PATH], exe[MAX_PATH];
    if (!install_paths(dir, exe)) return ERROR_BAD_PATHNAME;
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!scm) return GetLastError();
    DWORD err = ERROR_SUCCESS;
    SC_HANDLE svc = OpenServiceW(scm, SVC_SERVICE_NAME, SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE);
    if (!svc) {
        err = GetLastError();
    } else {
        SERVICE_STATUS st;
        if (ControlService(svc, SERVICE_CONTROL_STOP, &st)) {
            for (int i = 0; i < 100 && st.dwCurrentState != SERVICE_STOPPED; i++) {
                Sleep(100);
                if (!QueryServiceStatus(svc, &st)) break;
            }
        }
        if (!DeleteService(svc) && GetLastError() != ERROR_SERVICE_MARKED_FOR_DELETE) err = GetLastError();
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
    if (!err) {
        DeleteFileW(exe);          /* best effort: may linger until the service process has exited */
        RemoveDirectoryW(dir);
    }
    return err;
}

DWORD svc_install_do(bool install)
{
    return install ? do_install() : do_uninstall();
}

static const wchar_t *error_text(DWORD err, bool install)
{
    if (err == SVC_ERR_NO_HASH)
        return L"This build of fren has no embedded hash of fren_svc.exe, so it refuses to install a "
               L"LocalSystem service from it. Rebuild with the full CMake build.";
    if (err == SVC_ERR_BAD_HASH)
        return L"fren_svc.exe next to fren.exe does not match the version this fren was built with. "
               L"Nothing was installed.";
    if (err == SVC_ERR_BAD_DIR)
        return L"The install folder under Program Files can be modified by non-administrators, so "
               L"nothing was installed.";
    return install ? L"The service could not be installed." : L"The service could not be removed.";
}

bool svc_install_handle_cmdline(const wchar_t *cmdline, int *exit_code)
{
    if (!cmdline) return false;
    while (*cmdline == L' ' || *cmdline == L'\t') cmdline++;
    size_t n = wcslen(cmdline);
    while (n > 0 && (cmdline[n - 1] == L' ' || cmdline[n - 1] == L'\t')) n--;

    struct { const wchar_t *arg; int mode; } t[] = {
        { SVC_ARG_INSTALL, 1 }, { SVC_ARG_UNINSTALL, 2 },
        { SVC_ARG_DO_INSTALL, 3 }, { SVC_ARG_DO_UNINSTALL, 4 },
    };
    int mode = 0;
    for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++)
        if (n == wcslen(t[i].arg) && _wcsnicmp(cmdline, t[i].arg, n) == 0) mode = t[i].mode;
    if (!mode) return false;

    if (mode <= 2) {
        /* User-facing: ask for elevation, then report. Nothing else happens in this process. */
        DWORD code = 1;
        bool launched = svc_install_request_elevated(mode == 1, true, &code);
        if (!launched)
            MessageBoxW(NULL, L"Administrator permission was not granted, so nothing was changed.",
                        L"fren service", MB_OK | MB_ICONINFORMATION);
        *exit_code = launched ? (int)code : 1;
        return true;
    }

    /* Elevated worker: don't run from (or search DLLs in) whatever directory we were started in. */
    wchar_t sysdir[MAX_PATH];
    if (GetSystemDirectoryW(sysdir, MAX_PATH)) SetCurrentDirectoryW(sysdir);

    DWORD err = svc_install_do(mode == 3);
    if (err == ERROR_SUCCESS) {
        MessageBoxW(NULL, mode == 3 ? L"The fren indexing service is installed and running."
                                    : L"The fren indexing service was removed.",
                    L"fren service", MB_OK | MB_ICONINFORMATION);
    } else {
        wchar_t msg[400];
        _snwprintf(msg, 399, L"%s (Windows error %lu).", error_text(err, mode == 3), (unsigned long)err);
        msg[399] = L'\0';
        MessageBoxW(NULL, msg, L"fren service", MB_OK | MB_ICONWARNING);
    }
    *exit_code = (int)err;
    return true;
}
