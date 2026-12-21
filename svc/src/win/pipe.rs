//! The server end of a message-mode named pipe. Overlapped I/O, so that every wait also ends
//! when the service stops, but each call completes before it returns.

use super::security::PipeSecurity;
use super::{Event, Wait, last_error, own, wide_z};
use std::os::windows::io::{AsRawHandle, OwnedHandle};
use std::ptr::null_mut;
use std::time::Duration;
use windows_sys::Win32::Foundation::{ERROR_IO_PENDING, ERROR_NO_DATA, ERROR_PIPE_CONNECTED, HANDLE};
use windows_sys::Win32::Storage::FileSystem::{
    FILE_FLAG_FIRST_PIPE_INSTANCE, FILE_FLAG_OVERLAPPED, PIPE_ACCESS_DUPLEX, ReadFile, WriteFile,
};
use windows_sys::Win32::System::IO::{CancelIoEx, GetOverlappedResult, OVERLAPPED};
use windows_sys::Win32::System::Pipes::{
    ConnectNamedPipe, CreateNamedPipeW, DisconnectNamedPipe, ImpersonateNamedPipeClient, PIPE_READMODE_MESSAGE, PIPE_REJECT_REMOTE_CLIENTS,
    PIPE_TYPE_MESSAGE, PIPE_WAIT,
};

/// Pipe limits, fixed for all instances of a name.
#[derive(Clone, Copy)]
pub struct Limits {
    pub instances: u32,
    pub out_buf: usize,
    pub in_buf: usize,
}

pub struct PipeServer {
    pipe: OwnedHandle,
    /// Completion event of the one operation that can be in flight (they take `&mut self`).
    done: Event,
}

#[derive(Debug, PartialEq, Eq)]
pub enum Connect {
    Connected,
    Stopping,
    /// A client connected and left before we looked: `disconnect`, then connect again.
    ClientGone,
    Failed,
}

/// The operation failed, timed out, or the service is stopping.
#[derive(Debug, PartialEq, Eq)]
pub enum IoError {
    Interrupted,
    Os(u32),
}

impl PipeServer {
    /// `first`: fail if anyone already holds an instance of the name, so a pipe set up by
    /// someone else is never joined.
    pub fn create(name: &str, security: &PipeSecurity, first: bool, limits: Limits) -> Result<Self, u32> {
        let done = Event::new(true)?;
        let name = wide_z(name);
        let sa = security.attributes();
        let first = if first { FILE_FLAG_FIRST_PIPE_INSTANCE } else { 0 };
        // SAFETY: `name` is NUL-terminated and `sa` points to a descriptor owned by
        // `security`; both outlive the call. The handle is owned from here on.
        let pipe = unsafe {
            own(CreateNamedPipeW(
                name.as_ptr(),
                PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | first,
                PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                limits.instances,
                limits.out_buf as u32,
                limits.in_buf as u32,
                0,
                &sa,
            ))
        }?;
        Ok(Self { pipe, done })
    }

    /// Runs one overlapped operation to completion and returns its byte count. On timeout or
    /// stop it is cancelled, and the cancellation waited for: `OVERLAPPED` and the caller's
    /// buffer are never left to the kernel after this returns.
    fn run(&mut self, stop: &Event, limit: Option<Duration>, start: impl FnOnce(HANDLE, *mut OVERLAPPED) -> i32) -> Result<u32, IoError> {
        let h = self.pipe.as_raw_handle();
        let mut ov = OVERLAPPED { hEvent: self.done.raw(), ..Default::default() };
        let mut interrupted = false;
        // Starting an operation resets `done`.
        if start(h, &mut ov) == 0 {
            match last_error() {
                ERROR_IO_PENDING => {}
                e => return Err(IoError::Os(e)),
            }
            if stop.wait_either(&self.done, limit) != Wait::Second {
                interrupted = true;
                // SAFETY: `ov` is the operation just started on `h`.
                unsafe { CancelIoEx(h, &ov) };
            }
        }
        let mut n = 0;
        // SAFETY: same handle and OVERLAPPED; waits until the kernel is done with both.
        let ok = unsafe { GetOverlappedResult(h, &ov, &mut n, 1) };
        match (interrupted, ok) {
            (true, _) => Err(IoError::Interrupted),
            (false, 0) => Err(IoError::Os(last_error())),
            (false, _) => Ok(n),
        }
    }

    pub fn connect(&mut self, stop: &Event) -> Connect {
        // SAFETY: `run` keeps the OVERLAPPED alive until the operation completes.
        match self.run(stop, None, |h, ov| unsafe { ConnectNamedPipe(h, ov) }) {
            Ok(_) | Err(IoError::Os(ERROR_PIPE_CONNECTED)) => Connect::Connected,
            Err(IoError::Interrupted) => Connect::Stopping,
            Err(IoError::Os(ERROR_NO_DATA)) => Connect::ClientGone,
            Err(IoError::Os(_)) => Connect::Failed,
        }
    }

    /// One message. One that doesn't fit in `buf` is an error (ERROR_MORE_DATA).
    pub fn read(&mut self, stop: &Event, limit: Duration, buf: &mut [u8]) -> Result<usize, IoError> {
        let len = u32::try_from(buf.len()).unwrap_or(u32::MAX);
        let p = buf.as_mut_ptr();
        // SAFETY: `buf` is `len` writable bytes, borrowed until `run` says the read is over.
        let n = self.run(stop, Some(limit), |h, ov| unsafe { ReadFile(h, p, len, null_mut(), ov) })?;
        Ok(n as usize)
    }

    /// One message. True if all of it was accepted.
    pub fn write(&mut self, stop: &Event, limit: Duration, msg: &[u8]) -> bool {
        let Ok(len) = u32::try_from(msg.len()) else { return false };
        // SAFETY: `msg` is `len` readable bytes, borrowed until `run` says the write is over.
        self.run(stop, Some(limit), |h, ov| unsafe { WriteFile(h, msg.as_ptr(), len, null_mut(), ov) }) == Ok(len)
    }

    /// Drops the client, discarding anything it hasn't read. (Never FlushFileBuffers: a
    /// client that doesn't read could block that forever.)
    pub fn disconnect(&self) {
        // SAFETY: `self` keeps the handle open.
        unsafe { DisconnectNamedPipe(self.pipe.as_raw_handle()) };
    }

    /// Only for `Impersonation::begin`, which guarantees the way back.
    pub(super) fn impersonate_client(&self) -> Result<(), u32> {
        // SAFETY: `self` keeps the handle open.
        if unsafe { ImpersonateNamedPipeClient(self.pipe.as_raw_handle()) } != 0 { Ok(()) } else { Err(last_error()) }
    }

    #[cfg(test)]
    pub fn raw(&self) -> HANDLE {
        self.pipe.as_raw_handle()
    }
}
