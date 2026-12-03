//! Allocation-free access to the installed XLink Compact SAMPLE codec.
//! Link the matching target SDK with `XLINK_SDK_DIR`. A CAN binding owns
//! the source, destination and authorization for the record.
//!
//! ```
//! use xlink_codec::Sample;
//! let velocity = [0x85, 0xff, 0x2d, 0x00];
//! let sample = Sample { sequence: 7, payload: &velocity };
//! let mut mailbox = [0; 8];
//! let record = sample.encode(&mut mailbox)?;
//! let received = Sample::decode(record)?;
//! assert_eq!((received.sequence, received.payload), (7, &velocity));
//! # Ok::<(), xlink_codec::Error>(())
//! ```
#![no_std]

use core::fmt;
use core::ptr;

/// Status returned by the installed C codec.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub struct Error(u8);

impl Error {
    pub const INVALID: Self = Self(1);
    pub const NO_SPACE: Self = Self(2);
    pub const CORRUPT: Self = Self(9);

    /// Numeric value of the C SDK status.
    pub const fn code(self) -> u8 {
        self.0
    }
}

impl fmt::Display for Error {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match *self {
            Self::INVALID => f.write_str("invalid Compact argument"),
            Self::NO_SPACE => f.write_str("insufficient output capacity"),
            Self::CORRUPT => f.write_str("invalid Compact record"),
            _ => write!(f, "XLink codec status {}", self.0),
        }
    }
}

impl core::error::Error for Error {}

extern "C" {
    fn xlink_rust_compact_encode(
        sequence: u32,
        payload: *const u8,
        output: *mut u8,
        capacity: usize,
    ) -> u8;
    fn xlink_rust_compact_decode(
        wire: *const u8,
        size: usize,
        sequence: *mut u32,
        payload: *mut *const u8,
    ) -> u8;
}

fn check(status: u8) -> Result<(), Error> {
    if status == 0 {
        Ok(())
    } else {
        Err(Error(status))
    }
}

/// Sequence and the borrowed velocity-i16-v1 payload.
/// The two little-endian i16 values are linear mm/s and angular mrad/s.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub struct Sample<'a> {
    pub sequence: u32,
    pub payload: &'a [u8; 4],
}

impl<'a> Sample<'a> {
    /// Decode exactly one eight-byte record. The original bytes must remain
    /// live and immutable until the decoded sample's final use.
    ///
    /// ```compile_fail,E0597
    /// use xlink_codec::Sample;
    /// let sample = {
    ///     let temporary = [0; 8];
    ///     Sample::decode(&temporary).unwrap()
    /// };
    /// let byte = sample.payload[0];
    /// ```
    pub fn decode(wire: &'a [u8]) -> Result<Self, Error> {
        let mut sequence = 0;
        let mut data = ptr::null();
        // SAFETY: the codec reads only the immutable input and completes its
        // writes to these two independent scalars before returning.
        unsafe {
            check(xlink_rust_compact_decode(
                wire.as_ptr(),
                wire.len(),
                &mut sequence,
                &mut data,
            ))?;
        }
        // Reborrow from the original Rust slice to retain its provenance and
        // lifetime. The C pointer only selects the payload's byte offset.
        let start = (data as usize)
            .checked_sub(wire.as_ptr() as usize)
            .ok_or(Error::CORRUPT)?;
        let payload = wire
            .get(start..)
            .and_then(<[u8]>::first_chunk::<4>)
            .ok_or(Error::CORRUPT)?;
        Ok(Self { sequence, payload })
    }

    /// Encode into caller-owned storage. A short buffer keeps its contents.
    /// The returned record borrows exactly the first eight output bytes.
    pub fn encode<'out>(&self, out: &'out mut [u8]) -> Result<&'out [u8; 8], Error> {
        // SAFETY: the four-byte payload and exclusively borrowed output are
        // disjoint and remain valid for the synchronous codec call.
        unsafe {
            check(xlink_rust_compact_encode(
                self.sequence,
                self.payload.as_ptr(),
                out.as_mut_ptr(),
                out.len(),
            ))?;
        }
        out.first_chunk().ok_or(Error::CORRUPT)
    }
}
