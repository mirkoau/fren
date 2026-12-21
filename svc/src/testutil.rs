//! Helpers shared by the unit tests.
#![forbid(unsafe_code)]

pub fn wide(s: &str) -> Vec<u16> {
    s.encode_utf16().collect()
}

/// xorshift32 with a fixed seed: failures reproduce.
pub struct Rng(pub u32);
impl Rng {
    pub fn next(&mut self) -> u32 {
        self.0 ^= self.0 << 13;
        self.0 ^= self.0 >> 17;
        self.0 ^= self.0 << 5;
        self.0
    }
    pub fn below(&mut self, n: u32) -> u32 {
        self.next() % n
    }
}

/// A file written by tools/svc_xcheck.c (usn.bin: tools/svc_usn_golden.c,
/// which linked the C index and was removed with it; see the git history).
pub fn golden(name: &str) -> Vec<u8> {
    let p = std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("tests/golden").join(name);
    std::fs::read(&p).unwrap_or_else(|e| panic!("{}: {e}", p.display()))
}

/// svc_xcheck.exe, when the test run was given one (ctest sets SVC_XCHECK).
pub fn xcheck() -> Option<std::process::Command> {
    let exe = std::env::var_os("SVC_XCHECK");
    if exe.is_none() {
        eprintln!("SVC_XCHECK not set: live comparison with the C code skipped");
    }
    exe.map(std::process::Command::new)
}

/// The checked-in vectors must be what the C code produces today, or a change to it would go
/// unnoticed here.
#[test]
fn golden_files_are_current() {
    let Some(mut cmd) = xcheck() else { return };
    let dir = std::env::temp_dir().join(format!("fren_svc_golden_{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    assert!(cmd.arg("gen").arg(&dir).status().unwrap().success());
    let stale: Vec<_> =
        ["fold.bin", "search.bin", "frames.bin"].into_iter().filter(|f| std::fs::read(dir.join(f)).unwrap() != golden(f)).collect();
    std::fs::remove_dir_all(&dir).unwrap();
    assert!(stale.is_empty(), "C code changed: svc_xcheck gen svc/tests/golden, then port the change. Stale: {stale:?}");
}

pub struct Reader<'a>(&'a [u8]);
impl<'a> Reader<'a> {
    pub fn new(b: &'a [u8]) -> Self {
        Self(b)
    }
    pub fn bytes(&mut self, n: usize) -> &'a [u8] {
        let (a, b) = self.0.split_at(n);
        self.0 = b;
        a
    }
    pub fn u8(&mut self) -> u8 {
        self.bytes(1)[0]
    }
    pub fn u16(&mut self) -> u16 {
        u16::from_le_bytes(self.bytes(2).try_into().unwrap())
    }
    pub fn u32(&mut self) -> u32 {
        u32::from_le_bytes(self.bytes(4).try_into().unwrap())
    }
    pub fn u64(&mut self) -> u64 {
        u64::from_le_bytes(self.bytes(8).try_into().unwrap())
    }
    pub fn wstr(&mut self) -> Vec<u16> {
        let n = usize::from(self.u16());
        self.bytes(n * 2).as_chunks::<2>().0.iter().map(|&p| u16::from_le_bytes(p)).collect()
    }
    pub fn is_empty(&self) -> bool {
        self.0.is_empty()
    }
}
