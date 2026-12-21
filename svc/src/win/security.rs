//! SIDs, the pipe's security descriptor, and client impersonation.

use super::{own, pipe::PipeServer, wide_z};
use crate::policy::{ELEVATION_TYPE_LIMITED, TokenFacts};
use std::ffi::c_void;
use std::marker::PhantomData;
use std::os::windows::io::{AsRawHandle, OwnedHandle};
use std::ptr::{addr_of, null_mut};
use windows_sys::Win32::Foundation::{HANDLE, LocalFree};
use windows_sys::Win32::Security::Authorization::{
    ConvertSidToStringSidW, ConvertStringSecurityDescriptorToSecurityDescriptorW, SDDL_REVISION_1,
};
use windows_sys::Win32::Security::{
    CopySid, CreateWellKnownSid, EqualSid, GetLengthSid, GetTokenInformation, PSID, RevertToSelf, SECURITY_ATTRIBUTES,
    SECURITY_MAX_SID_SIZE, SID_AND_ATTRIBUTES, TOKEN_ELEVATION, TOKEN_GROUPS, TOKEN_INFORMATION_CLASS, TOKEN_QUERY,
    TOKEN_USER, TokenElevation, TokenElevationType, TokenGroups, TokenUser, WinBuiltinAdministratorsSid,
};
use windows_sys::Win32::Storage::FileSystem::{GetFileAttributesW, INVALID_FILE_ATTRIBUTES};
use windows_sys::Win32::System::Threading::{GetCurrentThread, OpenThreadToken};

/// Memory a Win32 call allocated with LocalAlloc.
struct LocalMem(*mut c_void);

impl Drop for LocalMem {
    fn drop(&mut self) {
        // SAFETY: allocated by LocalAlloc inside the API that returned it, and owned here.
        unsafe { LocalFree(self.0) };
    }
}

/// An owned copy of a SID (32-bit words, for alignment).
#[derive(Clone)]
pub struct Sid(Box<[u32]>);

impl Sid {
    /// # Safety
    /// `p` must point to a valid SID.
    unsafe fn copy(p: PSID) -> Option<Self> {
        // SAFETY: valid by contract.
        let len = unsafe { GetLengthSid(p) };
        let mut buf = vec![0u32; (len as usize).div_ceil(4)].into_boxed_slice();
        // SAFETY: `buf` holds at least `len` bytes and `p` is valid by contract.
        (unsafe { CopySid(len, buf.as_mut_ptr().cast(), p) } != 0).then_some(Self(buf))
    }

    fn administrators() -> Option<Self> {
        let mut buf = vec![0u32; (SECURITY_MAX_SID_SIZE as usize).div_ceil(4)].into_boxed_slice();
        let mut len = SECURITY_MAX_SID_SIZE;
        // SAFETY: `buf` holds `len` bytes; this well-known SID needs no domain.
        let ok = unsafe { CreateWellKnownSid(WinBuiltinAdministratorsSid, null_mut(), buf.as_mut_ptr().cast(), &mut len) };
        (ok != 0).then_some(Self(buf))
    }

    fn raw(&self) -> PSID {
        self.0.as_ptr().cast_mut().cast()
    }

    /// # Safety
    /// `p` must point to a valid SID.
    unsafe fn equals(&self, p: PSID) -> bool {
        // SAFETY: both are valid; EqualSid only reads.
        unsafe { EqualSid(self.raw(), p) != 0 }
    }

    /// `S-1-5-...`
    pub fn to_text(&self) -> Option<String> {
        let mut p = null_mut();
        // SAFETY: valid SID; on success `p` is a LocalAlloc'd string.
        if unsafe { ConvertSidToStringSidW(self.raw(), &mut p) } == 0 {
            return None;
        }
        let mem = LocalMem(p.cast());
        let mut units = Vec::new();
        // SAFETY: a NUL-terminated string; reading stops at the terminator.
        while let c @ 1.. = unsafe { *mem.0.cast::<u16>().add(units.len()) } {
            units.push(c);
        }
        String::from_utf16(&units).ok()
    }
}

/// A security descriptor for CreateNamedPipeW.
pub struct PipeSecurity(LocalMem);

// SAFETY: an immutable, self-contained heap block; nothing about it is thread-bound.
unsafe impl Send for PipeSecurity {}
// SAFETY: as above, and no method mutates it.
unsafe impl Sync for PipeSecurity {}

impl PipeSecurity {
    /// The production DACL: this user may read and write the pipe, SYSTEM has full control,
    /// nobody else gets anything, and nothing is inherited (P).
    /// 0x00120183 = READ_CONTROL | SYNCHRONIZE | FILE_READ_DATA | FILE_WRITE_DATA |
    /// FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES (for SetNamedPipeHandleState). It leaves
    /// out FILE_CREATE_PIPE_INSTANCE, so the user can't host instances of the pipe.
    pub fn for_user(sid_text: &str) -> Option<Self> {
        Self::from_sddl(&format!("D:P(A;;0x00120183;;;{sid_text})(A;;GA;;;SY)"))
    }

    pub(super) fn from_sddl(sddl: &str) -> Option<Self> {
        let w = wide_z(sddl);
        let mut sd = null_mut();
        // SAFETY: NUL-terminated input; on success `sd` is LocalAlloc'd and owned below.
        let ok = unsafe { ConvertStringSecurityDescriptorToSecurityDescriptorW(w.as_ptr(), SDDL_REVISION_1, &mut sd, null_mut()) };
        (ok != 0).then(|| Self(LocalMem(sd)))
    }

    /// Valid while `self` is. Handles made with it aren't inheritable.
    pub(super) fn attributes(&self) -> SECURITY_ATTRIBUTES {
        SECURITY_ATTRIBUTES {
            nLength: size_of::<SECURITY_ATTRIBUTES>() as u32,
            lpSecurityDescriptor: self.0.0,
            bInheritHandle: 0,
        }
    }
}

/// One fixed-size token fact.
///
/// # Safety
/// `T` must be the plain-data type GetTokenInformation documents for `class`.
unsafe fn token_value<T: Copy + Default>(tok: &OwnedHandle, class: TOKEN_INFORMATION_CLASS) -> Option<T> {
    let mut v = T::default();
    let mut got = 0;
    let size = size_of::<T>() as u32;
    // SAFETY: `v` is `size` writable bytes of the type documented for `class`.
    let ok = unsafe { GetTokenInformation(tok.as_raw_handle(), class, (&raw mut v).cast(), size, &mut got) };
    (ok != 0).then_some(v)
}

/// The user a token belongs to.
pub(super) fn token_user(tok: &OwnedHandle) -> Option<Sid> {
    let mut buf = [0u64; (size_of::<TOKEN_USER>() + SECURITY_MAX_SID_SIZE as usize).div_ceil(8)];
    let size = size_of_val(&buf) as u32;
    let mut got = 0;
    // SAFETY: `buf` is `size` writable bytes, aligned for TOKEN_USER, large enough for any SID.
    if unsafe { GetTokenInformation(tok.as_raw_handle(), TokenUser, buf.as_mut_ptr().cast(), size, &mut got) } == 0 {
        return None;
    }
    // SAFETY: on success the buffer starts with a TOKEN_USER.
    let user = unsafe { buf.as_ptr().cast::<TOKEN_USER>().read() };
    // SAFETY: its SID pointer refers to a valid SID inside `buf`, which is still alive.
    unsafe { Sid::copy(user.User.Sid) }
}

/// Attributes of BUILTIN\Administrators in the token. Err if the groups can't be read.
fn admin_group_attrs(tok: &OwnedHandle) -> Result<Option<u32>, ()> {
    let admins = Sid::administrators().ok_or(())?;
    let mut need = 0;
    // SAFETY: size query with no buffer.
    unsafe { GetTokenInformation(tok.as_raw_handle(), TokenGroups, null_mut(), 0, &mut need) };
    if need < size_of::<TOKEN_GROUPS>() as u32 || need > 64 * 1024 {
        return Err(());
    }
    let mut buf = vec![0u64; (need as usize).div_ceil(8)];
    // SAFETY: `buf` is at least `need` writable bytes, aligned for TOKEN_GROUPS.
    if unsafe { GetTokenInformation(tok.as_raw_handle(), TokenGroups, buf.as_mut_ptr().cast(), need, &mut need) } == 0 {
        return Err(());
    }
    let g = buf.as_ptr().cast::<TOKEN_GROUPS>();
    // SAFETY: on success the buffer starts with a TOKEN_GROUPS.
    let count = unsafe { (*g).GroupCount } as usize;
    // SAFETY: only computes the address of the trailing array inside `buf`.
    let first = unsafe { addr_of!((*g).Groups) }.cast::<SID_AND_ATTRIBUTES>();
    for i in 0..count {
        // SAFETY: the API wrote `count` entries after the header.
        let e = unsafe { first.add(i).read() };
        // SAFETY: each entry's SID is a valid SID inside `buf`.
        if unsafe { admins.equals(e.Sid) } {
            return Ok(Some(e.Attributes));
        }
    }
    Ok(None)
}

/// RevertToSelf failed: this thread may still carry the client's token. It must do nothing
/// further on anyone's behalf and exit.
#[must_use]
#[derive(Debug)]
pub struct Tainted;

#[derive(Debug)]
pub enum ImpersonateError {
    /// Not impersonating: no usable token, or not the user this pipe belongs to.
    NotVerified,
    Tainted,
}

/// Proof that this thread currently runs as the pipe's verified client. End it with
/// `revert`. If it is dropped any other way it still reverts, and a failure there kills the
/// process: no code path continues as SYSTEM-that-might-be-the-client.
pub struct Impersonation {
    token: Option<OwnedHandle>,
    /// Impersonation belongs to the thread, so this must not leave it.
    not_send: PhantomData<*const ()>,
}

fn revert_to_self() -> Result<(), Tainted> {
    // SAFETY: no preconditions; the result is checked.
    if unsafe { RevertToSelf() } != 0 { Ok(()) } else { Err(Tainted) }
}

impl Impersonation {
    /// Impersonates the client whose request was last read from `pipe`, and checks that it is
    /// `expected`.
    pub fn begin(pipe: &PipeServer, expected: &Sid) -> Result<Self, ImpersonateError> {
        pipe.impersonate_client().map_err(|_| ImpersonateError::NotVerified)?;
        // From here on every exit reverts, through `revert` or `Drop`.
        let mut me = Self { token: None, not_send: PhantomData };
        let mut h: HANDLE = null_mut();
        // SAFETY: `h` receives a token handle that `own` takes over. Opened as the service
        // itself (OpenAsSelf), since the client may not be allowed to open its own token.
        let tok = unsafe {
            let ok = OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, 1, &mut h);
            own(if ok != 0 { h } else { null_mut() })
        };
        let verified = tok.ok().filter(|t| {
            // SAFETY: `expected` always holds a valid SID.
            token_user(t).is_some_and(|u| unsafe { u.equals(expected.raw()) })
        });
        match verified {
            Some(t) => {
                me.token = Some(t);
                Ok(me)
            }
            None => match me.revert() {
                Ok(()) => Err(ImpersonateError::NotVerified),
                Err(Tainted) => Err(ImpersonateError::Tainted),
            },
        }
    }

    /// Whether the client can read the file's attributes, i.e. may learn that it exists.
    /// Contents are never opened. `path` is passed as `\\?\path`, so no normalization can
    /// turn it into another file. `buf` is scratch space.
    pub fn can_see(&self, path: &[u16], buf: &mut Vec<u16>) -> bool {
        const PREFIX: [u16; 4] = [b'\\' as u16, b'\\' as u16, b'?' as u16, b'\\' as u16];
        if path.contains(&0) {
            return false;
        }
        buf.clear();
        buf.extend(PREFIX);
        buf.extend(path);
        buf.push(0);
        // SAFETY: NUL-terminated and alive for the call.
        unsafe { GetFileAttributesW(buf.as_ptr()) != INVALID_FILE_ATTRIBUTES }
    }

    /// What policy.rs needs to know about the client. Unreadable facts count against it.
    pub fn token_facts(&self) -> TokenFacts {
        let deny = TokenFacts { admin_attrs: None, elevation_type: ELEVATION_TYPE_LIMITED, elevated: false };
        let Some(tok) = &self.token else { return deny };
        // SAFETY: TokenElevation yields a TOKEN_ELEVATION.
        let elevation = unsafe { token_value::<TOKEN_ELEVATION>(tok, TokenElevation) };
        // SAFETY: TokenElevationType yields a TOKEN_ELEVATION_TYPE, an i32.
        let kind = unsafe { token_value::<i32>(tok, TokenElevationType) };
        match (elevation, kind, admin_group_attrs(tok)) {
            (Some(e), Some(elevation_type), Ok(admin_attrs)) => {
                TokenFacts { admin_attrs, elevation_type, elevated: e.TokenIsElevated != 0 }
            }
            _ => deny,
        }
    }

    pub fn revert(self) -> Result<(), Tainted> {
        let mut me = std::mem::ManuallyDrop::new(self); // Drop must not revert a second time
        me.token = None;
        revert_to_self()
    }
}

impl Drop for Impersonation {
    fn drop(&mut self) {
        if revert_to_self().is_err() {
            std::process::abort();
        }
    }
}

#[cfg(test)]
pub mod test_support {
    use super::*;
    use windows_sys::Win32::Foundation::GENERIC_ALL;
    use windows_sys::Win32::Security::Authorization::{ConvertSecurityDescriptorToStringSecurityDescriptorW, GetSecurityInfo, SE_KERNEL_OBJECT};
    use windows_sys::Win32::Security::{DACL_SECURITY_INFORMATION, WinWorldSid};
    use windows_sys::Win32::System::Threading::{GetCurrentProcess, OpenProcessToken};

    const _: () = assert!(GENERIC_ALL == 0x1000_0000);

    pub fn my_token() -> OwnedHandle {
        let mut h = null_mut();
        // SAFETY: `h` receives a token handle that `own` takes over.
        unsafe {
            assert_ne!(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &mut h), 0);
            own(h).unwrap()
        }
    }
    /// This process's own facts, read the way a client's are.
    pub fn my_facts() -> TokenFacts {
        let me = std::mem::ManuallyDrop::new(Impersonation { token: Some(my_token()), not_send: PhantomData });
        me.token_facts()
    }
    pub fn my_sid() -> Sid {
        token_user(&my_token()).unwrap()
    }
    pub fn everyone() -> Sid {
        let mut buf = vec![0u32; 17].into_boxed_slice();
        let mut len = 68;
        // SAFETY: `buf` holds `len` bytes.
        assert_ne!(unsafe { CreateWellKnownSid(WinWorldSid, null_mut(), buf.as_mut_ptr().cast(), &mut len) }, 0);
        Sid(buf)
    }
    /// Lets an ordinary process host several instances, which only SYSTEM may do under the
    /// production DACL.
    pub fn owner_only(sid_text: &str) -> PipeSecurity {
        PipeSecurity::from_sddl(&format!("D:P(A;;GA;;;{sid_text})")).unwrap()
    }
    /// The DACL Windows actually attached to an open object.
    pub fn dacl_of(p: &PipeServer) -> String {
        let h = p.raw();
        let mut sd = null_mut();
        // SAFETY: open handle with READ_CONTROL; `sd` becomes a LocalAlloc'd descriptor.
        let rc = unsafe { GetSecurityInfo(h, SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION, null_mut(), null_mut(), null_mut(), null_mut(), &mut sd) };
        assert_eq!(rc, 0);
        let sd = LocalMem(sd);
        let (mut p, mut len) = (null_mut(), 0);
        // SAFETY: valid descriptor; `p` becomes a LocalAlloc'd string of `len` units.
        assert_ne!(unsafe { ConvertSecurityDescriptorToStringSecurityDescriptorW(sd.0, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &mut p, &mut len) }, 0);
        let s = LocalMem(p.cast());
        // SAFETY: `len` units were written.
        let units = unsafe { std::slice::from_raw_parts(s.0.cast::<u16>(), len as usize) };
        String::from_utf16_lossy(units).trim_end_matches('\0').into()
    }
    /// True if this thread carries an impersonation token.
    pub fn is_impersonating() -> bool {
        let mut h = null_mut();
        // SAFETY: `h` receives a token handle that `own` takes over.
        unsafe { OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, 1, &mut h) != 0 && own(h).is_ok() }
    }
}
