//! The pipe server: one pipe per logged-on user, answering QUERY / STATUS / CREATE_JOURNAL.
#![forbid(unsafe_code)]

use crate::indexer::Shared;
use crate::policy;
use crate::proto::{self, CreateCode, ErrorCode, Request, Row, VolState, VolumeStatus};
use crate::search;
use crate::store;
use crate::win::pipe::{Connect, Limits, PipeServer};
use crate::win::security::{ImpersonateError, Impersonation, PipeSecurity, Sid, Tainted};
use crate::win::sessions;
use std::sync::Arc;
use std::sync::atomic::{AtomicU32, Ordering::SeqCst};
use std::thread::{self, JoinHandle};
use std::time::Duration;

/// Listeners live until the service stops, not until logoff, so this many distinct users
/// are served per boot.
pub const MAX_LISTENERS: usize = 16;
const MAX_CONNS_PER_USER: u32 = 4;
const MAX_REQUESTS_PER_CONN: u32 = 32;
const IO_TIMEOUT: Duration = Duration::from_secs(5);
const LIMITS: Limits =
    Limits { instances: MAX_CONNS_PER_USER + 2, out_buf: proto::MAX_MSG, in_buf: proto::REQ_MAX_MSG };

struct Candidate {
    flags: u16,
    path: Vec<u16>,
}

/// The best MAX_HITS records over all volumes, with their paths. Pure CPU under the shared
/// lock: the file system isn't touched here.
fn collect_candidates(sh: &Shared, query: &[u16]) -> Vec<Candidate> {
    let indexes = sh.read();
    let mut top: Vec<(usize, search::Hit)> = Vec::new();
    for (vol, ix) in indexes.iter().enumerate() {
        top.extend(search::run(ix.store(), query, &sh.alnum).into_iter().map(|h| (vol, h)));
    }
    top.sort_by_key(|(_, h)| std::cmp::Reverse(h.score)); // stable: ties stay in volume order
    top.truncate(search::MAX_HITS);
    top.into_iter()
        .filter_map(|(vol, h)| {
            let s = indexes[vol].store();
            let mut path = Vec::new();
            let flags = s.recs()[h.rec as usize].flags & (store::DIR | store::HIDDEN | store::SYSTEM);
            s.full_path(h.rec, proto::MAX_PATH, &mut path).then_some(Candidate { flags, path })
        })
        .collect()
}

/// One user's pipe.
pub struct Listener {
    user: Sid,
    name: String,
    security: PipeSecurity,
    /// Connection threads that are serving, or about to close, a pipe instance.
    conns: AtomicU32,
}

/// A connected client. However it ends, the client is disconnected and the slot freed.
struct Connection {
    pipe: PipeServer,
    listener: Arc<Listener>,
}

impl Connection {
    fn new(pipe: PipeServer, listener: &Arc<Listener>) -> Self {
        listener.conns.fetch_add(1, SeqCst);
        Self { pipe, listener: Arc::clone(listener) }
    }
}

impl Drop for Connection {
    fn drop(&mut self) {
        self.pipe.disconnect();
        // Before the handle closes, so the listener can't count on an instance that is
        // already gone and then join a foreign pipe (see `new_instance`).
        self.listener.conns.fetch_sub(1, SeqCst);
    }
}

/// Whether the connection goes on after a request. `Close` is also the only thing a failed
/// revert can turn into, which ends the thread.
#[derive(Debug, PartialEq, Eq)]
enum Next {
    Continue,
    Close,
}

impl Connection {
    fn serve(mut self, sh: &Shared) {
        let mut buf = vec![0u8; proto::REQ_MAX_MSG];
        for _ in 0..MAX_REQUESTS_PER_CONN {
            if sh.stop.is_set() {
                return;
            }
            // An oversized, late or empty message drops the client.
            let Ok(n @ 1..) = self.pipe.read(&sh.stop, IO_TIMEOUT, &mut buf) else { return };
            let next = match proto::decode_request(&buf[..n]) {
                Some(Request::Query { gen_id, max, text }) => self.query(sh, gen_id, max, &text),
                Some(Request::Status) => self.status(sh),
                Some(Request::CreateJournal { letter }) => self.create_journal(sh, letter),
                None => {
                    self.send(sh, Some(proto::encode_error(ErrorCode::BadRequest)));
                    Next::Close // confused or hostile
                }
            };
            if next == Next::Close {
                return;
            }
        }
    }

    fn send(&mut self, sh: &Shared, msg: Option<Vec<u8>>) -> Next {
        match msg {
            Some(m) if self.pipe.write(&sh.stop, IO_TIMEOUT, &m) => Next::Continue,
            _ => Next::Close,
        }
    }

    /// Searches, then returns only rows that the user can see for themselves.
    fn query(&mut self, sh: &Shared, gen_id: u32, max: usize, text: &[u16]) -> Next {
        let candidates = collect_candidates(sh, text); // the lock is released again here
        let client = match Impersonation::begin(&self.pipe, &self.listener.user) {
            Ok(c) => c,
            Err(ImpersonateError::NotVerified) => return self.send(sh, Some(proto::encode_error(ErrorCode::FilterFailed))),
            Err(ImpersonateError::Tainted) => return Next::Close,
        };
        let mut buf = Vec::new();
        let rows: Vec<Row> = candidates
            .into_iter()
            .filter(|c| client.can_see(&c.path, &mut buf))
            .take(max)
            .map(|c| Row { flags: c.flags, path: c.path })
            .collect();
        if let Err(Tainted) = client.revert() {
            return Next::Close;
        }
        self.send(sh, proto::encode_results(gen_id, &rows))
    }

    fn status(&mut self, sh: &Shared) -> Next {
        let vols: Vec<_> = sh
            .volumes
            .iter()
            .map(|v| VolumeStatus { letter: v.letter, state: v.state(), files: v.files().into() })
            .collect();
        self.send(sh, proto::encode_status(&vols))
    }

    /// The only request that can change machine state. The decoder has checked the
    /// confirmation token; the client must be an elevated administrator and the volume must
    /// currently have no journal. This just asks the volume's thread.
    fn create_journal(&mut self, sh: &Shared, letter: u8) -> Next {
        let allowed = match Impersonation::begin(&self.pipe, &self.listener.user) {
            Ok(client) => {
                let facts = client.token_facts();
                if let Err(Tainted) = client.revert() {
                    return Next::Close;
                }
                policy::may_create_journal(facts)
            }
            Err(ImpersonateError::NotVerified) => false,
            Err(ImpersonateError::Tainted) => return Next::Close,
        };
        let code = match sh.volumes.iter().find(|v| v.letter == letter) {
            None => CreateCode::BadVolume,
            Some(_) if !allowed => CreateCode::NotAllowed,
            Some(v) if v.state() != VolState::JournalAbsent => CreateCode::NotAbsent,
            Some(v) => {
                v.request_create();
                CreateCode::Accepted
            }
        };
        self.send(sh, Some(proto::encode_create_reply(letter, code)))
    }
}

impl Listener {
    pub fn for_user(user: Sid, sid_text: &str) -> Option<Self> {
        let name = proto::pipe_name(sid_text)?;
        let security = PipeSecurity::for_user(sid_text)?;
        Some(Self { user, name, security, conns: AtomicU32::new(0) })
    }

    pub fn conns(&self) -> u32 {
        self.conns.load(SeqCst)
    }

    /// `holding`: the caller holds an instance, so the name is ours. Without that, and with
    /// no connection holding one either, the name must be free: joining a pipe that someone
    /// else created would mean serving under their DACL.
    fn new_instance(&self, holding: bool) -> Option<PipeServer> {
        let first = !holding && self.conns() == 0;
        PipeServer::create(&self.name, &self.security, first, LIMITS).ok()
    }

    /// Accepts clients until the service stops.
    fn listen(self: &Arc<Self>, sh: &Arc<Shared>) {
        let mut listening: Option<PipeServer> = None;
        let mut failures = 0u32;
        while !sh.stop.is_set() {
            let Some(mut pipe) = listening.take().or_else(|| self.new_instance(false)) else {
                // Quick retries first: an instance of ours may be about to close.
                failures = failures.saturating_add(1);
                let quick = failures < 10 || self.conns() > 0;
                sh.stop.wait(Duration::from_millis(if quick { 200 } else { 5000 }));
                continue;
            };
            failures = 0;
            match pipe.connect(&sh.stop) {
                Connect::Connected => {}
                Connect::Stopping => return,
                Connect::ClientGone => {
                    // Keep the instance: closing it would give up the name.
                    pipe.disconnect();
                    listening = Some(pipe);
                    continue;
                }
                Connect::Failed => {
                    drop(pipe);
                    sh.stop.wait(Duration::from_secs(1));
                    continue;
                }
            }
            // The next instance first, so the name never disappears and can't be squatted.
            for _ in 0..3 {
                listening = self.new_instance(true);
                if listening.is_some() {
                    break;
                }
                thread::sleep(Duration::from_millis(20));
            }
            if self.conns() >= MAX_CONNS_PER_USER {
                pipe.disconnect();
                continue;
            }
            let conn = Connection::new(pipe, self);
            let sh = Arc::clone(sh);
            // If the thread can't start, dropping the closure drops the connection.
            let _ = thread::Builder::new().name("conn".into()).spawn(move || conn.serve(&sh));
        }
    }

    pub fn spawn(self: Arc<Self>, sh: &Arc<Shared>) -> std::io::Result<JoinHandle<()>> {
        let sh = Arc::clone(sh);
        thread::Builder::new().name("listener".into()).spawn(move || self.listen(&sh))
    }
}

/// All listeners, keyed by SID string.
#[derive(Default)]
pub struct Listeners {
    all: Vec<(String, Arc<Listener>, JoinHandle<()>)>,
}

impl Listeners {
    /// Starts a listener for every logged-on user that has none yet.
    pub fn scan_sessions(&mut self, sh: &Arc<Shared>) {
        for user in sessions::logged_on_users() {
            let Some(sid) = user.to_text() else { continue };
            if self.all.len() >= MAX_LISTENERS || self.all.iter().any(|(s, ..)| *s == sid) {
                continue;
            }
            let Some(l) = Listener::for_user(user, &sid).map(Arc::new) else { continue };
            if let Ok(t) = Arc::clone(&l).spawn(sh) {
                self.all.push((sid, l, t));
            }
        }
    }
    pub fn threads(&self) -> impl Iterator<Item = &JoinHandle<()>> {
        self.all.iter().map(|(.., t)| t)
    }
    pub fn open_connections(&self) -> u32 {
        self.all.iter().map(|(_, l, _)| l.conns()).sum()
    }
}

#[cfg(test)]
mod tests;
