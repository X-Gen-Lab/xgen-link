//! Safe borrowed views over the installed XLink C Wire v1 codec.
//! The synchronous codec borrows caller-owned buffers and runs without an allocator.
#![no_std]

use core::fmt;
use core::mem::MaybeUninit;

/// Protocol message kind. The C SDK checks the discriminant on every decode.
#[repr(transparent)]
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub struct Kind(u8);

impl Kind {
    pub const DATA: Self = Self(1);
    pub const REQUEST: Self = Self(2);
    pub const RESPONSE: Self = Self(3);
    pub const EVENT: Self = Self(4);
    pub const STREAM: Self = Self(5);
    pub const ACK: Self = Self(6);
}

/// Request end-to-end confirmation from the destination.
pub const RELIABLE: u8 = 0x08;
/// Payload includes a security tag. The codec leaves protected content sealed.
pub const SECURE: u8 = 0x10;

/// Logical packet fields with native-endian values. Encoded bytes come from the C SDK.
#[repr(C)]
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub struct Header {
    pub session: u32,
    pub source: u16,
    pub destination: u16,
    pub port: u16,
    pub sequence: u16,
    pub kind: Kind,
    pub priority: u8,
    pub hops: u8,
    pub flags: u8,
}

const _: () = assert!(core::mem::size_of::<Header>() == 16);

/// Wire status reported by the installed SDK.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub struct Error(u8);

impl Error {
    pub const INVALID: Self = Self(1);
    pub const NO_SPACE: Self = Self(2);
    const NOT_FOUND: Self = Self(4);
    pub const UNSUPPORTED: Self = Self(5);
    pub const CORRUPT: Self = Self(9);

    /// Stable integer value from `xlink_status_t`.
    pub const fn code(self) -> u8 {
        self.0
    }
}

impl fmt::Display for Error {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match *self {
            Self::INVALID => f.write_str("invalid XLink fields or TLVs"),
            Self::NO_SPACE => f.write_str("insufficient XLink output capacity"),
            Self::UNSUPPORTED => f.write_str("unsupported XLink wire feature"),
            Self::CORRUPT => f.write_str("corrupt XLink packet"),
            _ => write!(f, "XLink SDK status {}", self.0),
        }
    }
}

impl core::error::Error for Error {}

fn check(status: u8) -> Result<(), Error> {
    if status == 0 {
        Ok(())
    } else {
        Err(Error(status))
    }
}

extern "C" {
    fn xlink_rust_encode(
        header: *const Header,
        extensions: *const u8,
        ext_size: u8,
        payload: *const u8,
        payload_size: u16,
        out: *mut u8,
        capacity: usize,
        written: *mut usize,
    ) -> u8;
    fn xlink_rust_decode(
        input: *const u8,
        size: usize,
        header: *mut Header,
        ranges: *mut usize,
    ) -> u8;
    fn xlink_rust_reference(
        kind: u8,
        extensions: *const u8,
        ext_size: u8,
        session: *mut u32,
        sequence: *mut u16,
    ) -> u8;
    fn xlink_wire_reference(out: *mut u8, session: u32, sequence: u16);
}

/// A packet borrowing its extension bytes and payload. Both spans may be empty.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub struct Packet<'a> {
    pub header: Header,
    pub extensions: &'a [u8],
    pub payload: &'a [u8],
}

/// Serialize the original request or reliable message identity for a response or ACK.
pub fn reference_tlv(session: u32, sequence: u16) -> [u8; 8] {
    let mut out = [0; 8];
    // SAFETY: the shim statically checks XLINK_REFERENCE_SIZE against this buffer.
    unsafe { xlink_wire_reference(out.as_mut_ptr(), session, sequence) };
    out
}

impl<'a> Packet<'a> {
    /// Validate one entire frame and borrow both byte ranges from the input.
    /// The input must remain live and immutable while the packet is in use.
    ///
    /// ```compile_fail
    /// use xlink_wire::Packet;
    /// let packet = {
    ///     let frame = [0u8; 32];
    ///     Packet::decode(&frame).unwrap()
    /// };
    /// let payload = packet.payload;
    /// ```
    pub fn decode(input: &'a [u8]) -> Result<Self, Error> {
        let mut header = MaybeUninit::<Header>::uninit();
        let mut spans = [0; 4];
        // SAFETY: both outputs are writable throughout the synchronous C call.
        let status = unsafe {
            xlink_rust_decode(
                input.as_ptr(),
                input.len(),
                header.as_mut_ptr(),
                spans.as_mut_ptr(),
            )
        };
        check(status)?;
        let span = |start: usize, size: usize| -> Result<&'a [u8], Error> {
            let end = start.checked_add(size).ok_or(Error::CORRUPT)?;
            input.get(start..end).ok_or(Error::CORRUPT)
        };
        Ok(Self {
            // SAFETY: success initializes every field, including Kind's transparent u8.
            header: unsafe { header.assume_init() },
            extensions: span(spans[0], spans[1])?,
            payload: span(spans[2], spans[3])?,
        })
    }

    /// Validate and encode into caller-owned storage. Failure preserves its bytes.
    /// The returned slice borrows only `out` and contains the complete packet.
    pub fn encode<'out>(&self, out: &'out mut [u8]) -> Result<&'out [u8], Error> {
        let ext_size = u8::try_from(self.extensions.len()).map_err(|_| Error::INVALID)?;
        let payload_size = u16::try_from(self.payload.len()).map_err(|_| Error::INVALID)?;
        let mut written = 0;
        // SAFETY: the shared input spans and exclusive output remain disjoint and
        // borrowed for the synchronous call. Each C length is checked before conversion.
        unsafe {
            check(xlink_rust_encode(
                &self.header,
                self.extensions.as_ptr(),
                ext_size,
                self.payload.as_ptr(),
                payload_size,
                out.as_mut_ptr(),
                out.len(),
                &mut written,
            ))?;
        }
        out.get(..written).ok_or(Error::CORRUPT)
    }

    /// Read the original (session, sequence) in an ACK or response.
    /// Other valid kinds return `Ok(None)`. Malformed extensions return an error.
    pub fn reference(&self) -> Result<Option<(u32, u16)>, Error> {
        let size = u8::try_from(self.extensions.len()).map_err(|_| Error::INVALID)?;
        let (mut session, mut sequence) = (0, 0);
        // SAFETY: the input is readable for size bytes and both outputs are disjoint.
        let status = unsafe {
            xlink_rust_reference(
                self.header.kind.0,
                self.extensions.as_ptr(),
                size,
                &mut session,
                &mut sequence,
            )
        };
        if status == Error::NOT_FOUND.0 {
            return Ok(None);
        }
        check(status)?;
        Ok(Some((session, sequence)))
    }
}
