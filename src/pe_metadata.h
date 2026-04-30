#ifndef FREN_PE_METADATA_H
#define FREN_PE_METADATA_H

#include <windows.h>

/* Reads CompanyName and FileDescription from the PE version resource.
   On success, writes NUL-terminated strings to `company` and `desc`.
   If a field is missing or the file has no version info, the
   corresponding buffer is set to an empty string.
   `company_len` / `desc_len` are the output capacities in wchar_t
   (including space for the terminator). */
void extract_pe_metadata(const wchar_t *exe_path,
                         wchar_t *company, int company_len,
                         wchar_t *desc,    int desc_len);

#endif
