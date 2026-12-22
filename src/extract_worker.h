#ifndef FREN_EXTRACT_WORKER_H
#define FREN_EXTRACT_WORKER_H

#include <stdbool.h>
#include <wchar.h>

/* The other end of extract_client: `fren.exe --extract-worker <pipe handle>`. `args` is the
 * command line without the program name. */
bool extract_worker_is_cmdline(const wchar_t *args);
int  extract_worker_main(const wchar_t *args);

#ifdef FREN_TESTS
/* Pretend formats that make the worker misbehave. */
enum { DOC_TEST_CRASH = 100, DOC_TEST_HANG, DOC_TEST_ALLOC,
       DOC_TEST_LIMITS };   /* the file holds a path; reports what the worker may do */
#endif

#endif
