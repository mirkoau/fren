//! The only module with `unsafe`: thin, safe wrappers over the Win32 calls the service
//! needs. Every handle, token, security descriptor and WTS buffer is owned by a type whose
//! `Drop` releases it. Policy and protocol decisions are made elsewhere.
#![allow(unsafe_code)]

pub mod nls;
pub mod pipe;
pub mod scm;
pub mod security;
pub mod sessions;
pub mod volume;

use std::os::windows::io::{AsRawHandle, FromRawHandle, OwnedHandle};
use std::ptr::null;
use std::time::Duration;
use windows_sys::Win32::Foundation::{GetLastError, HANDLE, INVALID_HANDLE_VALUE, WAIT_OBJECT_0};
use windows_sys::Win32::System::Diagnostics::Debug::OutputDebugStringW;
use windows_sys::Win32::System::Threading::{CreateEventW, INFINITE, SetEvent, WaitForMultipleObjects, WaitForSingleObject};

fn last_error() -> u32 {
    // SAFETY: no preconditions.
    unsafe { GetLastError() }
}

/// NUL-terminated copy for a Win32 string parameter.
fn wide_z(s: &str) -> Vec<u16> {
    s.encode_utf16().chain([0]).collect()
}

/// Takes ownership of a handle just returned by a Create*/Open* call; the call's error code
/// if it failed. Must be called right after it, before anything else can set the error.
///
/// # Safety
/// `h` must be null, INVALID_HANDLE_VALUE, or an open handle nothing else will close.
unsafe fn own(h: HANDLE) -> Result<OwnedHandle, u32> {
    if h.is_null() || h == INVALID_HANDLE_VALUE {
        return Err(last_error());
    }
    // SAFETY: valid and exclusively ours, by the caller's contract.
    Ok(unsafe { OwnedHandle::from_raw_handle(h) })
}

/// For OutputDebugString viewers; the service has no other log.
pub fn debug_log(msg: &str) {
    let w = wide_z(&format!("fren_svc: {msg}\n"));
    // SAFETY: `w` is NUL-terminated and outlives the call.
    unsafe { OutputDebugStringW(w.as_ptr()) }
}

fn millis(d: Duration) -> u32 {
    u32::try_from(d.as_millis()).unwrap_or(INFINITE - 1)
}

pub struct Event(OwnedHandle);

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Wait {
    First,
    Second,
    Timeout,
}

impl Event {
    /// Initially unset. `manual_reset`: stays set for every waiter once set.
    pub fn new(manual_reset: bool) -> Result<Self, u32> {
        // SAFETY: default security, no name; the handle is owned from here on.
        unsafe { own(CreateEventW(null(), i32::from(manual_reset), 0, null())) }.map(Self)
    }

    fn raw(&self) -> HANDLE {
        self.0.as_raw_handle()
    }

    pub fn set(&self) {
        // SAFETY: `self` keeps the handle open. Can't fail for a valid event.
        unsafe { SetEvent(self.raw()) };
    }

    pub fn is_set(&self) -> bool {
        self.wait(Duration::ZERO)
    }

    /// True if the event was set within `d`.
    pub fn wait(&self, d: Duration) -> bool {
        // SAFETY: `self` keeps the handle open.
        unsafe { WaitForSingleObject(self.raw(), millis(d)) == WAIT_OBJECT_0 }
    }

    /// Waits for `self` or `other`; `self` wins if both are set. None = forever.
    pub fn wait_either(&self, other: &Event, d: Option<Duration>) -> Wait {
        let handles = [self.raw(), other.raw()];
        // SAFETY: two handles, both kept open by the borrows.
        match unsafe { WaitForMultipleObjects(2, handles.as_ptr(), 0, d.map_or(INFINITE, millis)) } {
            WAIT_OBJECT_0 => Wait::First,
            1 => Wait::Second,
            _ => Wait::Timeout,
        }
    }
}
