use crate::search::Alnum;
use windows_sys::Win32::Globalization::{CT_CTYPE1, GetStringTypeW};

/// The CRT's `iswalnum` for every UTF-16 unit, from the table the CRT itself consults, so
/// word starts agree with fren.exe on whatever Windows version this runs.
pub fn alnum_table() -> Alnum {
    // C1_UPPER | C1_LOWER | C1_DIGIT | C1_ALPHA, the bits behind iswalnum.
    const ALNUM: u16 = 0x0001 | 0x0002 | 0x0004 | 0x0100;
    let units: Vec<u16> = (0..=u16::MAX).collect();
    let mut types = vec![0u16; units.len()];
    // SAFETY: both buffers hold the 65536 elements announced; on failure `types` stays zero.
    unsafe { GetStringTypeW(CT_CTYPE1, units.as_ptr(), 0x1_0000, types.as_mut_ptr()) };
    let mut bits = Box::new([0u64; 1024]);
    for (c, t) in types.iter().enumerate() {
        bits[c >> 6] |= u64::from(t & ALNUM != 0) << (c & 63);
    }
    Alnum(bits)
}
