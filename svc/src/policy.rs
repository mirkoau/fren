//! Who may ask for a USN journal, free of Win32 calls so it can be unit-tested. The service
//! half of svc_policy.c (fren.exe's installer keeps the C file for its ACL check).
#![forbid(unsafe_code)]

const SE_GROUP_ENABLED: u32 = 0x4;
const SE_GROUP_USE_FOR_DENY_ONLY: u32 = 0x10;
pub const ELEVATION_TYPE_LIMITED: i32 = 3;

/// The facts about a client's token that the decision needs.
#[derive(Clone, Copy, Debug)]
pub struct TokenFacts {
    /// Attributes of BUILTIN\Administrators in the token, if it is listed at all.
    pub admin_attrs: Option<u32>,
    pub elevation_type: i32,
    pub elevated: bool,
}

/// A UAC-filtered administrator lists the group as deny-only: that is not holding it.
fn group_active(attrs: u32) -> bool {
    attrs & SE_GROUP_ENABLED != 0 && attrs & SE_GROUP_USE_FOR_DENY_ONLY == 0
}

pub fn may_create_journal(t: TokenFacts) -> bool {
    t.admin_attrs.is_some_and(group_active) && t.elevated && t.elevation_type != ELEVATION_TYPE_LIMITED
}

#[cfg(test)]
mod tests {
    use super::*;

    fn may(admin_attrs: Option<u32>, elevation_type: i32, elevated: bool) -> bool {
        may_create_journal(TokenFacts { admin_attrs, elevation_type, elevated })
    }

    #[test]
    fn group_attributes() {
        assert!(group_active(0x7), "mandatory | default | enabled");
        assert!(!group_active(0x10), "deny-only");
        assert!(!group_active(0x14), "enabled + deny-only (UAC filtered)");
        assert!(!group_active(0x3), "disabled");
    }

    #[test]
    fn only_elevated_administrators() {
        assert!(may(Some(0x7), 2, true), "elevated full token");
        assert!(may(Some(0x7), 1, true), "no split token (UAC off)");
        assert!(!may(Some(0x14), 3, false), "UAC-filtered admin");
        assert!(!may(Some(0x7), 3, false), "limited token");
        assert!(!may(Some(0x7), 2, false), "not elevated");
        assert!(!may(Some(0x7), 3, true), "limited type even if flagged elevated");
        assert!(!may(None, 2, true), "no Administrators SID");
        assert!(!may(Some(0x3), 2, true), "Administrators disabled");
    }
}
