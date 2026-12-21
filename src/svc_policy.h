#ifndef FREN_SVC_POLICY_H
#define FREN_SVC_POLICY_H

#include <stdint.h>
#include <stdbool.h>

/* Pure decision helper for the service installer, kept free of Win32 calls so it is
 * unit-tested. (The service's own policy is in svc/src/policy.rs.) */

/* Does an allow-ACE access mask let its trustee modify a directory (add/replace files,
 * delete, change ACL/owner)? Used to require the install directory to be admin-only. */
bool svc_acl_mask_is_write(uint32_t mask);

#endif
