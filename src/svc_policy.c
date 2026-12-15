#include "svc_policy.h"

bool svc_group_attrs_active(uint32_t attrs)
{
    return (attrs & SVCP_GROUP_ENABLED) != 0 && (attrs & SVCP_GROUP_DENY_ONLY) == 0;
}

bool svc_token_may_create_journal(bool admin_sid_present, uint32_t admin_attrs,
                                  int elevation_type, bool token_is_elevated)
{
    return admin_sid_present && svc_group_attrs_active(admin_attrs) &&
           token_is_elevated && elevation_type != SVCP_ELEVATION_LIMITED;
}

bool svc_acl_mask_is_write(uint32_t mask)
{
    /* FILE_WRITE_DATA/ADD_FILE 0x2, FILE_APPEND_DATA/ADD_SUBDIRECTORY 0x4, FILE_DELETE_CHILD 0x40,
     * DELETE 0x10000, WRITE_DAC 0x40000, WRITE_OWNER 0x80000, GENERIC_WRITE 0x40000000,
     * GENERIC_ALL 0x10000000. */
    const uint32_t write_bits = 0x2u | 0x4u | 0x40u | 0x10000u | 0x40000u | 0x80000u |
                                0x40000000u | 0x10000000u;
    return (mask & write_bits) != 0;
}
