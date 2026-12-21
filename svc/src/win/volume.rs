//! Volumes and the USN journal ioctls.

use super::{last_error, own, wide_z};
use crate::indexer::{Journal, UsnSource};
use crate::usn_parse as up;
use std::ffi::c_void;
use std::os::windows::io::{AsRawHandle, OwnedHandle};
use std::ptr::{null, null_mut};
use windows_sys::Win32::Foundation::GENERIC_READ;
use windows_sys::Win32::Storage::FileSystem::{
    BY_HANDLE_FILE_INFORMATION, CreateFileW, FILE_FLAG_BACKUP_SEMANTICS, FILE_READ_ATTRIBUTES, FILE_SHARE_DELETE,
    FILE_SHARE_READ, FILE_SHARE_WRITE, GetDriveTypeW, GetFileInformationByHandle, GetLogicalDrives,
    GetVolumeInformationW, OPEN_EXISTING,
};
use windows_sys::Win32::System::IO::DeviceIoControl;
use windows_sys::Win32::System::Ioctl::{
    CREATE_USN_JOURNAL_DATA, FSCTL_CREATE_USN_JOURNAL, FSCTL_ENUM_USN_DATA, FSCTL_QUERY_USN_JOURNAL,
    FSCTL_READ_USN_JOURNAL, MFT_ENUM_DATA_V0, READ_USN_JOURNAL_DATA_V0, USN_JOURNAL_DATA_V0,
};

const DRIVE_FIXED: u32 = 3;

/// Output buffer for the USN ioctls, which want 8-byte alignment.
pub struct UsnBuf(Box<[u64]>);

impl Default for UsnBuf {
    fn default() -> Self {
        Self(vec![0; 8 * 1024].into_boxed_slice()) // 64 KiB
    }
}

impl UsnBuf {
    fn size(&self) -> usize {
        size_of_val(&*self.0)
    }
    /// The first `n` bytes (all of them if `n` is larger).
    pub fn bytes(&self, n: usize) -> &[u8] {
        // SAFETY: initialised plain integers viewed as bytes, clamped to the allocation.
        unsafe { std::slice::from_raw_parts(self.0.as_ptr().cast(), n.min(self.size())) }
    }
    #[cfg(test)]
    pub fn fill(&mut self, b: &[u8]) -> usize {
        for (w, c) in self.0.iter_mut().zip(b.chunks(8)) {
            let mut a = [0; 8];
            a[..c.len()].copy_from_slice(c);
            *w = u64::from_ne_bytes(a);
        }
        b.len()
    }
}

/// Letters of the fixed NTFS drives. fren's own crawler covers everything else.
pub fn fixed_ntfs_drives() -> Vec<u8> {
    // SAFETY: no preconditions.
    let mask = unsafe { GetLogicalDrives() };
    (b'A'..=b'Z').filter(|l| mask >> (l - b'A') & 1 != 0 && is_fixed_ntfs(*l)).collect()
}

fn is_fixed_ntfs(letter: u8) -> bool {
    let root = wide_z(&format!("{}:\\", letter as char));
    // SAFETY: NUL-terminated.
    if unsafe { GetDriveTypeW(root.as_ptr()) } != DRIVE_FIXED {
        return false;
    }
    let mut fs = [0u16; 32];
    // SAFETY: NUL-terminated root; `fs` is 32 units; every other output is optional and null.
    let ok = unsafe { GetVolumeInformationW(root.as_ptr(), null_mut(), 0, null_mut(), null_mut(), null_mut(), fs.as_mut_ptr(), 32) };
    ok != 0 && String::from_utf16_lossy(&fs).trim_end_matches('\0').eq_ignore_ascii_case("NTFS")
}

/// A raw volume handle: the USN ioctls need it, and nothing else is ever done with it.
pub struct Volume {
    handle: OwnedHandle,
    letter: u8,
}

fn open(path: &str, access: u32, share: u32, flags: u32) -> Result<OwnedHandle, u32> {
    let path = wide_z(path);
    // SAFETY: NUL-terminated path, default security, no template; owned from here on.
    unsafe { own(CreateFileW(path.as_ptr(), access, share, null(), OPEN_EXISTING, flags, null_mut())) }
}

impl Volume {
    pub fn open(letter: u8) -> Result<Self, u32> {
        let handle = open(&format!(r"\\.\{}:", letter as char), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0)?;
        Ok(Self { handle, letter })
    }

    /// # Safety
    /// `input` and `output` must be the types (or sizes of buffer) `code` documents, and
    /// `output` must accept any bytes.
    unsafe fn control(&self, code: u32, input: Option<(*const c_void, usize)>, output: Option<(*mut c_void, usize)>) -> Result<usize, u32> {
        let (i, il) = input.unwrap_or((null(), 0));
        let (o, ol) = output.unwrap_or((null_mut(), 0));
        let mut got = 0;
        // SAFETY: the pointers are valid for the given sizes by contract. The handle is
        // synchronous, so the kernel is done with them when this returns.
        let ok = unsafe { DeviceIoControl(self.handle.as_raw_handle(), code, i, il as u32, o, ol as u32, &mut got, null_mut()) };
        if ok != 0 { Ok(got as usize) } else { Err(last_error()) }
    }
}

fn input<T>(v: &T) -> Option<(*const c_void, usize)> {
    Some(((&raw const *v).cast(), size_of::<T>()))
}

impl UsnSource for Volume {
    fn root_frn(&self) -> Option<u64> {
        let share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
        let h = open(&format!("{}:\\", self.letter as char), FILE_READ_ATTRIBUTES, share, FILE_FLAG_BACKUP_SEMANTICS).ok()?;
        let mut info = BY_HANDLE_FILE_INFORMATION::default();
        // SAFETY: open handle; `info` is a valid output struct.
        let ok = unsafe { GetFileInformationByHandle(h.as_raw_handle(), &mut info) };
        (ok != 0).then(|| u64::from(info.nFileIndexHigh) << 32 | u64::from(info.nFileIndexLow))
    }

    fn query(&self) -> Result<Journal, u32> {
        let mut jd = USN_JOURNAL_DATA_V0::default();
        // SAFETY: no input; the output is the V0 journal data this ioctl documents.
        unsafe { self.control(FSCTL_QUERY_USN_JOURNAL, None, Some(((&raw mut jd).cast(), size_of_val(&jd)))) }?;
        Ok(Journal { id: jd.UsnJournalID, next_usn: jd.NextUsn, max_usn: jd.MaxUsn })
    }

    fn enumerate(&self, start_frn: u64, high_usn: i64, buf: &mut UsnBuf) -> Result<usize, u32> {
        let med = MFT_ENUM_DATA_V0 { StartFileReferenceNumber: start_frn, LowUsn: 0, HighUsn: high_usn };
        let out = (buf.0.as_mut_ptr().cast(), buf.size());
        // SAFETY: V0 enum input; the output is a byte buffer of the given size.
        unsafe { self.control(FSCTL_ENUM_USN_DATA, input(&med), Some(out)) }
    }

    fn read(&self, journal_id: u64, start_usn: i64, buf: &mut UsnBuf) -> Result<usize, u32> {
        let rd = READ_USN_JOURNAL_DATA_V0 {
            StartUsn: start_usn,
            ReasonMask: up::REASON_FILE_CREATE | up::REASON_FILE_DELETE | up::REASON_RENAME_OLD | up::REASON_RENAME_NEW,
            ReturnOnlyOnClose: 0,
            Timeout: 0,
            BytesToWaitFor: 0, // return at once; the caller sleeps between reads
            UsnJournalID: journal_id,
        };
        let out = (buf.0.as_mut_ptr().cast(), buf.size());
        // SAFETY: V0 read input; the output is a byte buffer of the given size.
        unsafe { self.control(FSCTL_READ_USN_JOURNAL, input(&rd), Some(out)) }
    }

    fn create_journal(&self) -> Result<(), u32> {
        let cd = CREATE_USN_JOURNAL_DATA { MaximumSize: 0x0200_0000, AllocationDelta: 0x0040_0000 };
        // SAFETY: documented input; no output.
        unsafe { self.control(FSCTL_CREATE_USN_JOURNAL, input(&cd), None) }.map(drop)
    }
}
