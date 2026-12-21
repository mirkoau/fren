//! fren_svc.exe. Everything is in the library; see lib.rs.
//!
//! Panic policy: any panic aborts the process. Unwinding could leave a dead volume thread
//! behind a service that still reports RUNNING, or run cleanup on a thread that is
//! impersonating a client. An abort ends all impersonation with the process, the SCM records
//! the crash, and fren falls back to its own index. The release profile says panic = "abort"
//! too; the hook makes it hold for every profile and logs where it happened.
#![forbid(unsafe_code)]

use fren_svc_core::{service, win::debug_log};
use std::process::ExitCode;

fn main() -> ExitCode {
    std::panic::set_hook(Box::new(|info| {
        debug_log(&format!("aborting: {info}"));
        std::process::abort();
    }));
    if service::run() {
        return ExitCode::SUCCESS;
    }
    eprintln!("fren_svc is a Windows service and cannot be run directly.\nInstall it with: fren.exe --install-service");
    ExitCode::FAILURE
}
