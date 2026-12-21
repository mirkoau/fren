//! Service control manager plumbing.

use super::{Event, wide_z};
use std::ffi::c_void;
use std::ptr::{null, null_mut};
use std::sync::atomic::{AtomicPtr, Ordering};
use std::sync::{Arc, Mutex, OnceLock, PoisonError};
use windows_sys::Win32::Foundation::{ERROR_CALL_NOT_IMPLEMENTED, NO_ERROR};
use windows_sys::Win32::System::Services::{
    RegisterServiceCtrlHandlerExW, SERVICE_ACCEPT_SHUTDOWN, SERVICE_ACCEPT_STOP, SERVICE_CONTROL_INTERROGATE,
    SERVICE_CONTROL_SHUTDOWN, SERVICE_CONTROL_STOP, SERVICE_RUNNING, SERVICE_START_PENDING, SERVICE_STATUS,
    SERVICE_STOP_PENDING, SERVICE_STOPPED, SERVICE_TABLE_ENTRYW, SERVICE_WIN32_OWN_PROCESS, SetServiceStatus,
    StartServiceCtrlDispatcherW,
};

/// The one service in this process. Static because the SCM calls back into plain functions.
struct Service {
    name: Vec<u16>,
    body: fn(Arc<Event>, &dyn Fn()),
    status_handle: AtomicPtr<c_void>,
    status: Mutex<SERVICE_STATUS>,
    stop: OnceLock<Arc<Event>>,
}

static SERVICE: OnceLock<Service> = OnceLock::new();

impl Service {
    fn report(&self, state: u32, wait_hint: u32) {
        let mut s = self.status.lock().unwrap_or_else(PoisonError::into_inner);
        if s.dwCurrentState == SERVICE_STOPPED {
            return; // final: a late STOP control must not revive it
        }
        s.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
        s.dwCurrentState = state;
        s.dwControlsAccepted = if state == SERVICE_START_PENDING { 0 } else { SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN };
        s.dwWaitHint = wait_hint;
        let pending = state != SERVICE_RUNNING && state != SERVICE_STOPPED;
        s.dwCheckPoint = if pending { s.dwCheckPoint + 1 } else { 0 };
        // SAFETY: the handle came from RegisterServiceCtrlHandlerExW (it never needs closing)
        // and `s` is a valid status.
        unsafe { SetServiceStatus(self.status_handle.load(Ordering::Acquire), &*s) };
    }
}

unsafe extern "system" fn control_handler(control: u32, _type: u32, _data: *mut c_void, _ctx: *mut c_void) -> u32 {
    let Some(svc) = SERVICE.get() else { return ERROR_CALL_NOT_IMPLEMENTED };
    match control {
        SERVICE_CONTROL_STOP | SERVICE_CONTROL_SHUTDOWN => {
            svc.report(SERVICE_STOP_PENDING, 15_000);
            if let Some(e) = svc.stop.get() {
                e.set();
            }
            NO_ERROR
        }
        SERVICE_CONTROL_INTERROGATE => NO_ERROR,
        _ => ERROR_CALL_NOT_IMPLEMENTED,
    }
}

unsafe extern "system" fn service_main(_argc: u32, _argv: *mut *mut u16) {
    let Some(svc) = SERVICE.get() else { return };
    // SAFETY: NUL-terminated name and a handler that stays valid for the process lifetime.
    let h = unsafe { RegisterServiceCtrlHandlerExW(svc.name.as_ptr(), Some(control_handler), null()) };
    if h.is_null() {
        return;
    }
    svc.status_handle.store(h, Ordering::Release);
    svc.report(SERVICE_START_PENDING, 10_000);
    if let Ok(stop) = Event::new(true) {
        let stop = svc.stop.get_or_init(|| Arc::new(stop));
        (svc.body)(Arc::clone(stop), &|| svc.report(SERVICE_RUNNING, 0));
    }
    svc.report(SERVICE_STOPPED, 0);
}

/// Runs `body(stop, report_running)` as the service `name`; returns once it has stopped.
/// False if the process wasn't started by the SCM.
pub fn run(name: &str, body: fn(Arc<Event>, &dyn Fn())) -> bool {
    let svc = SERVICE.get_or_init(|| Service {
        name: wide_z(name),
        body,
        status_handle: AtomicPtr::new(null_mut()),
        status: Mutex::default(),
        stop: OnceLock::new(),
    });
    let table = [
        SERVICE_TABLE_ENTRYW { lpServiceName: svc.name.as_ptr().cast_mut(), lpServiceProc: Some(service_main) },
        SERVICE_TABLE_ENTRYW::default(),
    ];
    // SAFETY: a null-terminated table whose name is static and only read; it outlives the call.
    unsafe { StartServiceCtrlDispatcherW(table.as_ptr()) != 0 }
}
