//! Cortex-M0 consumer linked with the same startup as the C Tiny endpoint.
#![no_std]

use core::ffi::{c_char, c_int};
use xlink_wire::{reference_tlv, Header, Kind, Packet};

extern "C" {
    fn xlink_console_put(ch: c_char);
}

#[panic_handler]
fn panic(_: &core::panic::PanicInfo<'_>) -> ! {
    loop {
        core::hint::spin_loop();
    }
}

fn check_wire() -> Option<()> {
    let expected = [
        0x11, 3, 7, 18, 2, 0, 9, 0, 0x34, 0x12, 0xfe, 0xff, 4, 3, 2, 1, 3, 0, 0, 0x80, 0xff, 0x6d,
        0x29, 0x11, 0x9b,
    ];
    let m = Packet::decode(&expected).ok()?;
    let mut out = [0; 40];
    if m.payload != [0, 128, 255] || m.encode(&mut out).ok()? != expected {
        return None;
    }
    let reference = reference_tlv(m.header.session, m.header.sequence);
    let response = Packet {
        header: Header {
            source: m.header.destination,
            destination: m.header.source,
            kind: Kind::RESPONSE,
            ..m.header
        },
        extensions: &reference,
        payload: m.payload,
    };
    let returned = Packet::decode(response.encode(&mut out).ok()?).ok()?;
    let original = returned.reference().ok()??;
    (original == (0x01020304, 65534)).then_some(())
}

/// Called by the semihosted C reset handler after static memory initialization.
#[no_mangle]
pub extern "C" fn main() -> c_int {
    if check_wire().is_none() {
        return 1;
    }
    for &ch in b"RUST XLINK PASS\n" {
        // SAFETY: startup provides one synchronous semihost write for each ASCII byte.
        unsafe {
            xlink_console_put(ch as c_char);
        }
    }
    0
}
