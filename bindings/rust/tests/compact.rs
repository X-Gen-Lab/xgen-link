//! End-to-end calls through the installed C codec using the M1 Compact record.

use xlink_codec::{Error, Sample};

const RECORD: [u8; 8] = [4, 3, 2, 1, 0x85, 0xff, 0x2d, 0x00];

#[test]
fn known_record_returns_a_borrow_from_the_original_buffer() {
    let input = RECORD;
    let sample = Sample::decode(&input).unwrap();
    assert_eq!(sample.sequence, 0x0102_0304);
    assert_eq!(sample.payload, &[0x85, 0xff, 0x2d, 0x00]);
    assert!(core::ptr::eq(sample.payload.as_ptr(), input[4..].as_ptr()));

    let mut output = [0xa5; 10];
    assert_eq!(sample.encode(&mut output).unwrap(), &RECORD);
    assert_eq!(&output[8..], &[0xa5; 2]);
}

#[test]
fn incomplete_and_extra_bytes_are_rejected() {
    let mut wire = [0u8; 9];
    wire[..8].copy_from_slice(&RECORD);
    for length in [0, 1, 7, 9] {
        assert_eq!(Sample::decode(&wire[..length]), Err(Error::CORRUPT));
    }
}

#[test]
fn short_outputs_keep_their_original_bytes() {
    let sample = Sample {
        sequence: u32::MAX,
        payload: &[0, 0xff, 0x80, 0],
    };
    for length in 0..8 {
        let mut out = [0x5a; 8];
        assert_eq!(sample.encode(&mut out[..length]), Err(Error::NO_SPACE));
        assert_eq!(out, [0x5a; 8]);
    }
    let mut out = [0u8; 8];
    assert_eq!(
        sample.encode(&mut out).unwrap(),
        &[0xff, 0xff, 0xff, 0xff, 0, 0xff, 0x80, 0],
    );
    assert_eq!(Sample::decode(&out).unwrap(), sample);
}
