//! Drives the real pipe server as an ordinary process: test-only pipe names and a synthetic
//! index over a temporary directory. Compiled into the test binary only.

use super::*;
use crate::proto::client::{Reply, decode_reply, encode_request};
use crate::testutil::{Rng, wide, xcheck};
use crate::usn_index::tests::{ROOT, index, rec};
use crate::usn_parse::{ATTR_DIRECTORY, ATTR_HIDDEN};
use crate::win::security::test_support::{dacl_of, everyone, is_impersonating, my_sid, owner_only};
use crate::win::Event;
use std::fs::{File, OpenOptions};
use std::io::{Read, Write};
use std::os::windows::fs::OpenOptionsExt;
use std::os::windows::io::AsRawHandle;
use std::path::PathBuf;
use std::time::Instant;

/// FILE_READ_DATA | FILE_WRITE_DATA | FILE_WRITE_ATTRIBUTES, as svc_client.c opens it.
const CLIENT_ACCESS: u32 = 0x103;
const SECURITY_IDENTIFICATION: u32 = 0x1_0000;
const SECURITY_IMPERSONATION: u32 = 0x2_0000;

struct Server {
    sh: Arc<Shared>,
    listener: Arc<Listener>,
    thread: Option<JoinHandle<()>>,
    dir: PathBuf,
}

fn test_name() -> String {
    static N: AtomicU32 = AtomicU32::new(0);
    format!(r"\\.\pipe\fren-svc-test-{}-{}", std::process::id(), N.fetch_add(1, SeqCst))
}

impl Server {
    /// Indexes `present.txt`, `also present.txt` (hidden) and `missing present.txt` (which
    /// doesn't exist) below a temporary directory. Volumes: C ready, D without a journal.
    fn start(user: Sid) -> Self {
        let name = test_name();
        let dir = std::env::temp_dir().join(&name[9..]);
        std::fs::create_dir_all(&dir).unwrap();
        for f in ["present.txt", "also present.txt"] {
            std::fs::write(dir.join(f), "").unwrap();
        }
        let mut parent = ROOT;
        let mut recs = vec![];
        let full = dir.to_str().unwrap().to_owned();
        for (i, part) in (100..).zip(full[3..].split('\\')) {
            recs.push(rec(i, parent, 0, ATTR_DIRECTORY, part));
            parent = i;
        }
        recs.push(rec(200, parent, 0, 0, "present.txt"));
        recs.push(rec(201, parent, 0, ATTR_HIDDEN, "also present.txt"));
        recs.push(rec(202, parent, 0, 0, "missing present.txt"));

        let sh = Arc::new(Shared::new(Arc::new(Event::new(true).unwrap()), &[full.as_bytes()[0], b'D']));
        sh.publish(0, index_at(&full[..3], &recs));
        sh.volumes[0].set_state(VolState::Ready);
        sh.volumes[1].set_state(VolState::JournalAbsent);
        let security = owner_only(&my_sid().to_text().unwrap());
        let listener = Arc::new(Listener { user, name, security, conns: AtomicU32::new(0) });
        let thread = Some(Arc::clone(&listener).spawn(&sh).unwrap());
        Self { sh, listener, thread, dir }
    }

    fn open(&self, sqos: u32) -> std::io::Result<File> {
        OpenOptions::new().access_mode(CLIENT_ACCESS).security_qos_flags(sqos).open(&self.listener.name)
    }
    fn connect(&self) -> File {
        let t = Instant::now();
        loop {
            match self.open(SECURITY_IMPERSONATION) {
                Ok(f) => return f,
                Err(e) => assert!(t.elapsed().as_secs() < 5, "{e}"),
            }
            thread::sleep(Duration::from_millis(5));
        }
    }
    fn ask(&self, r: &Request) -> Reply {
        exchange(&mut self.connect(), &encode_request(r)).unwrap()
    }
    fn idle(&self) {
        let t = Instant::now();
        while self.listener.conns() != 0 {
            assert!(t.elapsed().as_secs() < 8);
            thread::sleep(Duration::from_millis(5));
        }
    }
    fn path(&self, f: &str) -> Vec<u16> {
        wide(self.dir.join(f).to_str().unwrap())
    }
}

impl Drop for Server {
    fn drop(&mut self) {
        self.sh.stop.set();
        self.thread.take().unwrap().join().unwrap();
        let _ = std::fs::remove_dir_all(&self.dir);
    }
}

fn index_at(root: &str, recs: &[crate::usn_parse::UsnRec]) -> crate::usn_index::UsnIndex {
    let mut e = crate::usn_index::Enumeration::new(&wide(root), ROOT).unwrap();
    recs.iter().for_each(|r| e.push(r).unwrap());
    e.finish().unwrap()
}

/// None once the server has hung up.
fn exchange(f: &mut File, msg: &[u8]) -> Option<Reply> {
    f.write_all(msg).ok()?;
    let mut buf = vec![0; proto::MAX_MSG];
    let n = f.read(&mut buf).ok()?;
    decode_reply(&buf[..n])
}

fn query(text: &str, max: usize) -> Request {
    Request::Query { gen_id: 7, max, text: wide(text) }
}

#[test]
fn query_returns_only_visible_rows_in_order() {
    let s = Server::start(my_sid());
    let row = |flags, f| Row { flags, path: s.path(f) };
    let want = vec![row(0, "present.txt"), row(store::HIDDEN, "also present.txt")];
    assert_eq!(s.ask(&query("present", 50)), Reply::Results { gen_id: 7, rows: want.clone() }, "the missing file is filtered");
    assert_eq!(s.ask(&query("present", 1)), Reply::Results { gen_id: 7, rows: want[..1].to_vec() });
    assert_eq!(s.ask(&query("nothing like it", 50)), Reply::Results { gen_id: 7, rows: vec![] });
}

/// The `max` cap applies after filtering, so an invisible better match doesn't use up a row.
#[test]
fn invisible_rows_do_not_count() {
    let s = Server::start(my_sid());
    std::fs::remove_file(s.dir.join("present.txt")).unwrap();
    let Reply::Results { rows, .. } = s.ask(&query("present", 1)) else { panic!() };
    assert_eq!(rows, [Row { flags: store::HIDDEN, path: s.path("also present.txt") }]);
}

/// A pipe instance whose client isn't the user it was made for gives nothing away.
#[test]
fn wrong_user_gets_nothing() {
    let s = Server::start(everyone());
    assert_eq!(s.ask(&query("present", 50)), Reply::Error(ErrorCode::FilterFailed as u32));
    assert_eq!(s.ask(&Request::CreateJournal { letter: b'D' }), Reply::Create { letter: 68, code: CreateCode::NotAllowed as u32 });
    let v = &s.sh.volumes[1];
    assert_eq!(v.state(), VolState::JournalAbsent);
}

/// A client that only allows identification can't have its access checked: no rows.
#[test]
fn identification_level_sees_nothing() {
    let s = Server::start(my_sid());
    drop(s.connect());
    let mut f = s.open(SECURITY_IDENTIFICATION).or_else(|_| { thread::sleep(Duration::from_millis(100)); s.open(SECURITY_IDENTIFICATION) }).unwrap();
    assert_eq!(exchange(&mut f, &encode_request(&query("present", 50))), Some(Reply::Results { gen_id: 7, rows: vec![] }));
}

#[test]
fn status_and_create() {
    let s = Server::start(my_sid());
    let c = s.sh.volumes[0].letter;
    assert_eq!(
        s.ask(&Request::Status),
        Reply::Status(vec![
            VolumeStatus { letter: c, state: VolState::Ready, files: s.sh.read()[0].store().live().into() },
            VolumeStatus { letter: b'D', state: VolState::JournalAbsent, files: 0 },
        ])
    );
    // The answer depends on whether the tests run elevated; both are checked in policy.rs.
    let facts = crate::win::security::test_support::my_facts();
    let allowed = policy::may_create_journal(facts);
    let code = |yes: CreateCode| if allowed { yes } else { CreateCode::NotAllowed } as u32;
    assert_eq!(s.ask(&Request::CreateJournal { letter: b'D' }), Reply::Create { letter: 68, code: code(CreateCode::Accepted) });
    assert_eq!(s.ask(&Request::CreateJournal { letter: c }), Reply::Create { letter: c.into(), code: code(CreateCode::NotAbsent) });
    assert_eq!(s.ask(&Request::CreateJournal { letter: b'Z' }), Reply::Create { letter: 90, code: CreateCode::BadVolume as u32 });
    eprintln!("running elevated: {allowed}");
}

#[test]
fn bad_requests_are_answered_then_dropped() {
    let s = Server::start(my_sid());
    let mut f = s.connect();
    assert_eq!(exchange(&mut f, b"garbage!"), Some(Reply::Error(ErrorCode::BadRequest as u32)));
    assert_eq!(exchange(&mut f, &encode_request(&Request::Status)), None, "hung up");
    let mut f = s.connect();
    assert_eq!(exchange(&mut f, &vec![0; proto::REQ_MAX_MSG + 1]), None, "oversized: no reply at all");
    s.idle();

    let mut rng = Rng(99);
    for _ in 0..200 {
        let mut b = encode_request(&query("present", 50));
        for _ in 0..1 + rng.below(3) {
            let at = rng.below(b.len() as u32) as usize;
            b[at] = rng.next() as u8;
        }
        exchange(&mut s.connect(), &b);
    }
    assert!(matches!(s.ask(&Request::Status), Reply::Status(_)), "still serving");
}

#[test]
fn connection_limits() {
    let s = Server::start(my_sid());
    let mut f = s.connect();
    for _ in 0..MAX_REQUESTS_PER_CONN {
        assert!(matches!(exchange(&mut f, &encode_request(&Request::Status)), Some(Reply::Status(_))));
    }
    assert_eq!(exchange(&mut f, &encode_request(&Request::Status)), None, "32 requests per connection");
    s.idle();

    let mut held: Vec<File> = (0..MAX_CONNS_PER_USER).map(|_| s.connect()).collect();
    for f in &mut held {
        assert!(exchange(f, &encode_request(&Request::Status)).is_some());
    }
    assert_eq!(s.listener.conns(), MAX_CONNS_PER_USER);
    assert_eq!(exchange(&mut s.connect(), &encode_request(&Request::Status)), None, "a fifth is dropped");
    assert_eq!(s.listener.conns(), MAX_CONNS_PER_USER);
    let t = Instant::now();
    s.idle(); // silent clients time out by themselves
    assert!(t.elapsed() < IO_TIMEOUT + Duration::from_secs(1));
    assert!(matches!(s.ask(&Request::Status), Reply::Status(_)));
}

/// Clients that connect and vanish used to make the C service give up the pipe name for a
/// second. The name must stay taken, and the service reachable, throughout.
#[test]
fn hit_and_run_clients_do_not_free_the_name() {
    let s = Server::start(my_sid());
    drop(s.connect());
    for i in 0..300 {
        drop(s.open(SECURITY_IMPERSONATION));
        let squat = PipeServer::create(&s.listener.name, &s.listener.security, true, LIMITS);
        assert!(squat.is_err(), "name was free after client {i}");
    }
    s.idle(); // the last few may still hold all connection slots
    assert!(matches!(s.ask(&Request::Status), Reply::Status(_)));
}

#[test]
fn never_joins_a_foreign_pipe() {
    let name = test_name();
    let sec = owner_only(&my_sid().to_text().unwrap());
    let squatter = PipeServer::create(&name, &sec, true, LIMITS).unwrap();
    let l = Listener { user: my_sid(), name, security: sec, conns: AtomicU32::new(0) };
    assert!(l.new_instance(false).is_none());
    drop(squatter);
    let mine = l.new_instance(false).unwrap();
    assert!(l.new_instance(true).is_some());
    drop(mine);
}

/// The production DACL, as Windows reports it back, and what it lets this user do.
#[test]
fn production_security() {
    let sid = my_sid().to_text().unwrap();
    let real = Listener::for_user(my_sid(), &sid).unwrap();
    assert_eq!(real.name, format!(r"\\.\pipe\fren-indexer-{sid}"));
    let l = Listener { name: test_name(), ..real };
    let pipe = l.new_instance(false).unwrap();
    assert_eq!(dacl_of(&pipe), format!("D:P(A;;0x120183;;;{sid})(A;;FA;;;SY)"));

    assert!(l.new_instance(true).is_none(), "the user may not host an instance");
    let open = |access| OpenOptions::new().access_mode(access).open(&l.name);
    assert!(open(0x0008_0000).is_err(), "WRITE_OWNER"); // (WRITE_DAC: this process owns the test pipe, so it has that)
    assert!(open(0xC000_0000).is_err(), "GENERIC_READ | GENERIC_WRITE includes creating instances");
    let f = open(CLIENT_ACCESS).unwrap();
    assert!(!f.as_raw_handle().is_null());
}

#[test]
fn impersonation_always_ends() {
    let name = test_name();
    let sec = owner_only(&my_sid().to_text().unwrap());
    let stop = Event::new(true).unwrap();
    let mut p = PipeServer::create(&name, &sec, true, LIMITS).unwrap();
    let mut f = OpenOptions::new().access_mode(CLIENT_ACCESS).security_qos_flags(SECURITY_IMPERSONATION).open(&name).unwrap();
    assert_eq!(p.connect(&stop), Connect::Connected);
    f.write_all(b"x").unwrap();
    assert_eq!(p.read(&stop, IO_TIMEOUT, &mut [0; 8]), Ok(1)); // needed before impersonating
    let on = Impersonation::begin(&p, &my_sid()).unwrap();
    assert!(is_impersonating());
    on.revert().unwrap();
    assert!(!is_impersonating());
    drop(Impersonation::begin(&p, &my_sid()).unwrap());
    assert!(!is_impersonating(), "Drop reverts too");
    assert!(matches!(Impersonation::begin(&p, &everyone()), Err(ImpersonateError::NotVerified)));
    assert!(!is_impersonating());
}

#[test]
fn stop_ends_listener_and_connections_quickly() {
    let s = Server::start(my_sid());
    let mut f = s.connect();
    exchange(&mut f, &encode_request(&Request::Status)).unwrap();
    let t = Instant::now();
    s.sh.stop.set();
    s.idle();
    drop(s);
    assert!(t.elapsed().as_secs() < 2);
}

#[test]
fn ties_across_volumes_keep_volume_order() {
    let sh = Shared::new(Arc::new(Event::new(true).unwrap()), b"CD");
    let many = |n| (0..n).map(|i| rec(100 + i, ROOT, 0, 0, "same.txt")).collect::<Vec<_>>();
    sh.publish(0, index(&many(200)));
    sh.publish(1, index_at("D:\\", &[&many(200)[..], &[rec(900, ROOT, 0, 0, "same")]].concat()));
    let c = collect_candidates(&sh, &wide("same"));
    let drive = |i: usize| c[i].path[0] as u8;
    assert_eq!(c.len(), 256);
    assert_eq!(c[0].path, wide("D:\\same"), "best score first");
    assert!((1..=200).all(|i| drive(i) == b'C') && (201..256).all(|i| drive(i) == b'D'));
}

/// Real client-side framing: svc_proto.c through svc_xcheck.exe.
#[test]
fn c_client_talks_to_this_server() {
    let s = Server::start(my_sid());
    let ask = |args: &[&str]| {
        let mut c = xcheck()?;
        let out = c.arg("client").arg(&s.listener.name).args(args).output().unwrap();
        assert!(out.status.success(), "{args:?}: {}", String::from_utf8_lossy(&out.stderr));
        let text = String::from_utf8(out.stdout).unwrap();
        Some(text.lines().map(|l| l.trim_start_matches('\u{feff}').to_owned()).collect::<Vec<_>>())
    };
    drop(s.connect());
    let Some(q) = ask(&["query", "PRESENT", "50", "31"]) else { return };
    let p = |f| s.dir.join(f).display().to_string();
    assert_eq!(q, ["results 31 2".to_owned(), format!("0 {}", p("present.txt")), format!("4 {}", p("also present.txt"))]);
    assert_eq!(ask(&["status"]).unwrap()[0], "status 2");
    assert_eq!(ask(&["create", "Z"]).unwrap(), ["create Z 1"]);
}
