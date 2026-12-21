//! Starts and stops everything on behalf of the service control manager.
#![forbid(unsafe_code)]

use crate::indexer::{Shared, volume_thread};
use crate::proto::{MAX_VOLUMES, SERVICE_NAME};
use crate::server::Listeners;
use crate::win::{Event, scm, volume};
use std::sync::Arc;
use std::thread;
use std::time::{Duration, Instant};

const SESSION_POLL: Duration = Duration::from_secs(5);

/// False if this process wasn't started by the SCM.
pub fn run() -> bool {
    scm::run(SERVICE_NAME, body)
}

fn body(stop: Arc<Event>, report_running: &dyn Fn()) {
    let mut drives = volume::fixed_ntfs_drives(); // once: later drives need a restart
    drives.truncate(MAX_VOLUMES);
    let sh = Arc::new(Shared::new(stop, &drives));
    let volumes: Vec<_> = (0..sh.volumes.len())
        .filter_map(|i| {
            let sh = Arc::clone(&sh);
            thread::Builder::new().name("volume".into()).spawn(move || volume_thread(&sh, i)).ok()
        })
        .collect();
    report_running();

    let mut listeners = Listeners::default();
    loop {
        listeners.scan_sessions(&sh);
        if sh.stop.wait(SESSION_POLL) {
            break;
        }
    }

    // Everyone watches the stop event; the deadlines only guard against a stuck driver.
    let done = || volumes.iter().chain(listeners.threads()).all(|t| t.is_finished());
    wait_until(Duration::from_secs(12), done);
    wait_until(Duration::from_secs(5), || listeners.open_connections() == 0);
}

fn wait_until(limit: Duration, done: impl Fn() -> bool) {
    let start = Instant::now();
    while !done() && start.elapsed() < limit {
        thread::sleep(Duration::from_millis(50));
    }
}
