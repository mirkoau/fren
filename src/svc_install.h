#ifndef FREN_SVC_INSTALL_H
#define FREN_SVC_INSTALL_H

#include <windows.h>
#include <stdbool.h>

/* Installing/removing the optional fren-indexer service. These change machine state, so
 * nothing here runs on its own: they are reached only from the explicit command-line
 * switches (--install-service / --uninstall-service) or the confirmed Settings buttons.
 *
 * Windows can't install a service without administrator rights, so the user-facing entry
 * points re-launch fren.exe elevated (UAC prompt) with an internal --do-* switch. */

#define SVC_ARG_INSTALL      L"--install-service"
#define SVC_ARG_UNINSTALL    L"--uninstall-service"
#define SVC_ARG_DO_INSTALL   L"--do-install-service"
#define SVC_ARG_DO_UNINSTALL L"--do-uninstall-service"

/* Shows the UAC prompt and runs `fren.exe --do-install-service` (or uninstall) elevated.
 * Returns false if the elevation was refused or couldn't start. When wait is true, blocks
 * (up to 60 s) for the elevated child and returns its exit code in *exit_code. */
bool svc_install_request_elevated(bool install, bool wait, DWORD *exit_code);

/* The elevated worker. Install: copies fren_svc.exe (next to fren.exe) into
 * %ProgramFiles%\fren - an administrator-only location, so a standard user can't swap the
 * binary a LocalSystem service runs - then registers it (LocalSystem, AUTO_START) and
 * starts it. Uninstall: stops and deletes the service and its copy.
 * Returns 0 on success or a Win32 error code. */
DWORD svc_install_do(bool install);

/* Handles the four switches above if `cmdline` is exactly one of them. Returns true when
 * it did (and stores the process exit code in *exit_code); false for a normal launch. */
bool svc_install_handle_cmdline(const wchar_t *cmdline, int *exit_code);

#endif
