#ifndef FREN_SVC_POLICY_H
#define FREN_SVC_POLICY_H

#include <stdint.h>
#include <stdbool.h>

/* Pure decision helpers for the service's security checks, kept free of Win32 calls so
 * the attribute/mask logic is unit-tested. Constants mirror winnt.h. */

#define SVCP_GROUP_ENABLED        0x00000004u   /* SE_GROUP_ENABLED */
#define SVCP_GROUP_DENY_ONLY      0x00000010u   /* SE_GROUP_USE_FOR_DENY_ONLY */
#define SVCP_ELEVATION_LIMITED    3             /* TokenElevationTypeLimited */

/* A group in a token counts as held only if enabled and not deny-only. (A UAC-filtered
 * administrator token lists Administrators as deny-only: that is NOT admin.) */
bool svc_group_attrs_active(uint32_t attrs);

/* May a client with this token ask the service to create a USN journal? Needs the
 * Administrators SID present with active attributes AND an elevated, non-limited token. */
bool svc_token_may_create_journal(bool admin_sid_present, uint32_t admin_attrs,
                                  int elevation_type, bool token_is_elevated);

/* Does an allow-ACE access mask let its trustee modify a directory (add/replace files,
 * delete, change ACL/owner)? Used to require the install directory to be admin-only. */
bool svc_acl_mask_is_write(uint32_t mask);

#endif
