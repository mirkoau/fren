//! One NTFS volume's index, keyed by file reference number (FRN): a `Store`, the FRN of each
//! record, and an FRN -> record hash table. Pure data; the service guards it with a lock.
#![forbid(unsafe_code)]

use crate::store::{self, Full, NONE, Store, try_extend, try_push};
use crate::usn_parse::{
    ATTR_DIRECTORY, ATTR_HIDDEN, ATTR_SYSTEM, REASON_FILE_CREATE, REASON_FILE_DELETE, REASON_RENAME_NEW, UsnRec,
};

const TOMB: u32 = u32::MAX;
/// Deepest parent chain followed while ordering an enumeration.
const MAX_CHAIN: usize = 2048;

fn hash(mut k: u64) -> usize {
    k ^= k >> 33;
    k = k.wrapping_mul(0xff51_afd7_ed55_8ccd);
    k ^= k >> 33;
    k = k.wrapping_mul(0xc4ce_b9fe_1a85_ec53);
    k ^= k >> 33;
    k as usize
}

fn zeroed(len: usize) -> Result<Vec<u32>, Full> {
    let mut v = Vec::new();
    v.try_reserve_exact(len)?;
    v.resize(len, 0);
    Ok(v)
}

/// Open-addressed FRN -> value table; 4 bytes a slot because keys live elsewhere (`key_of`).
/// Slots hold value + 1, 0 when empty. At most half full, so every probe ends.
#[derive(Default)]
struct FrnTable {
    slots: Vec<u32>,
    /// Non-empty slots, tombstones included.
    used: usize,
}

impl FrnTable {
    /// Room for `n` entries before the next rebuild.
    fn with_room(n: usize) -> Result<Self, Full> {
        let cap = n.checked_mul(2).and_then(usize::checked_next_power_of_two).ok_or(Full)?.max(1024);
        Ok(Self { slots: zeroed(cap)?, used: 0 })
    }
    fn is_full(&self) -> bool {
        (self.used + 1) * 2 > self.slots.len()
    }
    fn slot(&self, frn: u64, key_of: impl Fn(u32) -> u64) -> Option<usize> {
        let mask = self.slots.len().checked_sub(1)?;
        let mut s = hash(frn) & mask;
        loop {
            match self.slots[s] {
                0 => return None,
                v if v != TOMB && key_of(v - 1) == frn => return Some(s),
                _ => s = (s + 1) & mask,
            }
        }
    }
    fn get(&self, frn: u64, key_of: impl Fn(u32) -> u64) -> Option<u32> {
        self.slot(frn, key_of).map(|s| self.slots[s] - 1)
    }
    /// Inserts or replaces. The table must not be full.
    fn set(&mut self, frn: u64, value: u32, key_of: impl Fn(u32) -> u64) {
        if let Some(s) = self.slot(frn, key_of) {
            self.slots[s] = value + 1;
            return;
        }
        let mask = self.slots.len() - 1;
        let mut s = hash(frn) & mask;
        while self.slots[s] != 0 && self.slots[s] != TOMB {
            s = (s + 1) & mask;
        }
        self.used += usize::from(self.slots[s] == 0);
        self.slots[s] = value + 1;
    }
    fn remove(&mut self, frn: u64, key_of: impl Fn(u32) -> u64) {
        if let Some(s) = self.slot(frn, key_of) {
            self.slots[s] = TOMB;
        }
    }
}

#[derive(Clone, Copy)]
struct Pending {
    frn: u64,
    parent: u64,
    name_off: u32,
    name_len: u16,
    flags: u16,
}

/// Records of a running enumeration. They arrive in MFT order, so children can precede
/// their parents; `finish` turns them into an index.
pub struct Enumeration {
    index: UsnIndex,
    root_frn: u64,
    pend: Vec<Pending>,
    names: Vec<u16>,
}

#[derive(Default)]
pub struct UsnIndex {
    store: Store,
    /// FRN of each record.
    frns: Vec<u64>,
    table: FrnTable,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Applied {
    /// Already known, a rename's old half, or a delete of something unknown.
    Ignored,
    Added,
    Removed,
    Renamed,
    /// Can't be applied incrementally: the volume must be enumerated again.
    Reenumerate,
}

fn flags_from_attrs(a: u32) -> u16 {
    let bit = |attr, flag| if a & attr != 0 { flag } else { 0 };
    bit(ATTR_DIRECTORY, store::DIR) | bit(ATTR_HIDDEN, store::HIDDEN) | bit(ATTR_SYSTEM, store::SYSTEM)
}

impl Enumeration {
    /// `root_name` is e.g. `C:\`; it becomes record 0.
    pub fn new(root_name: &[u16], root_frn: u64) -> Result<Self, Full> {
        let mut index = UsnIndex::default();
        index.add(NONE, root_frn, root_name, store::DIR)?;
        Ok(Self { index, root_frn, pend: Vec::new(), names: Vec::new() })
    }

    pub fn push(&mut self, r: &UsnRec) -> Result<(), Full> {
        // The MFT lists the root directory too; record 0 already stands for it.
        if r.frn == self.root_frn {
            return Ok(());
        }
        let name_off = u32::try_from(self.names.len()).map_err(|_| Full)?;
        let name_len = u16::try_from(r.name.len()).map_err(|_| Full)?;
        try_extend(&mut self.names, r.name.iter().copied())?;
        let flags = flags_from_attrs(r.attrs);
        try_push(&mut self.pend, Pending { frn: r.frn, parent: r.parent_frn, name_off, name_len, flags })
    }

    /// Adds everything, parents before children. Entries whose parent is unknown or part of
    /// a cycle hang off the root.
    pub fn finish(self) -> Result<UsnIndex, Full> {
        let Self { mut index, pend, names, .. } = self;
        let n = pend.len();
        u32::try_from(n).ok().filter(|&n| n < NONE - 1).ok_or(Full)?;
        let frn_of = |i: u32| pend[i as usize].frn;
        let mut by_frn = FrnTable::with_room(n + 1)?;
        for (i, p) in (0u32..).zip(&pend) {
            by_frn.set(p.frn, i, frn_of); // a duplicate FRN keeps the later record
        }
        let mut rec_of = zeroed(n)?; // record of each pending entry; 0 (the root) = not placed
        index.table = FrnTable::with_room(n + 1)?;
        let root_frn = index.frns[0];
        index.table.set(root_frn, 0, |_| root_frn);

        let mut chain: Vec<u32> = Vec::with_capacity(MAX_CHAIN);
        for i in 0..n as u32 {
            if rec_of[i as usize] != 0 {
                continue;
            }
            chain.clear();
            let mut cur = i;
            let mut parent_rec = 0;
            loop {
                chain.push(cur);
                match by_frn.get(pend[cur as usize].parent, frn_of) {
                    None => break, // the root, or unknown
                    Some(p) if p == cur => break,
                    Some(p) if rec_of[p as usize] != 0 => {
                        parent_rec = rec_of[p as usize];
                        break;
                    }
                    Some(_) if chain.len() >= MAX_CHAIN => break, // a cycle, or absurdly deep
                    Some(p) => cur = p,
                }
            }
            for &node in chain.iter().rev() {
                let slot = &mut rec_of[node as usize];
                if *slot == 0 {
                    let p = &pend[node as usize];
                    let off = p.name_off as usize;
                    *slot = index.add(parent_rec, p.frn, &names[off..off + usize::from(p.name_len)], p.flags)?;
                }
                parent_rec = *slot;
            }
        }
        index.store.trim();
        index.frns.shrink_to_fit();
        Ok(index)
    }
}

impl UsnIndex {
    pub fn store(&self) -> &Store {
        &self.store
    }

    /// Live record for an FRN.
    pub fn find(&self, frn: u64) -> Option<u32> {
        let rec = self.table.get(frn, |r| self.frns[r as usize])?;
        (self.store.recs()[rec as usize].flags & store::DELETED == 0).then_some(rec)
    }

    fn add(&mut self, parent: u32, frn: u64, name: &[u16], flags: u16) -> Result<u32, Full> {
        self.frns.try_reserve(1)?;
        if self.table.is_full() {
            self.rebuild_table()?;
        }
        let id = self.store.add(parent, name, flags)?;
        self.frns.push(frn);
        self.table.set(frn, id, |r| self.frns[r as usize]);
        Ok(id)
    }

    /// Drops tombstones. Sized from live records, with room to spare, so churn neither grows
    /// the table without bound nor rebuilds it all the time.
    fn rebuild_table(&mut self) -> Result<(), Full> {
        let live = self.store.live() as usize;
        let mut t = FrnTable::with_room(live + live / 2 + 1)?;
        for (i, r) in (0u32..).zip(self.store.recs()) {
            if r.flags & store::DELETED == 0 {
                t.set(self.frns[i as usize], i, |r| self.frns[r as usize]);
            }
        }
        self.table = t;
        Ok(())
    }

    fn remove(&mut self, rec: u32, frn: u64) {
        self.store.mark_subtree_deleted(rec);
        self.table.remove(frn, |r| self.frns[r as usize]);
    }

    /// Applies one journal record. Replays are harmless: events overlap the enumeration.
    pub fn apply(&mut self, r: &UsnRec) -> Applied {
        self.try_apply(r).unwrap_or(Applied::Reenumerate)
    }

    fn try_apply(&mut self, r: &UsnRec) -> Result<Applied, Full> {
        if r.reason & REASON_FILE_DELETE != 0 {
            return Ok(match self.find(r.frn) {
                None | Some(0) => Applied::Ignored, // never the root
                Some(rec) => {
                    self.remove(rec, r.frn);
                    Applied::Removed
                }
            });
        }
        if r.reason & (REASON_FILE_CREATE | REASON_RENAME_NEW) == 0 {
            return Ok(Applied::Ignored);
        }
        let Some(parent) = self.find(r.parent_frn) else { return Ok(Applied::Reenumerate) };
        let flags = flags_from_attrs(r.attrs);
        let Some(rec) = self.find(r.frn) else {
            self.add(parent, r.frn, &r.name, flags)?;
            return Ok(Applied::Added);
        };
        let old = self.store.recs()[rec as usize];
        // Exact comparison: the C service compared folded names here, so a rename that only
        // changed case or accents kept the old name (and then failed the visibility check).
        if old.parent == parent && self.store.name(&old) == r.name {
            return Ok(Applied::Ignored);
        }
        if self.store.rename(rec, parent, &r.name)? {
            return Ok(Applied::Renamed);
        }
        // Moved under a record that sits later in the store. A file can be re-added there; a
        // directory can't without breaking parent < child for its contents.
        if old.flags & store::DIR != 0 {
            return Ok(Applied::Reenumerate);
        }
        self.remove(rec, r.frn);
        self.add(parent, r.frn, &r.name, flags)?;
        Ok(Applied::Renamed)
    }
}

#[cfg(test)]
pub mod tests {
    use super::*;
    use crate::testutil::{Reader, Rng, golden, wide};
    use crate::usn_parse::REASON_RENAME_OLD;

    pub const ROOT: u64 = 5;
    const CLOSE: u32 = 0x8000_0000;

    pub fn rec(frn: u64, parent_frn: u64, reason: u32, attrs: u32, name: &str) -> UsnRec {
        UsnRec { frn, parent_frn, usn: 1, reason, attrs, name: wide(name) }
    }
    pub fn index(recs: &[UsnRec]) -> UsnIndex {
        let mut e = Enumeration::new(&wide("C:\\"), ROOT).unwrap();
        for r in recs {
            e.push(r).unwrap();
        }
        e.finish().unwrap()
    }
    pub fn path_of(ix: &UsnIndex, frn: u64) -> String {
        let mut p = vec![];
        match ix.find(frn) {
            Some(r) if ix.store().full_path(r, 32767, &mut p) => String::from_utf16_lossy(&p),
            _ => String::new(),
        }
    }
    fn invariants(ix: &UsnIndex) {
        let recs = ix.store().recs();
        for (i, r) in recs.iter().enumerate() {
            assert!(r.parent == NONE || (r.parent as usize) < i, "parent index below child");
        }
        assert_eq!(recs.iter().filter(|r| r.flags & store::DELETED == 0).count(), ix.store().live() as usize);
    }

    #[test]
    fn enumeration() {
        let ix = index(&[
            rec(40, 30, 0, 0, "deep.txt"),
            rec(30, 20, 0, ATTR_DIRECTORY, "Sub"),
            rec(ROOT, ROOT, 0, ATTR_DIRECTORY, "."),
            rec(20, ROOT, 0, ATTR_DIRECTORY, "Docs"),
            rec(50, ROOT, 0, ATTR_HIDDEN | ATTR_SYSTEM, "$MFT"),
            rec(60, 999, 0, 0, "orphan"),
        ]);
        assert_eq!(path_of(&ix, 40), "C:\\Docs\\Sub\\deep.txt", "child fed before its parents");
        assert_eq!(path_of(&ix, 20), "C:\\Docs");
        assert_eq!(path_of(&ix, 60), "C:\\orphan", "unknown parent hangs off the root");
        assert_eq!(path_of(&ix, ROOT), "C:\\", "not '.'");
        assert_eq!(ix.store().count(), 6);
        let flags = |frn| ix.store().recs()[ix.find(frn).unwrap() as usize].flags;
        assert_eq!((flags(50), flags(30), flags(40)), (store::HIDDEN | store::SYSTEM, store::DIR, 0));
        assert_eq!(ix.find(12345), None);
        invariants(&ix);
    }

    #[test]
    fn cycles_and_deep_chains_terminate() {
        let ix = index(&[
            rec(70, 71, 0, ATTR_DIRECTORY, "a"),
            rec(71, 70, 0, ATTR_DIRECTORY, "b"),
            rec(72, 72, 0, 0, "self"),
        ]);
        assert!([70, 71, 72].iter().all(|&f| ix.find(f).is_some()));
        invariants(&ix);
        let deep: Vec<_> = (0..5000).map(|i| rec(100 + i, 101 + i, 0, ATTR_DIRECTORY, "d")).collect();
        let ix = index(&deep);
        assert_eq!(ix.store().live(), 5001);
        invariants(&ix);
    }

    #[test]
    fn apply_events() {
        let mut ix = index(&[
            rec(20, ROOT, 0, ATTR_DIRECTORY, "Docs"),
            rec(30, 20, 0, ATTR_DIRECTORY, "Sub"),
            rec(40, 30, 0, 0, "deep.txt"),
        ]);
        let (create, new, del) = (REASON_FILE_CREATE, REASON_RENAME_NEW, REASON_FILE_DELETE);
        let dir = ATTR_DIRECTORY;
        let mut go = |r: UsnRec, want: Applied, frn: u64, path: &str| {
            assert_eq!(ix.apply(&r), want, "{r:?}");
            assert_eq!(path_of(&ix, frn), path, "{r:?}");
            invariants(&ix);
        };
        use Applied::*;
        go(rec(100, 20, create, 0, "New.txt"), Added, 100, "C:\\Docs\\New.txt");
        go(rec(100, 20, create, 0, "New.txt"), Ignored, 100, "C:\\Docs\\New.txt");
        go(rec(101, 9999, create, 0, "lost.txt"), Reenumerate, 101, "");
        go(rec(100, 20, REASON_RENAME_OLD, 0, "New.txt"), Ignored, 100, "C:\\Docs\\New.txt");
        go(rec(100, 20, CLOSE, 0, "Other"), Ignored, 100, "C:\\Docs\\New.txt");
        go(rec(100, 20, new, 0, "Renamed.txt"), Renamed, 100, "C:\\Docs\\Renamed.txt");
        go(rec(30, 20, new, dir, "Renamed Dir"), Renamed, 40, "C:\\Docs\\Renamed Dir\\deep.txt");
        go(rec(30, ROOT, new, dir, "Moved"), Renamed, 40, "C:\\Moved\\deep.txt");
        go(rec(200, ROOT, create, dir, "Later"), Added, 200, "C:\\Later");
        go(rec(30, 200, new, dir, "Moved"), Reenumerate, 40, "C:\\Moved\\deep.txt");
        go(rec(40, 200, new, 0, "deep.txt"), Renamed, 40, "C:\\Later\\deep.txt");
        go(rec(100, 20, del | CLOSE, 0, "Renamed.txt"), Removed, 100, "");
        go(rec(100, 20, del, 0, "Renamed.txt"), Ignored, 100, "");
        go(rec(300, 20, create | del, 0, "tmp"), Ignored, 300, "");
        go(rec(100, 20, create, 0, "Back.txt"), Added, 100, "C:\\Docs\\Back.txt");
        go(rec(30, ROOT, del, dir, "Moved"), Removed, 30, "");
        go(rec(ROOT, ROOT, del, dir, "x"), Ignored, ROOT, "C:\\");
        go(rec(20, ROOT, del, dir, "Docs"), Removed, 100, ""); // takes its subtree along
    }

    /// Fixed relative to usn_index.c, which ignored these.
    #[test]
    fn case_and_accent_renames_apply() {
        let mut ix = index(&[rec(20, ROOT, 0, 0, "café.txt")]);
        assert_eq!(ix.apply(&rec(20, ROOT, REASON_RENAME_NEW, 0, "cafe.txt")), Applied::Renamed);
        assert_eq!(ix.apply(&rec(20, ROOT, REASON_RENAME_NEW, 0, "Cafe.txt")), Applied::Renamed);
        assert_eq!(path_of(&ix, 20), "C:\\Cafe.txt");
    }

    /// Create/delete churn must not grow the FRN table: tombstones are not live entries.
    #[test]
    fn table_stays_bounded_under_churn() {
        let mut ix = index(&[]);
        for i in 0..200_000u64 {
            ix.apply(&rec(100 + i, ROOT, REASON_FILE_CREATE, 0, "t"));
            ix.apply(&rec(100 + i, ROOT, REASON_FILE_DELETE, 0, "t"));
        }
        assert_eq!(ix.table.slots.len(), 1024);
        assert!(ix.store().needs_rebuild());
    }

    /// Random enumerations and event streams: every result and the final store, record by
    /// record, must equal what usn_index.c produced.
    #[test]
    fn matches_c_index() {
        let data = golden("usn.bin");
        let mut g = Reader::new(&data);
        for _ in 0..g.u32() {
            let n = g.u32() as usize; // skip the parser section
            g.bytes(n);
            let rc = g.u32();
            g.u32();
            if rc == 1 {
                g.bytes(32);
                g.wstr();
            }
        }
        fn read(g: &mut Reader) -> UsnRec {
            let (frn, parent_frn, reason, attrs) = (g.u64(), g.u64(), g.u32(), g.u32());
            UsnRec { frn, parent_frn, usn: 0, reason, attrs, name: g.wstr() }
        }
        let results = [Applied::Ignored, Applied::Added, Applied::Removed, Applied::Renamed, Applied::Reenumerate];
        let mut seen = [0; 5];
        for s in 0..g.u32() {
            let recs: Vec<_> = (0..g.u32()).map(|_| read(&mut g)).collect();
            assert_eq!(g.u8(), 1);
            let mut ix = index(&recs);
            for i in 0..g.u32() {
                let r = read(&mut g);
                let (want, reenum, compact) = (g.u8(), g.u8() != 0, g.u8() != 0);
                let got = ix.apply(&r);
                assert_eq!(got, results[usize::from(want)], "scenario {s} op {i}: {r:?}");
                assert_eq!(got == Applied::Reenumerate, reenum);
                assert_eq!(ix.store().needs_rebuild(), compact);
                seen[usize::from(want)] += 1;
            }
            assert_eq!((ix.store().count(), ix.store().live()), (g.u32(), g.u32()), "scenario {s}");
            for (i, r) in ix.store().recs().iter().enumerate() {
                assert_eq!((r.parent, r.flags), (g.u32(), g.u16()), "scenario {s} rec {i}");
                assert_eq!(ix.store().name(r), g.wstr(), "scenario {s} rec {i}");
            }
            for frn in 0..g.u32() {
                assert_eq!(ix.find(frn.into()).unwrap_or(NONE), g.u32(), "scenario {s} frn {frn}");
            }
            invariants(&ix);
        }
        assert!(g.is_empty());
        assert!(seen.iter().all(|&n| n > 50), "{seen:?}");
    }

    /// Long random streams, far past several table rebuilds, checked against a plain map.
    #[test]
    fn matches_a_simple_model() {
        let mut rng = Rng(77);
        let mut ix = index(&[]);
        let mut model = std::collections::HashMap::new();
        for _ in 0..60_000 {
            let frn = 100 + u64::from(rng.below(3000));
            let name = format!("n{}", rng.below(50));
            if rng.below(2) == 0 {
                ix.apply(&rec(frn, ROOT, REASON_FILE_CREATE, 0, &name));
                model.insert(frn, format!("C:\\{name}"));
            } else {
                ix.apply(&rec(frn, ROOT, REASON_FILE_DELETE, 0, &name));
                model.remove(&frn);
            }
        }
        for frn in 100..3100 {
            assert_eq!(path_of(&ix, frn), model.get(&frn).cloned().unwrap_or_default());
        }
        invariants(&ix);
    }
}
