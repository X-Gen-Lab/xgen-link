//! Bare-metal Compact consumer using the C SDK built for the same Cortex-M0.
#![no_std]

use core::ffi::{c_char, c_int};
use xlink_codec::{Error, Sample};

extern "C" {
    fn xlink_console_put(ch: c_char);
}

#[panic_handler]
fn panic(_: &core::panic::PanicInfo<'_>) -> ! {
    loop {
        core::hint::spin_loop();
    }
}

fn check_sample() -> bool {
    let known = [4, 3, 2, 1, 0x85, 0xff, 0x2d, 0];
    let Ok(sample) = Sample::decode(&known) else {
        return false;
    };
    let mut out = [0x5a; 8];
    sample.sequence == 0x0102_0304
        && sample.payload == &[0x85, 0xff, 0x2d, 0]
        && core::ptr::eq(sample.payload.as_ptr(), known[4..].as_ptr())
        && sample.encode(&mut out[..7]) == Err(Error::NO_SPACE)
        && out == [0x5a; 8]
        && sample.encode(&mut out) == Ok(&known)
        && Sample::decode(&out[..7]).is_err()
}

/// Called by the C reset handler after static memory initialization.
#[no_mangle]
pub extern "C" fn main() -> c_int {
    if !check_sample() {
        return 1;
    }
    for &ch in b"RUST COMPACT XLINK PASS\n" {
        // SAFETY: startup provides one synchronous semihost write per byte.
        unsafe { xlink_console_put(ch as c_char) };
    }
    0
}
