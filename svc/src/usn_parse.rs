//! Parsing of USN_RECORD_V2 buffers (FSCTL_ENUM_USN_DATA / FSCTL_READ_USN_JOURNAL output).
#![forbid(unsafe_code)]

pub const REASON_FILE_CREATE: u32 = 0x0000_0100;
pub const REASON_FILE_DELETE: u32 = 0x0000_0200;
pub const REASON_RENAME_OLD: u32 = 0x0000_1000;
pub const REASON_RENAME_NEW: u32 = 0x0000_2000;

pub const ATTR_HIDDEN: u32 = 0x2;
pub const ATTR_SYSTEM: u32 = 0x4;
pub const ATTR_DIRECTORY: u32 = 0x10;

/// NTFS limit, in UTF-16 units.
pub const MAX_NAME: usize = 255;
const V2_HEADER_SIZE: usize = 60;

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct UsnRec {
    pub frn: u64,
    pub parent_frn: u64,
    pub usn: i64,
    pub reason: u32,
    pub attrs: u32,
    /// 1..=MAX_NAME units, none of them NUL or a backslash.
    pub name: Vec<u16>,
}

#[derive(Debug, PartialEq, Eq)]
pub enum Parsed {
    Record,
    /// Well-formed but not indexed: another major version, or a name that could make a
    /// rebuilt path mean something else ("." / "..", or one of / : * ? " < > | or a control
    /// character, all creatable through the native API).
    Skip,
}

/// Truncated, bad length or offsets, or an impossible name: the buffer can't be trusted.
#[derive(Debug, PartialEq, Eq)]
pub struct Malformed;

fn at<const N: usize>(buf: &[u8], off: usize) -> Option<[u8; N]> {
    buf.get(off..off.checked_add(N)?)?.try_into().ok()
}

/// The leading 8 bytes of an ENUM / READ output: the next start FRN / USN.
pub fn buffer_header(buf: &[u8]) -> Option<u64> {
    at(buf, 0).map(u64::from_le_bytes)
}

/// Parses the record at the start of `buf` into `out` (its name buffer is reused; `out` is
/// only meaningful after `Parsed::Record`) and returns how far to advance.
pub fn parse_record(buf: &[u8], out: &mut UsnRec) -> Result<(Parsed, usize), Malformed> {
    let u16_at = |off| at(buf, off).map(u16::from_le_bytes).ok_or(Malformed);
    let u32_at = |off| at(buf, off).map(u32::from_le_bytes).ok_or(Malformed);
    let u64_at = |off| at(buf, off).map(u64::from_le_bytes).ok_or(Malformed);

    let rlen = u32_at(0)? as usize;
    // Never straddles the buffer, is 8-byte aligned and holds at least length + version.
    // rlen >= 8 also means the caller always makes progress.
    if rlen < 8 || rlen > buf.len() || !rlen.is_multiple_of(8) {
        return Err(Malformed);
    }
    if u16_at(4)? != 2 {
        return Ok((Parsed::Skip, rlen));
    }
    if rlen < V2_HEADER_SIZE {
        return Err(Malformed);
    }
    let nlen = usize::from(u16_at(56)?);
    let noff = usize::from(u16_at(58)?);
    if nlen == 0 || !nlen.is_multiple_of(2) || nlen > MAX_NAME * 2 || noff < V2_HEADER_SIZE || noff + nlen > rlen {
        return Err(Malformed);
    }

    out.name.clear();
    let mut illegal = false;
    for &pair in buf.get(noff..noff + nlen).ok_or(Malformed)?.as_chunks::<2>().0 {
        let c = u16::from_le_bytes(pair);
        if c == 0 || c == u16::from(b'\\') {
            return Err(Malformed); // can't occur in an NTFS name, and would corrupt paths
        }
        illegal |= c < 0x20 || u8::try_from(c).is_ok_and(|b| b"/:*?\"<>|".contains(&b));
        out.name.push(c);
    }
    const DOT: u16 = b'.' as u16;
    if illegal || matches!(out.name[..], [DOT] | [DOT, DOT]) {
        return Ok((Parsed::Skip, rlen));
    }
    out.frn = u64_at(8)?;
    out.parent_frn = u64_at(16)?;
    out.usn = u64_at(24)?.cast_signed();
    out.reason = u32_at(40)?;
    out.attrs = u32_at(52)?;
    Ok((Parsed::Record, rlen))
}

/// Calls `f` for every record after the 8-byte header. Err if a record is malformed or `f`
/// gives up; records before that point have been delivered.
pub fn for_each_record(buf: &[u8], mut f: impl FnMut(&UsnRec) -> bool) -> Result<(), Malformed> {
    let mut rest = buf.get(8..).ok_or(Malformed)?;
    let mut rec = UsnRec::default();
    while !rest.is_empty() {
        let (kind, used) = parse_record(rest, &mut rec)?;
        if kind == Parsed::Record && !f(&rec) {
            return Err(Malformed);
        }
        rest = rest.get(used..).ok_or(Malformed)?;
    }
    Ok(())
}

#[cfg(test)]
pub mod tests {
    use super::*;
    use crate::testutil::{Reader, Rng, golden, wide};
    use std::mem::offset_of;
    use windows_sys::Win32::System::Ioctl as w;

    // The offsets above mirror USN_RECORD_V2; pin them to the real struct.
    const _: () = {
        assert!(offset_of!(w::USN_RECORD_V2, FileReferenceNumber) == 8);
        assert!(offset_of!(w::USN_RECORD_V2, ParentFileReferenceNumber) == 16);
        assert!(offset_of!(w::USN_RECORD_V2, Usn) == 24);
        assert!(offset_of!(w::USN_RECORD_V2, Reason) == 40);
        assert!(offset_of!(w::USN_RECORD_V2, FileAttributes) == 52);
        assert!(offset_of!(w::USN_RECORD_V2, FileNameLength) == 56);
        assert!(offset_of!(w::USN_RECORD_V2, FileNameOffset) == 58);
        assert!(offset_of!(w::USN_RECORD_V2, FileName) == V2_HEADER_SIZE);
        assert!(REASON_FILE_CREATE == w::USN_REASON_FILE_CREATE);
        assert!(REASON_FILE_DELETE == w::USN_REASON_FILE_DELETE);
        assert!(REASON_RENAME_OLD == w::USN_REASON_RENAME_OLD_NAME);
        assert!(REASON_RENAME_NEW == w::USN_REASON_RENAME_NEW_NAME);
    };

    pub fn build(frn: u64, parent: u64, reason: u32, attrs: u32, name: &[u16]) -> Vec<u8> {
        let rlen = (60 + name.len() * 2).next_multiple_of(8);
        let mut b = vec![0u8; rlen];
        b[0..4].copy_from_slice(&(rlen as u32).to_le_bytes());
        b[4..6].copy_from_slice(&2u16.to_le_bytes());
        b[8..16].copy_from_slice(&frn.to_le_bytes());
        b[16..24].copy_from_slice(&parent.to_le_bytes());
        b[24..32].copy_from_slice(&1234u64.to_le_bytes());
        b[40..44].copy_from_slice(&reason.to_le_bytes());
        b[52..56].copy_from_slice(&attrs.to_le_bytes());
        b[56..58].copy_from_slice(&((name.len() * 2) as u16).to_le_bytes());
        b[58..60].copy_from_slice(&60u16.to_le_bytes());
        for (i, c) in name.iter().enumerate() {
            b[60 + i * 2..62 + i * 2].copy_from_slice(&c.to_le_bytes());
        }
        b
    }

    fn parse(b: &[u8]) -> (Result<(Parsed, usize), Malformed>, UsnRec) {
        let mut r = UsnRec::default();
        (parse_record(b, &mut r), r)
    }
    fn patched(b: &[u8], off: usize, v: &[u8]) -> Vec<u8> {
        let mut m = b.to_vec();
        m[off..off + v.len()].copy_from_slice(v);
        m
    }

    #[test]
    fn valid_record() {
        let b = build(0x1000_0000_0005, 5, 0x8000_0100, ATTR_DIRECTORY, &wide("Docs"));
        let (rc, r) = parse(&b);
        assert_eq!(rc, Ok((Parsed::Record, b.len())));
        assert_eq!((r.frn, r.parent_frn, r.usn), (0x1000_0000_0005, 5, 1234));
        assert_eq!((r.reason, r.attrs, r.name), (0x8000_0100, ATTR_DIRECTORY, wide("Docs")));
    }

    #[test]
    fn walks_a_buffer() {
        let mut b = 777u64.to_le_bytes().to_vec();
        b.extend(build(10, 5, 0, 0, &wide("a.txt")));
        b.extend(build(11, 5, 0, 0, &wide("a:b"))); // skipped
        b.extend(build(12, 5, 0, 0, &wide("bb")));
        assert_eq!(buffer_header(&b), Some(777));
        let mut seen = vec![];
        assert_eq!(for_each_record(&b, |r| { seen.push(r.frn); true }), Ok(()));
        assert_eq!(seen, [10, 12]);
        assert!(for_each_record(&b, |_| false).is_err());
        assert!(for_each_record(&b[..b.len() - 8], |_| true).is_err());
        assert_eq!(buffer_header(&b[..7]), None);
        assert!(for_each_record(&b[..7], |_| true).is_err());
        assert!(for_each_record(&b[..8], |_| false).is_ok());
    }

    #[test]
    fn malformed_records() {
        let b = build(1, 5, 0, 0, &wide("Docs"));
        let bad = |b: &[u8], why| assert_eq!(parse(b).0, Err(Malformed), "{why}");
        bad(&b[..b.len() - 8], "truncated");
        bad(&b[..4], "tiny");
        bad(&[], "empty");
        bad(&patched(&b, 0, &0u32.to_le_bytes()), "RecordLength 0 can't loop forever");
        let mut longer = patched(&b, 0, &(b.len() as u32 + 1).to_le_bytes());
        longer.push(0);
        bad(&longer, "unaligned RecordLength");
        bad(&patched(&b, 0, &0x7FFF_FFF8u32.to_le_bytes()), "RecordLength beyond buffer");
        bad(&patched(&b, 0, &56u32.to_le_bytes()), "V2 record shorter than its header");
        for (len, why) in [(3u16, "odd name length"), (0, "empty name"), (600, "too long for NTFS")] {
            bad(&patched(&b, 56, &len.to_le_bytes()), why);
        }
        bad(&patched(&b, 58, &16u16.to_le_bytes()), "name inside the header");
        bad(&patched(&b, 58, &70u16.to_le_bytes()), "name past RecordLength");
        bad(&patched(&b, 58, &u16::MAX.to_le_bytes()), "huge name offset");
        bad(&build(1, 5, 0, 0, &wide("a\\b")), "backslash");
        bad(&build(1, 5, 0, 0, &wide("a\0b")), "NUL");
        bad(&build(1, 5, 0, 0, &[120; 256]), "256 units");
        assert_eq!(parse(&build(1, 5, 0, 0, &[120; 255])).1.name.len(), 255);
    }

    #[test]
    fn skipped_and_legal_names() {
        for n in [".", "..", "a/b", "a:b", "a*", "a?", "a\"b", "a<b", "a>b", "a|b", "a\tb"] {
            let b = build(1, 5, 0, 0, &wide(n));
            assert_eq!(parse(&b).0, Ok((Parsed::Skip, b.len())), "{n:?}");
        }
        for n in ["...", ".hidden", "é", " "] {
            assert_eq!(parse(&build(1, 5, 0, 0, &wide(n))).0.map(|p| p.0), Ok(Parsed::Record), "{n:?}");
        }
        let b = patched(&build(1, 5, 0, 0, &wide("ab")), 4, &3u16.to_le_bytes());
        assert_eq!(parse(&b).0, Ok((Parsed::Skip, b.len())), "other major version");
    }

    /// 2000 records, half of them damaged, with usn_parse.c's verdict on each.
    #[test]
    fn matches_c_parser() {
        let data = golden("usn.bin");
        let mut g = Reader::new(&data);
        let (mut ok, mut skip, mut bad) = (0, 0, 0);
        for i in 0..g.u32() {
            let n = g.u32() as usize;
            let bytes = g.bytes(n);
            let (rc, used) = (g.u32().cast_signed(), g.u32() as usize);
            let (got, rec) = parse(bytes);
            match rc {
                1 => {
                    ok += 1;
                    let want = UsnRec { frn: g.u64(), parent_frn: g.u64(), usn: g.u64().cast_signed(), reason: g.u32(), attrs: g.u32(), name: g.wstr() };
                    assert_eq!((got, rec), (Ok((Parsed::Record, used)), want), "record {i}");
                }
                0 => { skip += 1; assert_eq!(got, Ok((Parsed::Skip, used)), "record {i}"); }
                _ => { bad += 1; assert_eq!(got, Err(Malformed), "record {i}"); }
            }
        }
        assert!(ok > 300 && skip > 100 && bad > 300, "{ok}/{skip}/{bad}");
    }

    /// Whatever the bytes, the walk terminates without panicking and only yields valid names.
    #[test]
    fn mutated_buffers_are_contained() {
        let mut rng = Rng(0xDEAD_BEEF);
        for _ in 0..40_000 {
            let mut b = vec![0u8; 8];
            for _ in 0..rng.below(4) {
                let name: Vec<u16> = (0..1 + rng.below(9)).map(|_| rng.below(0x180) as u16).collect();
                b.extend(build(rng.next().into(), rng.next().into(), rng.next(), rng.next(), &name));
            }
            for _ in 0..rng.below(5) {
                let i = rng.below(b.len() as u32) as usize;
                b[i] = [0, 1, 8, 0xFF, 0x7F, rng.next() as u8][rng.below(6) as usize];
            }
            if rng.below(4) == 0 {
                b.truncate(rng.below(b.len() as u32 + 1) as usize);
            }
            let mut n = 0;
            let _ = for_each_record(&b, |r| {
                n += 1;
                assert!(!r.name.is_empty() && r.name.len() <= MAX_NAME);
                assert!(r.name.iter().all(|&c| c >= 0x20 && c != 0x5C && c != 0x2F && c != 0x3A));
                true
            });
            assert!(n <= b.len() / 8);
        }
    }
}
