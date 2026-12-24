//! Filename search: file_search_run() from file_search.c with the same scores and order.
//! Pure CPU over a `Store`; no I/O.
#![forbid(unsafe_code)]

use crate::fold::fold_char;
use crate::store::{self, NONE, Store};

pub const MAX_HITS: usize = 256;
const MIN_QUERY: usize = 2;
const MAX_QUERY: usize = 511;
const MAX_TERMS: usize = 8;
/// Longest path a path term is matched against.
const MAX_PATH: usize = 32767;

const EXACT: i32 = 1000;
const EXACT_NOEXT: i32 = 950;
const PREFIX: i32 = 700;
const WORD_START: i32 = 500;
const SUBSTRING: i32 = 300;
const PATH_ENDS: i32 = 700;
const PATH: i32 = 500;
const DIR_BONUS: i32 = 50;
const HIDDEN_PENALTY: i32 = 100;
const DEPTH_PENALTY: i32 = 2;
const DEPTH_CAP: i32 = 60;
/// Percentage of the score kept inside one of `SYSTEM_FOLDERS`.
const SYSTEM_PCT: i32 = 65;
/// Folded names of the folders at the top of a drive that hold Windows' own files.
const SYSTEM_FOLDERS: [&str; 5] = ["windows", "windows.old", "programdata", "$recycle.bin", "system volume information"];

const SPACE: u16 = b' ' as u16;
const TAB: u16 = b'\t' as u16;
const DOT: u16 = b'.' as u16;
const BACKSLASH: u16 = b'\\' as u16;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Hit {
    pub rec: u32,
    pub score: i32,
}

/// Which UTF-16 units count as alphanumeric (the CRT's `iswalnum`), one bit each. Supplied
/// by the caller because above U+00FF the CRT asks Windows' own character tables.
pub struct Alnum(pub Box<[u64; 1024]>);

impl Alnum {
    #[inline]
    fn has(&self, c: u16) -> bool {
        self.0[usize::from(c >> 6)] >> (c & 63) & 1 != 0
    }
}

struct Query {
    names: Vec<Vec<u16>>,
    /// Terms with a backslash match against the full path.
    paths: Vec<Vec<u16>>,
}

impl Query {
    fn parse(text: &[u16]) -> Option<Self> {
        let blank = |c: &u16| *c == SPACE || *c == TAB;
        let start = text.iter().position(|c| !blank(c))?;
        let end = text.iter().rposition(|c| !blank(c))? + 1;
        let text = &text[start..end];
        if text.len() < MIN_QUERY {
            return None;
        }
        let folded: Vec<u16> = text[..text.len().min(MAX_QUERY)]
            .iter()
            .map(|&c| if c == u16::from(b'/') { BACKSLASH } else { fold_char(c) })
            .collect();
        let (paths, names) = folded
            .split(blank)
            .filter(|t| !t.is_empty())
            .take(MAX_TERMS)
            .map(<[u16]>::to_vec)
            .partition(|t: &Vec<u16>| t.contains(&BACKSLASH));
        Some(Self { names, paths })
    }
}

/// Score of term `t` in folded name `f`; None if absent.
#[inline]
fn name_score(f: &[u16], is_dir: bool, t: &[u16], alnum: &Alnum) -> Option<i32> {
    if f.starts_with(t) {
        let rest = &f[t.len()..];
        return Some(match rest.first() {
            None => EXACT,
            Some(&DOT) if !is_dir && !rest[1..].contains(&DOT) => EXACT_NOEXT,
            _ => PREFIX,
        });
    }
    let first = *t.first()?;
    let last_start = f.len().checked_sub(t.len())?;
    let mut best = None;
    for i in 1..=last_start {
        if f[i] == first && f[i..].starts_with(t) {
            if !alnum.has(f[i - 1]) {
                return Some(WORD_START); // the best a non-prefix match can do
            }
            best = Some(SUBSTRING);
        }
    }
    best
}

fn is_system_folder(f: &[u16]) -> bool {
    SYSTEM_FOLDERS.iter().any(|n| n.encode_utf16().eq(f.iter().copied()))
}

fn eval(s: &Store, rec: u32, r: &store::Rec, q: &Query, alnum: &Alnum, path: &mut Vec<u16>) -> Option<i32> {
    if r.flags & (store::DELETED | store::SKIPPED) != 0 {
        return None;
    }
    let is_dir = r.flags & store::DIR != 0;
    let f = s.folded(r);
    let mut score = i32::MAX;
    for t in &q.names {
        score = score.min(name_score(f, is_dir, t, alnum)?);
    }
    let exact = score == EXACT;
    if !q.paths.is_empty() {
        // Built only for records whose name already satisfied every name term.
        if !s.full_path(rec, MAX_PATH, path) {
            return None;
        }
        path.iter_mut().for_each(|c| *c = fold_char(*c));
        for t in &q.paths {
            let at = path.windows(t.len()).position(|w| w == t)?;
            score = score.min(if at + t.len() == path.len() { PATH_ENDS } else { PATH });
        }
    }
    let mut penalty = 0;
    // `top` is the ancestor (or the record itself) directly under the root.
    let (mut root, mut top) = (rec, rec);
    let mut p = r.parent;
    while p != NONE {
        penalty = DEPTH_CAP.min(penalty + DEPTH_PENALTY);
        (top, root) = (root, p);
        let above = &s.recs()[p as usize];
        if above.flags & store::SKIPPED != 0 {
            return None;
        }
        p = above.parent;
    }
    score -= penalty;
    if is_dir && exact {
        score += DIR_BONUS;
    }
    if r.flags & (store::HIDDEN | store::SYSTEM) != 0 {
        score -= HIDDEN_PENALTY;
    }
    // Only under a drive root ("C:\\"), as in file_search.c.
    let root_name = s.folded(&s.recs()[root as usize]);
    if top != rec
        && root_name.len() == 3
        && root_name[1] == u16::from(b':')
        && is_system_folder(s.folded(&s.recs()[top as usize]))
    {
        score = score * SYSTEM_PCT / 100;
    }
    Some(score)
}

/// Up to `MAX_HITS` best records: score descending, then record ascending.
pub fn run(s: &Store, query: &[u16], alnum: &Alnum) -> Vec<Hit> {
    let mut hits: Vec<Hit> = Vec::with_capacity(MAX_HITS + 1);
    let Some(q) = Query::parse(query) else { return hits };
    let mut path = Vec::new();
    for (rec, r) in (0u32..).zip(s.recs()) {
        let Some(score) = eval(s, rec, r, &q, alnum, &mut path) else { continue };
        if hits.len() == MAX_HITS && hits[MAX_HITS - 1].score >= score {
            continue;
        }
        // Records come in ascending order, so an equal score goes after its peers.
        let at = hits.partition_point(|h| h.score >= score);
        hits.insert(at, Hit { rec, score });
        hits.truncate(MAX_HITS);
    }
    hits
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::testutil::{Reader, golden, wide, xcheck};
    use crate::win::nls::alnum_table;

    #[test]
    fn fold_and_latin1_classes_match_c() {
        let data = golden("fold.bin");
        let mut g = Reader::new(&data);
        let map: std::collections::HashMap<u16, u16> = (0..g.u32()).map(|_| (g.u16(), g.u16())).collect();
        for c in 0..=u16::MAX {
            assert_eq!(fold_char(c), *map.get(&c).unwrap_or(&c), "U+{c:04X}");
        }
        let alnum = alnum_table();
        for c in 0..256 {
            assert_eq!(alnum.has(c), g.u8() != 0, "U+{c:04X}");
        }
        assert!(g.is_empty());
    }

    /// All of UTF-16 against the CRT on this machine (its tables vary by Windows version, so
    /// they aren't a checked-in file).
    #[test]
    fn alnum_matches_the_crt() {
        let Some(mut c) = xcheck() else { return };
        let out = c.arg("alnum").output().unwrap().stdout;
        assert_eq!(out.len(), 8192);
        let alnum = alnum_table();
        for c in 0..=u16::MAX {
            assert_eq!(alnum.has(c), out[usize::from(c >> 3)] >> (c & 7) & 1 != 0, "U+{c:04X}");
        }
    }

    /// 1200 queries over four stores: exact, prefix, word, substring, accents, non-Latin
    /// scripts, typos, path terms, hundreds of ties, over-long term lists.
    #[test]
    fn matches_c_search() {
        let data = golden("search.bin");
        let mut g = Reader::new(&data);
        let alnum = alnum_table();
        let (mut empty, mut capped) = (0, 0);
        for st in 0..g.u32() {
            let mut s = Store::default();
            let mut deleted = vec![];
            for i in 0..g.u32() {
                let (parent, flags) = (g.u32(), g.u16());
                assert_eq!(s.add(parent, &g.wstr(), flags), Ok(i));
                if flags & store::DELETED != 0 {
                    deleted.push(i);
                }
            }
            deleted.iter().for_each(|&i| s.mark_deleted(i));
            for _ in 0..g.u32() {
                let q = g.wstr();
                let (n, want_hash) = (g.u32() as usize, g.u32());
                let hits = run(&s, &q, &alnum);
                let text = String::from_utf16_lossy(&q);
                for h in hits.iter().take(n.min(8)) {
                    assert_eq!((h.rec, h.score), (g.u32(), g.u32().cast_signed()), "store {st} {text:?}");
                }
                assert_eq!(hits.len(), n, "store {st} {text:?}");
                let hash = hits.iter().flat_map(|h| [h.rec, h.score.cast_unsigned()]).fold(2_166_136_261u32, |x, v| (x ^ v).wrapping_mul(16_777_619));
                assert_eq!(hash, want_hash, "store {st} {text:?}");
                empty += usize::from(n == 0);
                capped += usize::from(n == MAX_HITS);
            }
        }
        assert!(g.is_empty());
        assert!(empty > 100 && empty < 700 && capped > 50, "{empty} {capped}");
    }

    #[test]
    fn node_modules_is_left_out() {
        let alnum = alnum_table();
        let mut s = Store::default();
        let root = s.add(NONE, &wide("C:\\"), store::DIR).unwrap();
        let dir = s.add(root, &wide("Node_Modules"), store::DIR).unwrap();
        let pkg = s.add(dir, &wide("pkg"), store::DIR).unwrap();
        s.add(pkg, &wide("index.js"), 0).unwrap();
        assert!(run(&s, &wide("index"), &alnum).is_empty());
        assert!(run(&s, &wide("node_mod"), &alnum).is_empty());
        assert_eq!(s.rename(dir, root, &wide("kept")), Ok(true));
        assert_eq!(run(&s, &wide("index"), &alnum).len(), 1, "a renamed folder counts again");
    }

    #[test]
    fn tiers() {
        let alnum = alnum_table();
        let score = |f: &str, dir, t: &str| name_score(&wide(f), dir, &wide(t), &alnum);
        assert_eq!(score("report.txt", false, "report.txt"), Some(EXACT));
        assert_eq!(score("report.txt", false, "report"), Some(EXACT_NOEXT));
        assert_eq!(score("report.txt", true, "report"), Some(PREFIX), "directories have no extension");
        assert_eq!(score("report.tar.gz", false, "report"), Some(PREFIX));
        assert_eq!(score("my-report", false, "report"), Some(WORD_START));
        assert_eq!(score("myreport-report", false, "report"), Some(WORD_START));
        assert_eq!(score("myreport", false, "report"), Some(SUBSTRING));
        assert_eq!(score("rep", false, "report"), None);
        for q in ["r", "  r  ", "", " \t "] {
            assert!(Query::parse(&wide(q)).is_none(), "{q:?}");
        }
    }
}
