//! Keeps each NTFS volume's index current: enumerate the MFT, then tail the USN journal.
#![forbid(unsafe_code)]

use crate::proto::VolState;
use crate::search::Alnum;
use crate::usn_index::{Applied, Enumeration, UsnIndex};
use crate::usn_parse::{buffer_header, for_each_record};
use crate::win::volume::{UsnBuf, Volume};
use crate::win::{Event, Wait, debug_log, nls};
use std::sync::atomic::{AtomicBool, AtomicU8, AtomicU32, Ordering::SeqCst};
use std::sync::{Arc, PoisonError, RwLock, RwLockReadGuard, RwLockWriteGuard};
use std::time::{Duration, Instant};
use windows_sys::Win32::Foundation::{
    ERROR_HANDLE_EOF, ERROR_JOURNAL_DELETE_IN_PROGRESS, ERROR_JOURNAL_ENTRY_DELETED, ERROR_JOURNAL_NOT_ACTIVE,
};

pub struct Journal {
    pub id: u64,
    pub next_usn: i64,
    pub max_usn: i64,
}

/// What the indexing loop needs from a volume. Errors are Win32 codes.
pub trait UsnSource {
    fn root_frn(&self) -> Option<u64>;
    fn query(&self) -> Result<Journal, u32>;
    fn enumerate(&self, start_frn: u64, high_usn: i64, buf: &mut UsnBuf) -> Result<usize, u32>;
    fn read(&self, journal_id: u64, start_usn: i64, buf: &mut UsnBuf) -> Result<usize, u32>;
    fn create_journal(&self) -> Result<(), u32>;
}

/// Waits of the indexing loop; tests shorten them.
pub struct Pace {
    open_retry: Duration,
    error_retry: Duration,
    read_retry: Duration,
    absent_poll: Duration,
    tail_poll: Duration,
    id_check: Duration,
    /// From the end of one enumeration to the start of the next. Events that can't be
    /// applied are cheap to cause and an MFT scan isn't.
    rebuild_gap: Duration,
}

const PACE: Pace = Pace {
    open_retry: Duration::from_secs(15),
    error_retry: Duration::from_secs(10),
    read_retry: Duration::from_secs(5),
    absent_poll: Duration::from_secs(3),
    tail_poll: Duration::from_millis(500),
    id_check: Duration::from_secs(10),
    rebuild_gap: Duration::from_secs(5),
};

pub struct VolumeInfo {
    pub letter: u8,
    state: AtomicU8,
    files: AtomicU32,
    /// Set only by an authorized CREATE_JOURNAL request.
    create_requested: AtomicBool,
    wake: Event,
}

impl VolumeInfo {
    pub fn new(letter: u8) -> Result<Self, u32> {
        Ok(Self {
            letter,
            state: AtomicU8::new(VolState::Enumerating as u8),
            files: AtomicU32::new(0),
            create_requested: AtomicBool::new(false),
            wake: Event::new(false)?,
        })
    }
    pub fn state(&self) -> VolState {
        match self.state.load(SeqCst) {
            0 => VolState::Ready,
            1 => VolState::JournalAbsent,
            2 => VolState::Enumerating,
            _ => VolState::Error,
        }
    }
    pub fn files(&self) -> u32 {
        self.files.load(SeqCst)
    }
    pub fn request_create(&self) {
        self.create_requested.store(true, SeqCst);
        self.wake.set();
    }
    pub(crate) fn set_state(&self, s: VolState) {
        self.state.store(s as u8, SeqCst);
    }
}

/// State shared by all threads.
pub struct Shared {
    pub stop: Arc<Event>,
    pub volumes: Vec<VolumeInfo>,
    /// One per entry of `volumes`. One lock for all, never held during I/O.
    indexes: RwLock<Vec<UsnIndex>>,
    pub alnum: Alnum,
}

impl Shared {
    pub fn new(stop: Arc<Event>, letters: &[u8]) -> Self {
        let volumes: Vec<_> = letters.iter().filter_map(|&l| VolumeInfo::new(l).ok()).collect();
        let indexes = RwLock::new(volumes.iter().map(|_| UsnIndex::default()).collect());
        Self { stop, volumes, indexes, alnum: nls::alnum_table() }
    }

    // A panic aborts the process, so nobody ever sees a lock poisoned by one. Ignoring the
    // flag keeps that from being a second failure path.
    pub fn read(&self) -> RwLockReadGuard<'_, Vec<UsnIndex>> {
        self.indexes.read().unwrap_or_else(PoisonError::into_inner)
    }
    fn write(&self) -> RwLockWriteGuard<'_, Vec<UsnIndex>> {
        self.indexes.write().unwrap_or_else(PoisonError::into_inner)
    }

    /// Swaps in a new index; the old one is freed after the lock is released.
    pub(crate) fn publish(&self, vol: usize, fresh: UsnIndex) {
        let files = fresh.store().live();
        let old = std::mem::replace(&mut self.write()[vol], fresh);
        self.volumes[vol].files.store(files, SeqCst);
        drop(old);
    }
}

/// Thread body for one volume.
pub fn volume_thread(sh: &Shared, vol: usize) {
    let v = &sh.volumes[vol];
    let mut worker = Worker { sh, vol, pace: &PACE, buf: UsnBuf::default(), last_enum: None };
    while !sh.stop.is_set() {
        match Volume::open(v.letter) {
            Ok(src) => worker.run(&src),
            Err(_) => {
                v.set_state(VolState::Error);
                sh.stop.wait(PACE.open_retry);
            }
        }
    }
}

struct Worker<'a> {
    sh: &'a Shared,
    vol: usize,
    pace: &'a Pace,
    buf: UsnBuf,
    last_enum: Option<Instant>,
}

impl Worker<'_> {
    /// One pass: find the journal, enumerate, tail. Returns when the index must be rebuilt,
    /// something failed (after a pause), or the service is stopping.
    fn run(&mut self, src: &impl UsnSource) {
        let v = &self.sh.volumes[self.vol];
        let Some(journal) = self.wait_for_journal(src) else { return };
        // The volume has a journal, so a create request that raced with that is stale.
        v.create_requested.store(false, SeqCst);

        if let Some(t) = self.last_enum
            && self.sh.stop.wait(self.pace.rebuild_gap.saturating_sub(t.elapsed()))
        {
            return;
        }
        v.set_state(VolState::Enumerating);
        let fresh = self.enumerate(src, &journal);
        self.last_enum = Some(Instant::now());
        let Some(fresh) = fresh else {
            if !self.sh.stop.is_set() {
                v.set_state(VolState::Error);
                self.sh.stop.wait(self.pace.error_retry);
            }
            return;
        };
        self.sh.publish(self.vol, fresh);
        v.set_state(VolState::Ready);
        self.tail(src, &journal);
    }

    /// While the volume has no journal this only reports that. It creates one if, and only
    /// if, an authorized request arrives during the wait.
    fn wait_for_journal(&self, src: &impl UsnSource) -> Option<Journal> {
        let v = &self.sh.volumes[self.vol];
        let mut absent = false;
        while !self.sh.stop.is_set() {
            match src.query() {
                Ok(j) => return Some(j),
                Err(ERROR_JOURNAL_NOT_ACTIVE | ERROR_JOURNAL_DELETE_IN_PROGRESS) => {}
                Err(_) => {
                    v.set_state(VolState::Error);
                    self.sh.stop.wait(self.pace.error_retry);
                    return None;
                }
            }
            if !absent {
                absent = true;
                // Requests are only accepted in the absent state. One left over from an
                // earlier absence must not fire now that the journal is gone again.
                v.create_requested.store(false, SeqCst);
                self.sh.publish(self.vol, UsnIndex::default());
                v.set_state(VolState::JournalAbsent);
            }
            if self.sh.stop.wait_either(&v.wake, Some(self.pace.absent_poll)) == Wait::First {
                return None;
            }
            if v.create_requested.swap(false, SeqCst) && src.create_journal().is_ok() {
                debug_log(&format!("USN journal created on {}: after a confirmed request", v.letter as char));
            }
        }
        None
    }

    /// Reads the whole MFT into a new index. None = failed or stopping.
    fn enumerate(&mut self, src: &impl UsnSource, journal: &Journal) -> Option<UsnIndex> {
        let root: Vec<u16> = format!("{}:\\", self.sh.volumes[self.vol].letter as char).encode_utf16().collect();
        let mut e = Enumeration::new(&root, src.root_frn()?).ok()?;
        let mut start = 0;
        while !self.sh.stop.is_set() {
            // Up to MaxUsn, not NextUsn: that bound filters by each file's *latest* USN, so
            // NextUsn would leave out whatever gets written to during the scan.
            let n = match src.enumerate(start, journal.max_usn, &mut self.buf) {
                Ok(n) => n,
                Err(ERROR_HANDLE_EOF) => return e.finish().ok(),
                Err(_) => return None,
            };
            let out = self.buf.bytes(n);
            let next = buffer_header(out)?;
            for_each_record(out, |r| e.push(r).is_ok()).ok()?;
            start = next;
        }
        None
    }

    /// Applies journal events until the index must be rebuilt, reading fails, or stop.
    fn tail(&mut self, src: &impl UsnSource, journal: &Journal) {
        let v = &self.sh.volumes[self.vol];
        // From the USN before the enumeration, so nothing in between is missed. Events the
        // enumeration already saw change nothing.
        let mut start = journal.next_usn;
        let mut id_checked = Instant::now();
        while !self.sh.stop.is_set() {
            let n = match src.read(journal.id, start, &mut self.buf) {
                Ok(n) => n,
                // The journal wrapped past our position, or was deleted.
                Err(ERROR_JOURNAL_ENTRY_DELETED | ERROR_JOURNAL_NOT_ACTIVE) => return,
                Err(_) => {
                    v.set_state(VolState::Error);
                    self.sh.stop.wait(self.pace.read_retry);
                    return;
                }
            };
            let out = self.buf.bytes(n);
            let Some(next) = buffer_header(out) else { return };
            if out.len() > 8 {
                let mut indexes = self.sh.write();
                let ix = &mut indexes[self.vol];
                let mut placed = true;
                let parsed = for_each_record(out, |r| {
                    placed &= ix.apply(r) != Applied::Reenumerate;
                    true
                });
                let rebuild = !placed || parsed.is_err() || ix.store().needs_rebuild();
                v.files.store(ix.store().live(), SeqCst);
                drop(indexes);
                if rebuild {
                    return; // off-lock, by enumerating again: searches keep working meanwhile
                }
            }
            start = next.cast_signed();
            if out.len() <= 8 {
                if self.sh.stop.wait(self.pace.tail_poll) {
                    return;
                }
                if id_checked.elapsed() > self.pace.id_check {
                    id_checked = Instant::now();
                    if !src.query().is_ok_and(|j| j.id == journal.id) {
                        return; // deleted or recreated
                    }
                }
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::testutil::wide;
    use crate::usn_index::tests::{ROOT, path_of};
    use crate::usn_parse as up;
    use crate::usn_parse::tests::build;
    use std::cell::{Cell, RefCell};
    use std::collections::VecDeque;
    use windows_sys::Win32::Foundation::ERROR_ACCESS_DENIED;

    const MS: Duration = Duration::from_millis(1);
    const FAST: Pace = Pace {
        open_retry: MS, error_retry: MS, read_retry: MS, absent_poll: MS, tail_poll: MS,
        id_check: Duration::ZERO, rebuild_gap: Duration::ZERO,
    };

    /// A scripted volume. An empty `reads` queue means "no news"; the test's stop event is
    /// set once `polls` runs out.
    struct Fake<'a> {
        sh: &'a Shared,
        journal: Cell<Option<u64>>,
        files: RefCell<Vec<Vec<u8>>>,
        reads: RefCell<VecDeque<Result<Vec<u8>, u32>>>,
        polls: Cell<u32>,
        enumerations: Cell<u32>,
        high_usn: Cell<i64>,
        read_from: Cell<i64>,
        created: Cell<u32>,
        query_error: Cell<u32>,
    }
    impl Fake<'_> {
        fn tick(&self) {
            self.polls.set(self.polls.get().saturating_sub(1));
            if self.polls.get() == 0 {
                self.sh.stop.set();
            }
        }
    }
    impl UsnSource for Fake<'_> {
        fn root_frn(&self) -> Option<u64> {
            Some(ROOT)
        }
        fn query(&self) -> Result<Journal, u32> {
            self.tick();
            let id = self.journal.get().ok_or(self.query_error.get())?;
            Ok(Journal { id, next_usn: 1000, max_usn: 9_000_000 })
        }
        fn enumerate(&self, start: u64, high: i64, buf: &mut UsnBuf) -> Result<usize, u32> {
            self.high_usn.set(high);
            let files = self.files.borrow();
            let Some(f) = files.get(start as usize) else {
                self.enumerations.set(self.enumerations.get() + 1);
                return Err(ERROR_HANDLE_EOF);
            };
            Ok(buf.fill(&[&(start + 1).to_le_bytes()[..], f].concat()))
        }
        fn read(&self, _: u64, start: i64, buf: &mut UsnBuf) -> Result<usize, u32> {
            self.tick();
            self.read_from.set(start);
            let records = self.reads.borrow_mut().pop_front().unwrap_or(Ok(vec![]))?;
            Ok(buf.fill(&[&(start as u64 + 1).to_le_bytes()[..], &records].concat()))
        }
        fn create_journal(&self) -> Result<(), u32> {
            self.created.set(self.created.get() + 1);
            self.journal.set(Some(77));
            Ok(())
        }
    }

    fn shared() -> Shared {
        Shared::new(Arc::new(Event::new(true).unwrap()), b"C")
    }
    fn fake(sh: &Shared) -> Fake<'_> {
        let files = vec![build(20, ROOT, 0, up::ATTR_DIRECTORY, &wide("Docs")), build(21, 20, 0, 0, &wide("a.txt"))];
        Fake {
            sh, journal: Cell::new(Some(1)), files: RefCell::new(files), reads: RefCell::default(), polls: Cell::new(50),
            enumerations: Cell::new(0), high_usn: Cell::new(0), read_from: Cell::new(0), created: Cell::new(0),
            query_error: Cell::new(ERROR_JOURNAL_NOT_ACTIVE),
        }
    }
    fn worker(sh: &Shared) -> Worker<'_> {
        Worker { sh, vol: 0, pace: &FAST, buf: UsnBuf::default(), last_enum: None }
    }
    fn create(frn: u64, parent: u64, name: &str) -> Vec<u8> {
        build(frn, parent, up::REASON_FILE_CREATE, 0, &wide(name))
    }

    #[test]
    fn enumerates_then_tails() {
        let sh = shared();
        let f = fake(&sh);
        f.reads.borrow_mut().extend([Ok(vec![]), Ok(create(30, 20, "new.txt"))]);
        worker(&sh).run(&f);
        assert!(sh.stop.is_set(), "only stopping ends an undisturbed tail");
        assert_eq!(path_of(&sh.read()[0], 21), "C:\\Docs\\a.txt");
        assert_eq!(path_of(&sh.read()[0], 30), "C:\\Docs\\new.txt");
        assert_eq!((sh.volumes[0].state(), sh.volumes[0].files()), (VolState::Ready, 4));
        assert_eq!(f.high_usn.get(), 9_000_000, "files written to during the scan are included");
        assert!(f.read_from.get() > 1001, "advances from the USN taken before the scan");
        assert_eq!((f.enumerations.get(), f.created.get()), (1, 0));
    }

    /// Everything that must end the tail and lead to a new enumeration.
    #[test]
    fn rebuild_triggers() {
        let mut bad = create(30, 20, "x");
        bad[0] = 3;
        let mut many: Vec<u8> = vec![];
        many.extend(build(21, 20, up::REASON_FILE_DELETE, 0, &wide("a.txt")));
        many.extend(build(20, ROOT, up::REASON_FILE_DELETE, 0, &wide("Docs")));
        let cases = [
            ("journal wrapped", Err(ERROR_JOURNAL_ENTRY_DELETED)),
            ("journal gone", Err(ERROR_JOURNAL_NOT_ACTIVE)),
            ("event under an unknown parent", Ok(create(30, 999, "x"))),
            ("malformed record", Ok(bad)),
            ("over 25% deleted", Ok(many)),
        ];
        for (why, read) in cases {
            let sh = shared();
            let f = fake(&sh);
            f.reads.borrow_mut().push_back(read);
            let mut w = worker(&sh);
            w.run(&f);
            assert!(!sh.stop.is_set(), "{why}: must return at once");
            w.run(&f);
            assert_eq!(f.enumerations.get(), 2, "{why}");
            assert_eq!(path_of(&sh.read()[0], 21), "C:\\Docs\\a.txt", "{why}");
        }
        // a journal that was deleted and recreated has a new id
        let sh = shared();
        let f = fake(&sh);
        let mut w = worker(&sh);
        let j = Journal { id: 2, next_usn: 0, max_usn: 0 };
        w.tail(&f, &j);
        assert!(!sh.stop.is_set());
    }

    #[test]
    fn rebuilds_are_paced() {
        let sh = shared();
        let f = fake(&sh);
        let pace = Pace { rebuild_gap: Duration::from_millis(120), ..FAST };
        let mut w = Worker { pace: &pace, ..worker(&sh) };
        f.reads.borrow_mut().push_back(Ok(create(30, 999, "x")));
        w.run(&f);
        let t = Instant::now();
        w.run(&f);
        assert!(t.elapsed() >= Duration::from_millis(110) && f.enumerations.get() == 2);
    }

    #[test]
    fn errors_keep_the_old_index() {
        let sh = shared();
        let f = fake(&sh);
        f.reads.borrow_mut().push_back(Err(ERROR_ACCESS_DENIED));
        let mut w = worker(&sh);
        w.run(&f);
        assert_eq!(sh.volumes[0].state(), VolState::Error);
        f.files.borrow_mut()[1] = vec![1; 16]; // malformed enumeration output
        w.run(&f);
        assert_eq!(sh.volumes[0].state(), VolState::Error);
        assert_eq!(path_of(&sh.read()[0], 21), "C:\\Docs\\a.txt");
        f.journal.set(None);
        f.query_error.set(ERROR_ACCESS_DENIED);
        w.run(&f);
        assert_eq!((sh.volumes[0].state(), f.created.get()), (VolState::Error, 0));
    }

    #[test]
    fn a_missing_journal_is_only_reported() {
        for error in [ERROR_JOURNAL_NOT_ACTIVE, ERROR_JOURNAL_DELETE_IN_PROGRESS] {
            let sh = shared();
            let f = fake(&sh);
            f.journal.set(None);
            f.query_error.set(error);
            worker(&sh).run(&f);
            assert!(sh.stop.is_set(), "keeps waiting");
            assert_eq!((f.created.get(), f.enumerations.get()), (0, 0));
        }
        let sh = shared();
        let f = fake(&sh);
        let mut w = worker(&sh);
        f.reads.borrow_mut().push_back(Err(ERROR_JOURNAL_NOT_ACTIVE));
        w.run(&f);
        f.journal.set(None);
        w.run(&f);
        assert!(sh.stop.is_set());
        assert_eq!(f.created.get(), 0, "never created without a request");
        assert_eq!((sh.volumes[0].state(), sh.volumes[0].files()), (VolState::JournalAbsent, 0));
        assert_eq!(sh.read()[0].store().count(), 0, "stale index dropped");
    }

    #[test]
    fn create_needs_a_fresh_request() {
        // left over from an earlier absence: ignored
        let sh = shared();
        let f = fake(&sh);
        f.journal.set(None);
        sh.volumes[0].request_create();
        worker(&sh).run(&f);
        assert_eq!(f.created.get(), 0);

        // arriving while the absence is being reported: honoured, once
        let sh = shared();
        let f = fake(&sh);
        f.journal.set(None);
        f.polls.set(300);
        std::thread::scope(|s| {
            s.spawn(|| {
                while sh.volumes[0].state() != VolState::JournalAbsent {
                    std::thread::yield_now();
                }
                sh.volumes[0].request_create();
            });
            worker(&sh).run(&f);
        });
        assert_eq!((f.created.get(), f.enumerations.get()), (1, 1));
        assert!(!sh.volumes[0].create_requested.load(SeqCst));

        // racing with a journal that appeared by other means: discarded
        let sh = shared();
        let f = fake(&sh);
        sh.volumes[0].request_create();
        worker(&sh).run(&f);
        assert!(!sh.volumes[0].create_requested.load(SeqCst));
        assert_eq!(f.created.get(), 0);
    }
}
