//! Who is logged on.

use super::own;
use super::security::{Sid, token_user};
use std::ptr::null_mut;
use windows_sys::Win32::System::RemoteDesktop::{
    WTS_CURRENT_SERVER_HANDLE, WTS_SESSION_INFOW, WTSActive, WTSDisconnected, WTSEnumerateSessionsW, WTSFreeMemory,
    WTSQueryUserToken,
};

struct WtsMem(*mut WTS_SESSION_INFOW);

impl Drop for WtsMem {
    fn drop(&mut self) {
        // SAFETY: allocated by WTSEnumerateSessionsW and owned here.
        unsafe { WTSFreeMemory(self.0.cast()) };
    }
}

/// Users with an active or disconnected session (one entry per session). Reading their
/// tokens needs SYSTEM; for anyone else this is empty.
pub fn logged_on_users() -> Vec<Sid> {
    let mut p = null_mut();
    let mut count = 0;
    // SAFETY: on success `p` is an array of `count` entries, owned below.
    if unsafe { WTSEnumerateSessionsW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &mut p, &mut count) } == 0 {
        return Vec::new();
    }
    let mem = WtsMem(p);
    let mut users = Vec::new();
    for i in 0..count as usize {
        // SAFETY: `i` is within the array.
        let s = unsafe { mem.0.add(i).read() };
        if s.State != WTSActive && s.State != WTSDisconnected {
            continue;
        }
        let mut h = null_mut();
        // SAFETY: `h` receives a token handle that `own` takes over.
        let tok = unsafe {
            let ok = WTSQueryUserToken(s.SessionId, &mut h);
            own(if ok != 0 { h } else { null_mut() })
        };
        users.extend(tok.ok().and_then(|t| token_user(&t)));
    }
    users
}
