#include "svc_install.h"
#include "svc_proto.h"
#include <shlobj.h>
#include <shellapi.h>
#include <string.h>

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
    wchar_t self[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, self, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return false;

    SHELLEXECUTEINFOW sei = { .cbSize = sizeof(sei), .fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC,
                              .lpVerb = L"runas", .lpFile = self,
                              .lpParameters = install ? SVC_ARG_DO_INSTALL : SVC_ARG_DO_UNINSTALL,
                              .nShow = SW_HIDE };
    if (!ShellExecuteExW(&sei) || !sei.hProcess) return false;   /* e.g. UAC prompt declined */
    if (wait) {
        DWORD code = 1;
        if (WaitForSingleObject(sei.hProcess, 60000) == WAIT_OBJECT_0) GetExitCodeProcess(sei.hProcess, &code);
        if (exit_code) *exit_code = code;
    }
    CloseHandle(sei.hProcess);
    return true;
}

static DWORD do_install(void)
{
    wchar_t src[MAX_PATH], dir[MAX_PATH], exe[MAX_PATH];
    if (!exe_dir_file(SVC_EXE_NAME, src, MAX_PATH) || !install_paths(dir, exe)) return ERROR_BAD_PATHNAME;
    if (GetFileAttributesW(src) == INVALID_FILE_ATTRIBUTES) return ERROR_FILE_NOT_FOUND;

    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE);
    if (!scm) return GetLastError();
    SC_HANDLE probe = OpenServiceW(scm, SVC_SERVICE_NAME, SERVICE_QUERY_STATUS);
    if (probe) { CloseServiceHandle(probe); CloseServiceHandle(scm); return ERROR_SERVICE_EXISTS; }

    DWORD err = ERROR_SUCCESS;
    if (!CreateDirectoryW(dir, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) err = GetLastError();
    if (!err && !CopyFileW(src, exe, FALSE)) err = GetLastError();

    SC_HANDLE svc = NULL;
    if (!err) {
        wchar_t cmd[MAX_PATH + 4];
        wcscpy(cmd, L"\"");
        wcscat(cmd, exe);
        wcscat(cmd, L"\"");
        svc = CreateServiceW(scm, SVC_SERVICE_NAME, L"fren file indexer", SERVICE_ALL_ACCESS,
                             SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL,
                             cmd, NULL, NULL, NULL, NULL /* LocalSystem */, NULL);
        if (!svc) err = GetLastError();
    }
    if (svc) {
        SERVICE_DESCRIPTIONW d = { (LPWSTR)L"Indexes NTFS file names from the MFT/USN journal for fren's file search. Optional." };
        ChangeServiceConfig2W(svc, SERVICE_CONFIG_DESCRIPTION, &d);
        if (!StartServiceW(svc, 0, NULL) && GetLastError() != ERROR_SERVICE_ALREADY_RUNNING)
            err = GetLastError();
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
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
    DWORD err = svc_install_do(mode == 3);
    if (err == ERROR_SUCCESS) {
        MessageBoxW(NULL, mode == 3 ? L"The fren indexing service is installed and running."
                                    : L"The fren indexing service was removed.",
                    L"fren service", MB_OK | MB_ICONINFORMATION);
    } else {
        wchar_t msg[160];
        _snwprintf(msg, 159, L"The service could not be %s (Windows error %lu).",
                   mode == 3 ? L"installed" : L"removed", (unsigned long)err);
        msg[159] = L'\0';
        MessageBoxW(NULL, msg, L"fren service", MB_OK | MB_ICONWARNING);
    }
    *exit_code = (int)err;
    return true;
}
