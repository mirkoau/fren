#ifndef FREN_LNK_PARSE_H
#define FREN_LNK_PARSE_H

#include <stdbool.h>
#include <stddef.h>
#include <wchar.h>

/* Squirrel-installed apps (Discord, GitHub Desktop, classic Slack/Teams,
   Atom) ship a Start Menu .lnk whose target is `Update.exe` and whose
   arguments contain `--processStart <App>.exe` (or `--processStartAndWait`,
   etc.). The .lnk's working directory points at the versioned `app-X.Y.Z`
   subdir where the real exe lives.

   Searches `args` for the first whitespace-separated token whose name ends
   in `.exe` (case-insensitive, surrounding quotes stripped) and joins it
   with `workdir` to produce a candidate exe path in `out`. Returns true
   on success; the caller is responsible for verifying the path exists on
   disk (e.g. via PathFileExistsW). On failure `out` is left at "".

   The parser is intentionally conservative: bare `.exe` filenames only,
   no path separators inside the token. */
bool lnk_parse_arg_exe(const wchar_t *args,
                       const wchar_t *workdir,
                       wchar_t *out, size_t out_cap);

/* Alternate match key for a shortcut: the target exe's base name without the
   extension ("Code" for ...\Code.exe). Written to `out` only when `exe_path`
   ends in .exe and the base name differs (case-insensitively) from
   `display_name`; otherwise `out` is "". Returns true iff `out` is non-empty. */
bool lnk_alt_name(const wchar_t *exe_path, const wchar_t *display_name,
                  wchar_t *out, size_t out_cap);

#endif
