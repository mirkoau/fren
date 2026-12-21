//! fren's optional indexing service. It indexes fixed NTFS volumes from the MFT and the USN
//! journal, and answers filename queries from fren.exe over a per-user named pipe.
//!
//! It handles names only: file contents are never opened, and a row is returned only if the
//! requesting user can read that file's attributes. It never changes machine state on its
//! own: a USN journal is created only after a confirmed request from an elevated
//! administrator.
//!
//! `unsafe` lives in `win`; everything that touches untrusted bytes forbids it.

pub mod fold;
pub mod indexer;
pub mod policy;
pub mod proto;
pub mod search;
pub mod server;
pub mod service;
pub mod store;
pub mod usn_index;
pub mod usn_parse;
pub mod win;

#[cfg(test)]
mod testutil;
