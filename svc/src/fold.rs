//! Case/accent folding, identical to fold.c: fren re-scores the rows it receives, so both
//! sides must agree on every code unit.
#![forbid(unsafe_code)]

/// Lowercases ASCII and strips Latin-1 accents. fold.c's fallback, `towlower`, runs in the
/// CRT's "C" locale and therefore changes nothing outside ASCII (pinned by fold.bin).
#[inline]
pub fn fold_char(c: u16) -> u16 {
    const LATIN1: [u8; 64] = *b"aaaaaaaceeeeiiiidnooooo\xd7ouuuuy\xdesaaaaaaaceeeeiiiidnooooo\xf7ouuuuy\xfey";
    match c {
        0x41..=0x5A => c + 0x20,
        0xC0..=0xFF => u16::from(LATIN1[usize::from(c - 0xC0)]),
        _ => c,
    }
}
