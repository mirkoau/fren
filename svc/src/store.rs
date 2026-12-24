//! Compact file tree: 16-byte records plus one name pool, in original and folded case.
//! file_store.c without what the service never used (child lookup map, compaction,
//! persistence), so it is smaller. Limits are errors, never panics or wrap-around.
#![forbid(unsafe_code)]

use crate::fold::fold_char;

pub const DIR: u16 = 0x1;
pub const DELETED: u16 = 0x2;
pub const HIDDEN: u16 = 0x4;
pub const SYSTEM: u16 = 0x8;
/// A folder whose contents fren never lists (file_crawl_skip_name). Set here, from the name.
pub const SKIPPED: u16 = 0x10;

/// "No record": the parent of the root.
pub const NONE: u32 = u32::MAX;
const BACKSLASH: u16 = b'\\' as u16;
const MAX_PATH_DEPTH: usize = 4096;
/// Superseded names (in UTF-16 units) tolerated before `needs_rebuild`, whatever the size.
const DEAD_NAMES_MIN: usize = 1 << 20;

/// Out of memory or out of 32-bit ids/offsets. The caller drops the index and retries.
#[derive(Debug, PartialEq, Eq)]
pub struct Full;

impl From<std::collections::TryReserveError> for Full {
    fn from(_: std::collections::TryReserveError) -> Self {
        Full
    }
}

pub fn try_push<T>(v: &mut Vec<T>, x: T) -> Result<(), Full> {
    v.try_reserve(1)?;
    v.push(x);
    Ok(())
}

pub fn try_extend(v: &mut Vec<u16>, s: impl ExactSizeIterator<Item = u16>) -> Result<(), Full> {
    v.try_reserve(s.len())?;
    v.extend(s);
    Ok(())
}

/// Invariant: `parent` is `NONE` or lower than the record's own index, so parent chains
/// always end and a subtree lies entirely after its root.
#[derive(Clone, Copy, Debug)]
pub struct Rec {
    pub parent: u32,
    name_off: u32,
    /// Live direct children; lets the usual directory delete (already empty) skip the sweep.
    children: u32,
    name_len: u16,
    pub flags: u16,
}

#[derive(Default)]
pub struct Store {
    recs: Vec<Rec>,
    names: Vec<u16>,
    folded: Vec<u16>,
    live: u32,
    dead_names: usize,
}

impl Store {
    pub fn recs(&self) -> &[Rec] {
        &self.recs
    }
    pub fn count(&self) -> u32 {
        self.recs.len() as u32 // add() keeps this below NONE
    }
    pub fn live(&self) -> u32 {
        self.live
    }
    fn range(r: &Rec) -> std::ops::Range<usize> {
        let off = r.name_off as usize;
        off..off + usize::from(r.name_len)
    }
    pub fn name(&self, r: &Rec) -> &[u16] {
        &self.names[Self::range(r)]
    }
    #[inline]
    pub fn folded(&self, r: &Rec) -> &[u16] {
        &self.folded[Self::range(r)]
    }

    /// Appends a name to both pools; (offset, length).
    fn push_name(&mut self, name: &[u16]) -> Result<(u32, u16), Full> {
        let off = u32::try_from(self.names.len()).map_err(|_| Full)?;
        let len = u16::try_from(name.len()).ok().filter(|&n| n > 0).ok_or(Full)?;
        off.checked_add(len.into()).ok_or(Full)?;
        // Reserve both first, so the pools can't end up with different lengths.
        self.names.try_reserve(name.len())?;
        self.folded.try_reserve(name.len())?;
        self.names.extend_from_slice(name);
        self.folded.extend(name.iter().map(|&c| fold_char(c)));
        Ok((off, len))
    }

    /// `parent` must be `NONE` or an existing record.
    pub fn add(&mut self, parent: u32, name: &[u16], flags: u16) -> Result<u32, Full> {
        if self.recs.len() >= NONE as usize - 1 || (parent != NONE && parent >= self.count()) {
            return Err(Full);
        }
        self.recs.try_reserve(1)?;
        let (name_off, name_len) = self.push_name(name)?;
        let id = self.count();
        self.recs.push(Rec { parent, name_off, children: 0, name_len, flags: Self::with_skipped(flags & !DELETED, name) });
        self.live += 1;
        self.child_count(parent, true);
        Ok(id)
    }

    fn with_skipped(flags: u16, name: &[u16]) -> u16 {
        let skipped = flags & DIR != 0 && name.iter().map(|&c| fold_char(c)).eq("node_modules".encode_utf16());
        flags & !SKIPPED | if skipped { SKIPPED } else { 0 }
    }

    fn child_count(&mut self, parent: u32, up: bool) {
        if parent != NONE {
            let c = &mut self.recs[parent as usize].children;
            *c = if up { *c + 1 } else { *c - 1 };
        }
    }

    pub fn mark_deleted(&mut self, rec: u32) {
        let r = &mut self.recs[rec as usize];
        if r.flags & DELETED == 0 {
            r.flags |= DELETED;
            let parent = r.parent;
            self.live -= 1;
            self.child_count(parent, false);
        }
    }

    /// Marks `rec` and all its descendants. O(1) for a directory without live children.
    pub fn mark_subtree_deleted(&mut self, rec: u32) {
        self.mark_deleted(rec);
        if self.recs[rec as usize].children == 0 {
            return;
        }
        for i in rec + 1..self.count() {
            let p = self.recs[i as usize].parent;
            if p != NONE && p >= rec && self.recs[p as usize].flags & DELETED != 0 {
                self.mark_deleted(i);
            }
        }
    }

    /// Renames/moves a live record in place, so a directory's children follow. Ok(false),
    /// changing nothing, if `parent` isn't below `rec` (which the invariant needs).
    pub fn rename(&mut self, rec: u32, parent: u32, name: &[u16]) -> Result<bool, Full> {
        let old = self.recs[rec as usize];
        if old.flags & DELETED != 0 || parent >= rec {
            return Ok(false);
        }
        let (name_off, name_len) = self.push_name(name)?;
        self.dead_names += usize::from(old.name_len);
        self.child_count(old.parent, false);
        self.child_count(parent, true);
        self.recs[rec as usize] = Rec { parent, name_off, name_len, flags: Self::with_skipped(old.flags, name), ..old };
        Ok(true)
    }

    /// Writes `C:\a\b\name` into `out`. False if it needs more than `max` units.
    pub fn full_path(&self, rec: u32, max: usize, out: &mut Vec<u16>) -> bool {
        // Built backwards: names from the leaf up, reversed at the end.
        out.clear();
        let mut at = rec;
        for _ in 0..MAX_PATH_DEPTH {
            let r = &self.recs[at as usize];
            let name = self.name(r);
            if out.len() + name.len() > max {
                return false;
            }
            out.extend(name.iter().rev());
            if r.parent == NONE {
                out.reverse();
                return true;
            }
            at = r.parent;
            if self.name(&self.recs[at as usize]).last() != Some(&BACKSLASH) {
                out.push(BACKSLASH);
            }
        }
        false
    }

    /// Too much slack: over 25% of the records are deleted, or over 25% of the name pool
    /// belongs to names that were renamed away. The service re-enumerates.
    pub fn needs_rebuild(&self) -> bool {
        let deleted = u64::from(self.count() - self.live);
        deleted * 4 > u64::from(self.count())
            || (self.dead_names > DEAD_NAMES_MIN && self.dead_names * 4 > self.names.len())
    }

    pub fn trim(&mut self) {
        self.recs.shrink_to_fit();
        self.names.shrink_to_fit();
        self.folded.shrink_to_fit();
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::testutil::wide;

    fn path(s: &Store, rec: u32) -> String {
        let mut p = vec![];
        assert!(s.full_path(rec, 32767, &mut p));
        String::from_utf16(&p).unwrap()
    }
    fn add(s: &mut Store, parent: u32, name: &str, flags: u16) -> u32 {
        s.add(parent, &wide(name), flags).unwrap()
    }

    #[test]
    fn tree_and_paths() {
        assert_eq!(size_of::<Rec>(), 16);
        let mut s = Store::default();
        let root = add(&mut s, NONE, "C:\\", DIR);
        let users = add(&mut s, root, "Users", DIR);
        let doc = add(&mut s, users, "Report.TXT", 0);
        let other = add(&mut s, NONE, "D:\\data", DIR);
        let f = add(&mut s, other, "a.bin", HIDDEN | DELETED);
        assert_eq!(path(&s, doc), "C:\\Users\\Report.TXT");
        assert_eq!(path(&s, f), "D:\\data\\a.bin", "root without a trailing backslash");
        assert_eq!(path(&s, root), "C:\\");
        assert_eq!((s.live(), s.count()), (5, 5), "DELETED can't be passed in");
        assert_eq!(s.folded(&s.recs()[doc as usize]), wide("report.txt"));
        assert_eq!(s.add(999, &wide("x"), 0), Err(Full), "bad parent");
        assert_eq!(s.add(root, &[], 0), Err(Full), "empty name");
        assert_eq!(s.add(root, &vec![65; 65536], 0), Err(Full), "over-long name");
        let mut p = vec![];
        assert!(!s.full_path(doc, 18, &mut p) && s.full_path(doc, 19, &mut p));
    }

    #[test]
    fn delete_and_subtree() {
        let mut s = Store::default();
        let root = add(&mut s, NONE, "C:\\", DIR);
        let d = add(&mut s, root, "d", DIR);
        let inner = add(&mut s, d, "inner", DIR);
        let f = add(&mut s, inner, "f.txt", 0);
        let other = add(&mut s, root, "other", 0);
        s.mark_deleted(other);
        s.mark_deleted(other);
        assert_eq!(s.live(), 4, "idempotent");
        let again = add(&mut s, root, "other", 0);
        s.mark_subtree_deleted(d);
        let gone = |s: &Store, r: u32| s.recs()[r as usize].flags & DELETED != 0;
        assert!(gone(&s, d) && gone(&s, inner) && gone(&s, f));
        assert!(!gone(&s, root) && !gone(&s, again));
        assert_eq!(s.live(), 2);
        assert!(s.needs_rebuild(), "4 of 6 deleted");
    }

    #[test]
    fn rename_moves_in_place() {
        let mut s = Store::default();
        let root = add(&mut s, NONE, "C:\\", DIR);
        let a = add(&mut s, root, "a", DIR);
        let b = add(&mut s, a, "b.txt", 0);
        assert_eq!(s.rename(b, root, &wide("c.TXT")), Ok(true));
        assert_eq!(path(&s, b), "C:\\c.TXT");
        assert_eq!(s.rename(a, b, &wide("x")), Ok(false), "parent above the record");
        assert_eq!(s.rename(a, NONE, &wide("x")), Ok(false), "can't create a root");
        assert_eq!(s.rename(a, root, &[]), Err(Full));
        s.mark_subtree_deleted(a); // empty by now
        assert_eq!((s.live(), path(&s, b)), (2, "C:\\c.TXT".into()));
        assert_eq!(s.rename(a, root, &wide("x")), Ok(false), "deleted");
    }

    /// file_store.c never reclaimed renamed-away names, so a rename loop grew it forever.
    #[test]
    fn rename_slack_asks_for_a_rebuild() {
        let mut s = Store::default();
        let root = add(&mut s, NONE, "C:\\", DIR);
        let f = add(&mut s, root, "f", 0);
        let long = [97u16; 255];
        let mut n = 0;
        while !s.needs_rebuild() {
            s.rename(f, root, &long).unwrap();
            n += 1;
            assert!(n < 5000);
        }
        assert!(n > 4000, "{n}");
    }
}
