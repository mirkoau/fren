//! Wire protocol with fren.exe, byte-identical to svc_proto.c (the frame layouts are
//! documented in svc_proto.h). One pipe message = one frame, little endian:
//! `u32 magic | u16 version | u16 type | body`.
//!
//! Requests are untrusted: the decoder checks every field against its cap and requires the
//! exact total length.
#![forbid(unsafe_code)]

const MAGIC: u32 = 0x4E50_4652;
const VERSION: u16 = 1;
const HEADER_SIZE: usize = 8;

pub const MAX_QUERY: usize = 256;
pub const MAX_ROWS: usize = 50;
/// Longest path in a result row, in UTF-16 units (SVC_PATH_MAX counts the terminator).
pub const MAX_PATH: usize = 259;
pub const MAX_VOLUMES: usize = 26;
pub const MAX_MSG: usize = HEADER_SIZE + 8 + MAX_ROWS * (4 + MAX_PATH * 2);
pub const REQ_MAX_MSG: usize = HEADER_SIZE + 12 + MAX_QUERY * 2;

pub const SERVICE_NAME: &str = "fren-indexer";
const PIPE_PREFIX: &str = r"\\.\pipe\fren-indexer-";
const SID_MAX: usize = 128;

/// "CJNL": only an explicit, confirmed UI action sends it.
const CREATE_CONFIRM: u32 = 0x4C4E_4A43;

const REQ_QUERY: u16 = 1;
const REQ_STATUS: u16 = 2;
const REQ_CREATE_JOURNAL: u16 = 3;
const RESP_RESULTS: u16 = 0x101;
const RESP_STATUS: u16 = 0x102;
const RESP_CREATE: u16 = 0x103;
const RESP_ERROR: u16 = 0x1FF;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(u8)]
pub enum VolState {
    Ready = 0,
    /// No USN journal; fren may offer to create one.
    JournalAbsent = 1,
    Enumerating = 2,
    Error = 3,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(u32)]
pub enum CreateCode {
    Accepted = 0,
    BadVolume = 1,
    NotAbsent = 2,
    NotAllowed = 3,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(u32)]
pub enum ErrorCode {
    BadRequest = 1,
    FilterFailed = 2,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Request {
    /// `max` is 1..=MAX_ROWS; `text` is 1..=MAX_QUERY units without NUL.
    Query { gen_id: u32, max: usize, text: Vec<u16> },
    Status,
    /// Carried the confirmation token. `letter` is A-Z.
    CreateJournal { letter: u8 },
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Row {
    pub flags: u16,
    pub path: Vec<u16>,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct VolumeStatus {
    pub letter: u8,
    pub state: VolState,
    pub files: u64,
}

/// The per-user pipe name. None unless `sid` is plain SID characters.
pub fn pipe_name(sid: &str) -> Option<String> {
    let rest = sid.strip_prefix("S-")?;
    let plain = !rest.is_empty() && sid.len() < SID_MAX && rest.bytes().all(|b| b.is_ascii_digit() || b == b'-');
    plain.then(|| format!("{PIPE_PREFIX}{sid}"))
}

/// Reads fields front to back; every read is bounds-checked.
struct Fields<'a>(&'a [u8]);

impl<'a> Fields<'a> {
    fn take(&mut self, n: usize) -> Option<&'a [u8]> {
        let (head, tail) = self.0.split_at_checked(n)?;
        self.0 = tail;
        Some(head)
    }
    fn u16(&mut self) -> Option<u16> {
        Some(u16::from_le_bytes(self.take(2)?.try_into().ok()?))
    }
    fn u32(&mut self) -> Option<u32> {
        Some(u32::from_le_bytes(self.take(4)?.try_into().ok()?))
    }
    /// `n` units, none of them NUL. The caller has capped `n`.
    fn text(&mut self, n: usize) -> Option<Vec<u16>> {
        let units = self.take(n * 2)?.as_chunks::<2>().0.iter().map(|&p| u16::from_le_bytes(p));
        units.map(|c| (c != 0).then_some(c)).collect()
    }
    fn end(self) -> Option<()> {
        self.0.is_empty().then_some(())
    }
}

/// Frame type and body, if the header is valid.
fn open(frame: &[u8]) -> Option<(u16, Fields<'_>)> {
    let mut f = Fields(frame);
    let ok = f.u32()? == MAGIC && f.u16()? == VERSION;
    let kind = f.u16()?;
    ok.then_some((kind, f))
}

fn letter(v: u16) -> Option<u8> {
    u8::try_from(v).ok().filter(u8::is_ascii_uppercase)
}

pub fn decode_request(frame: &[u8]) -> Option<Request> {
    let (kind, mut f) = open(frame)?;
    let req = match kind {
        REQ_QUERY => {
            let gen_id = f.u32()?;
            let max = f.u32()? as usize;
            let len = f.u32()? as usize;
            if !(1..=MAX_ROWS).contains(&max) || !(1..=MAX_QUERY).contains(&len) {
                return None;
            }
            Request::Query { gen_id, max, text: f.text(len)? }
        }
        REQ_STATUS => Request::Status,
        REQ_CREATE_JOURNAL => {
            let letter = letter(f.u16()?)?;
            if f.u16()? != 0 || f.u32()? != CREATE_CONFIRM {
                return None;
            }
            Request::CreateJournal { letter }
        }
        _ => return None,
    };
    f.end()?;
    Some(req)
}

fn frame(kind: u16) -> Vec<u8> {
    let mut b = Vec::with_capacity(64);
    b.extend(MAGIC.to_le_bytes());
    b.extend(VERSION.to_le_bytes());
    b.extend(kind.to_le_bytes());
    b
}

fn put_text(b: &mut Vec<u8>, s: &[u16]) {
    b.extend(s.iter().flat_map(|c| c.to_le_bytes()));
}

/// None if a row or the row count is over its cap.
pub fn encode_results(gen_id: u32, rows: &[Row]) -> Option<Vec<u8>> {
    if rows.len() > MAX_ROWS {
        return None;
    }
    let mut b = frame(RESP_RESULTS);
    b.extend(gen_id.to_le_bytes());
    b.extend((rows.len() as u32).to_le_bytes());
    for r in rows {
        if r.path.is_empty() || r.path.len() > MAX_PATH || r.path.contains(&0) {
            return None;
        }
        b.extend(r.flags.to_le_bytes());
        b.extend((r.path.len() as u16).to_le_bytes());
        put_text(&mut b, &r.path);
    }
    Some(b)
}

pub fn encode_status(vols: &[VolumeStatus]) -> Option<Vec<u8>> {
    if vols.len() > MAX_VOLUMES || !vols.iter().all(|v| v.letter.is_ascii_uppercase()) {
        return None;
    }
    let mut b = frame(RESP_STATUS);
    b.extend((vols.len() as u32).to_le_bytes());
    for v in vols {
        b.extend(u16::from(v.letter).to_le_bytes());
        b.extend((v.state as u16).to_le_bytes());
        b.extend(0u32.to_le_bytes());
        b.extend(v.files.to_le_bytes());
    }
    Some(b)
}

pub fn encode_create_reply(letter: u8, code: CreateCode) -> Vec<u8> {
    let mut b = frame(RESP_CREATE);
    b.extend(u16::from(letter).to_le_bytes());
    b.extend(0u16.to_le_bytes());
    b.extend((code as u32).to_le_bytes());
    b
}

pub fn encode_error(code: ErrorCode) -> Vec<u8> {
    let mut b = frame(RESP_ERROR);
    b.extend((code as u32).to_le_bytes());
    b
}

/// The client's half, for tests only: fren.exe uses svc_proto.c.
#[cfg(test)]
pub mod client {
    use super::*;

    #[derive(Clone, Debug, PartialEq, Eq)]
    pub enum Reply {
        Results { gen_id: u32, rows: Vec<Row> },
        Status(Vec<VolumeStatus>),
        Create { letter: u16, code: u32 },
        Error(u32),
    }

    pub fn encode_request(r: &Request) -> Vec<u8> {
        match r {
            Request::Query { gen_id, max, text } => {
                let mut b = frame(REQ_QUERY);
                b.extend([*gen_id, *max as u32, text.len() as u32].iter().flat_map(|v| v.to_le_bytes()));
                put_text(&mut b, text);
                b
            }
            Request::Status => frame(REQ_STATUS),
            Request::CreateJournal { letter } => {
                let mut b = frame(REQ_CREATE_JOURNAL);
                b.extend(u32::from(*letter).to_le_bytes());
                b.extend(CREATE_CONFIRM.to_le_bytes());
                b
            }
        }
    }

    pub fn decode_reply(b: &[u8]) -> Option<Reply> {
        let (kind, mut f) = open(b)?;
        let reply = match kind {
            RESP_RESULTS => {
                let (gen_id, n) = (f.u32()?, f.u32()? as usize);
                if n > MAX_ROWS {
                    return None;
                }
                let mut rows = vec![];
                for _ in 0..n {
                    let (flags, len) = (f.u16()?, usize::from(f.u16()?));
                    if !(1..=MAX_PATH).contains(&len) {
                        return None;
                    }
                    rows.push(Row { flags, path: f.text(len)? });
                }
                Reply::Results { gen_id, rows }
            }
            RESP_STATUS => {
                let n = f.u32()? as usize;
                if n > MAX_VOLUMES {
                    return None;
                }
                let mut v = vec![];
                for _ in 0..n {
                    let letter = letter(f.u16()?)?;
                    let state = [VolState::Ready, VolState::JournalAbsent, VolState::Enumerating, VolState::Error];
                    let state = *state.get(usize::from(f.u16()?))?;
                    if f.u32()? != 0 {
                        return None;
                    }
                    let (lo, hi) = (u64::from(f.u32()?), u64::from(f.u32()?));
                    v.push(VolumeStatus { letter, state, files: hi << 32 | lo });
                }
                Reply::Status(v)
            }
            RESP_CREATE => {
                let letter = f.u16()?;
                if f.u16()? != 0 {
                    return None;
                }
                Reply::Create { letter, code: f.u32()? }
            }
            RESP_ERROR => Reply::Error(f.u32()?),
            _ => return None,
        };
        f.end()?;
        Some(reply)
    }
}

#[cfg(test)]
mod tests {
    use super::client::*;
    use super::*;
    use crate::testutil::{Reader, Rng, golden, wide, xcheck};

    fn query(gen_id: u32, max: usize, text: &str) -> Vec<u8> {
        encode_request(&Request::Query { gen_id, max, text: wide(text) })
    }
    fn patched(b: &[u8], off: usize, v: &[u8]) -> Vec<u8> {
        let mut m = b.to_vec();
        m[off..off + v.len()].copy_from_slice(v);
        m
    }

    #[test]
    fn sizes_match_the_header() {
        assert_eq!((MAX_MSG, REQ_MAX_MSG), (26116, 532));
    }

    #[test]
    fn query_requests() {
        let good = query(42, 20, "report 2024");
        assert_eq!(good.len(), 8 + 12 + 22);
        assert_eq!(decode_request(&good), Some(Request::Query { gen_id: 42, max: 20, text: wide("report 2024") }));
        let full = query(1, 50, &"a".repeat(256));
        assert!(full.len() == REQ_MAX_MSG && decode_request(&full).is_some());

        let good = query(7, 5, "abcd");
        let bad = |b: &[u8], why| assert_eq!(decode_request(b), None, "{why}");
        for n in 0..good.len() {
            bad(&good[..n], "truncated");
        }
        bad(&[&good[..], &[0]].concat(), "trailing byte");
        bad(&[&good[..], &[0, 0]].concat(), "trailing unit");
        for (off, v, why) in [
            (12, 0u32, "max 0"), (12, 51, "max over the cap"), (12, u32::MAX, "max huge"),
            (16, 0, "length 0"), (16, 5, "length past the payload"), (16, 3, "length short of the payload"),
            (16, 257, "length over the cap"), (16, u32::MAX, "length overflow"), (16, 0x8000_0004, "length * 2 wraps"),
            (0, 0xDEAD_BEEF, "magic"),
        ] {
            bad(&patched(&good, off, &v.to_le_bytes()), why);
        }
        bad(&patched(&good, 22, &[0, 0]), "NUL inside");
        bad(&patched(&good, 4, &[2, 0]), "version");
        bad(&patched(&good, 6, &[2, 0]), "status with a body");
        bad(&query(1, 5, ""), "empty");
        bad(&query(1, 5, &"a".repeat(257)), "257 units");
    }

    #[test]
    fn status_and_create_requests() {
        let s = encode_request(&Request::Status);
        assert_eq!(decode_request(&s), Some(Request::Status));
        assert_eq!(decode_request(&[&s[..], &[0]].concat()), None);
        let good = encode_request(&Request::CreateJournal { letter: b'D' });
        assert_eq!(decode_request(&good), Some(Request::CreateJournal { letter: b'D' }));
        for (off, v, why) in [
            (12, &[0u8; 4][..], "no confirmation token"), (12, &[0x42, 0x4A, 0x4E, 0x4C], "wrong token"),
            (10, &[1, 0], "reserved bits"), (8, b"d\0", "lowercase"), (8, b"1\0", "digit"), (8, &[0x44, 1], "U+0144"),
        ] {
            assert_eq!(decode_request(&patched(&good, off, v)), None, "{why}");
        }
        assert_eq!(decode_request(&good[..15]), None);
        assert_eq!(decode_request(&[&good[..], &[0]].concat()), None);
    }

    #[test]
    fn replies() {
        let row = |flags, p: &str| Row { flags, path: wide(p) };
        let rows = vec![row(0, "C:\\a.docx"), row(1, "C:\\Docs"), row(4, "D:\\x")];
        let b = encode_results(9, &rows).unwrap();
        assert_eq!(decode_reply(&b), Some(Reply::Results { gen_id: 9, rows: rows.clone() }));
        let full = vec![row(0, &"p".repeat(MAX_PATH)); MAX_ROWS];
        assert_eq!(encode_results(1, &full).unwrap().len(), MAX_MSG, "worst case");
        for bad in [vec![row(0, "x"); 51], vec![row(0, "")], vec![row(0, &"p".repeat(260))], vec![row(0, "a\0")]] {
            assert_eq!(encode_results(1, &bad), None);
        }
        let v = VolumeStatus { letter: b'C', state: VolState::JournalAbsent, files: 5_000_000_000 };
        assert_eq!(decode_reply(&encode_status(&[v]).unwrap()), Some(Reply::Status(vec![v])));
        assert_eq!(encode_status(&[VolumeStatus { letter: b'c', ..v }]), None);
        assert_eq!(encode_status(&[v; 27]), None);
        assert_eq!(decode_reply(&encode_create_reply(b'D', CreateCode::NotAllowed)), Some(Reply::Create { letter: 68, code: 3 }));
        assert_eq!(decode_reply(&encode_error(ErrorCode::FilterFailed)), Some(Reply::Error(2)));
    }

    #[test]
    fn pipe_names() {
        assert_eq!(pipe_name("S-1-5-21-1-2-3-1001").as_deref(), Some(r"\\.\pipe\fren-indexer-S-1-5-21-1-2-3-1001"));
        for bad in ["", "S-", r"S-1-5\..\evil", "S-1-5-21 x", "X-1-5", "S-1-5-é", &format!("S-{}", "1".repeat(126))] {
            assert_eq!(pipe_name(bad), None, "{bad:?}");
        }
        assert!(pipe_name(&format!("S-{}", "1".repeat(125))).is_some());
    }

    /// 3000 frames built by svc_proto.c, two thirds then damaged, with the C decoders'
    /// verdicts. Accepted frames must also re-encode to the same bytes.
    #[test]
    fn agrees_with_c_on_c_frames() {
        let data = golden("frames.bin");
        let mut g = Reader::new(&data);
        let mut accepted = 0;
        for i in 0..g.u32() {
            let n = g.u32() as usize;
            let b = g.bytes(n);
            let want = g.u8();
            let (req, reply) = (decode_request(b), decode_reply(b));
            let got = match (&req, &reply) {
                (Some(Request::Query { .. }), None) => 1,
                (Some(Request::Status), None) => 2,
                (Some(Request::CreateJournal { .. }), None) => 4,
                (None, Some(Reply::Results { .. })) => 8,
                (None, Some(Reply::Status(_))) => 16,
                (None, Some(Reply::Create { .. })) => 32,
                (None, Some(Reply::Error(_))) => 64,
                (None, None) => 0,
                _ => panic!("frame {i} is both a request and a reply"),
            };
            assert_eq!(got, want, "frame {i}: {b:02x?}");
            let again = match (req, reply) {
                (Some(r), _) => encode_request(&r),
                (_, Some(Reply::Results { gen_id, rows })) => encode_results(gen_id, &rows).unwrap(),
                (_, Some(Reply::Status(v))) => encode_status(&v).unwrap(),
                _ => continue,
            };
            assert_eq!(again, b, "frame {i}");
            accepted += 1;
        }
        assert!(g.is_empty() && accepted > 800, "{accepted}");
    }

    /// The reverse: svc_proto.c decodes frames built here, and encodes the same bytes.
    #[test]
    fn c_agrees_on_rust_frames() {
        let Some(mut cmd) = xcheck() else { return };
        let mut rng = Rng(4242);
        let mut out: Vec<u8> = vec![];
        let mut put = |kind: u8, a: u32, c: u32, fields: &[u8], frame: &[u8]| {
            out.push(kind);
            out.extend([a.to_le_bytes(), c.to_le_bytes()].concat());
            out.extend(fields);
            out.extend((frame.len() as u32).to_le_bytes());
            out.extend(frame);
        };
        for i in 0..500 {
            let count = [0, 1, 3, MAX_ROWS][i % 4];
            let rows: Vec<Row> = (0..count)
                .map(|_| {
                    let len = if i % 8 == 3 { MAX_PATH as u32 } else { 1 + rng.below(80) };
                    Row { flags: rng.below(16) as u16, path: (0..len).map(|_| 1 + rng.below(0xFFFF) as u16).collect() }
                })
                .collect();
            let mut fields = vec![];
            for r in &rows {
                fields.extend(r.flags.to_le_bytes());
                fields.extend((r.path.len() as u16).to_le_bytes());
                put_text(&mut fields, &r.path);
            }
            let gen_id = rng.next();
            put(3, gen_id, count as u32, &fields, &encode_results(gen_id, &rows).unwrap());

            let states = [VolState::Ready, VolState::JournalAbsent, VolState::Enumerating, VolState::Error];
            let vols: Vec<_> = (0..i % 27)
                .map(|k| VolumeStatus { letter: b'A' + k as u8, state: states[rng.below(4) as usize], files: u64::from(rng.next()) << rng.below(30) })
                .collect();
            let mut fields = vec![];
            for v in &vols {
                fields.extend(u16::from(v.letter).to_le_bytes());
                fields.extend((v.state as u16).to_le_bytes());
                fields.extend(v.files.to_le_bytes());
            }
            put(4, 0, vols.len() as u32, &fields, &encode_status(&vols).unwrap());
        }
        for code in [CreateCode::Accepted, CreateCode::BadVolume, CreateCode::NotAbsent, CreateCode::NotAllowed] {
            put(5, b'Q'.into(), code as u32, &[], &encode_create_reply(b'Q', code));
        }
        for code in [ErrorCode::BadRequest, ErrorCode::FilterFailed] {
            put(6, code as u32, 0, &[], &encode_error(code));
        }
        let file = std::env::temp_dir().join(format!("fren_svc_frames_{}.bin", std::process::id()));
        std::fs::write(&file, &out).unwrap();
        let res = cmd.arg("verify").arg(&file).output().unwrap();
        std::fs::remove_file(&file).unwrap();
        assert!(res.status.success(), "{}{}", String::from_utf8_lossy(&res.stdout), String::from_utf8_lossy(&res.stderr));
    }

    /// Anything a hostile peer can send either fails or decodes to a request whose
    /// re-encoding is that exact frame (so nothing was guessed or ignored).
    #[test]
    fn mutated_requests_never_misparse() {
        let mut rng = Rng(0x00C0_FFEE);
        let mut accepted = 0;
        for i in 0..100_000 {
            let mut b = match rng.below(4) {
                0 => encode_request(&Request::Status),
                1 => encode_request(&Request::CreateJournal { letter: b'A' + rng.below(26) as u8 }),
                2 => (0..rng.below(64)).map(|_| rng.next() as u8).collect(),
                _ => query(rng.next(), 1 + rng.below(50) as usize, &"x".repeat(1 + rng.below(20) as usize)),
            };
            for _ in 0..rng.below(4) {
                if !b.is_empty() {
                    let at = rng.below(b.len() as u32) as usize;
                    b[at] = if rng.below(2) == 0 { rng.next() as u8 } else { [0, 1, 0xFF, 0x80][rng.below(4) as usize] };
                }
            }
            match rng.below(6) {
                0 => b.truncate(rng.below(b.len() as u32 + 1) as usize),
                1 => b.extend((0..1 + rng.below(600)).map(|_| 0u8)),
                _ => {}
            }
            if let Some(r) = decode_request(&b) {
                accepted += 1;
                assert_eq!(encode_request(&r), b, "case {i}");
            }
        }
        assert!(accepted > 10_000, "{accepted}");
    }
}
