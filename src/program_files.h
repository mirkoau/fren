#ifndef FREN_PROGRAM_FILES_H
#define FREN_PROGRAM_FILES_H

#include <windows.h>
#include <stdbool.h>
#include "segments.h"

struct DedupSet;

/* Pure: decides whether a candidate Program Files .exe represents a
   user-facing app worth indexing. Filters by extension, size, filename
   blacklist, ancestor-path blacklist, Steam exclusion, and FileDescription
   presence. `description` may be NULL (treated as empty). */
bool program_files_should_include(const wchar_t *full_path,
                                  ULONGLONG file_size,
                                  const wchar_t *company,
                                  const wchar_t *description);

/* Walks Program Files, Program Files (x86), and %LocalAppData%\Programs
   (depth 2), applying the filter above. Appends surviving entries to idx. */
void program_files_scan(Segment *idx, struct DedupSet *dedup);

#endif
