#ifndef FREN_SVC_CLIENT_H
#define FREN_SVC_CLIENT_H

#include <windows.h>
#include <stdbool.h>
#include "svc_proto.h"

/* fren.exe's side of the optional fren_svc pipe. Everything here is fail-soft: any
 * problem (service absent, wrong server, malformed reply, timeout) just means "not
 * available" and the caller falls back to fren's own file index. */

typedef struct SvcStatusInfo {
    bool      installed;      /* service registered with the SCM */
    bool      reachable;      /* pipe answered a STATUS request */
    int       n;
    SvcVolume vol[SVC_MAX_VOLUMES];
    int       last_create;    /* last CREATE_JOURNAL reply code (SVC_CREATE_*), -1 = none yet */
} SvcStatusInfo;

/* Cheap check: does this user's pipe exist right now? (No connection is made.) */
bool svc_client_pipe_exists(void);

/* Sends QUERY and returns the number of rows (<= max, <= SVC_MAX_ROWS), or -1 when the
 * service is unavailable, isn't the genuine installed service, replied badly, or
 * *gen_ptr stopped matching `gen` (superseded query). Rows come back already filtered to
 * what this user may access. */
int svc_client_query(const wchar_t *query, uint32_t ui_gen, SvcRow *rows, int max,
                     const volatile LONG *gen_ptr, LONG gen);

/* Non-blocking: returns the most recent status snapshot and, if it is older than ~2 s,
 * kicks a background refresh (SCM state + STATUS over the pipe). Safe from the UI thread. */
void svc_client_status_get(SvcStatusInfo *out);

/* Sends one explicit CREATE_JOURNAL request on a background thread. Only call this
 * after the user confirmed the action. The reply code lands in SvcStatusInfo.last_create. */
void svc_client_create_journal_async(wchar_t letter);

#endif
