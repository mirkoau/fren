#ifndef FREN_EXTRACT_CLIENT_H
#define FREN_EXTRACT_CLIENT_H

#include <windows.h>
#include "extract.h"

/* Runs document parsers in a separate process that can't write to the user's files: low
 * integrity, no privileges, one process, 512 MB, killed with fren. It starts on demand and
 * gets an open file, never a path. A client belongs to one thread. */

typedef struct ExtractClient ExtractClient;

ExtractClient *extract_client_create(void);
void extract_client_destroy(ExtractClient *c);
/* `file` must be readable. `cancel` (an event, may be NULL) abandons the file. The caller
 * frees `out`. EX_NOT_RUN says nothing about the file: try it again later. */
ExtractStatus extract_client_run(ExtractClient *c, DocFormat f, HANDLE file, uint64_t size,
                                 DWORD timeout_ms, HANDLE cancel, DocText *out);
void extract_client_idle(ExtractClient *c);          /* ends a worker unused for 30 s */
bool extract_client_paused(const ExtractClient *c);  /* for 10 minutes, after three crashes in a row */

#endif
