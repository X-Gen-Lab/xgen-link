use xlink_wire::{reference_tlv, Error, Header, Kind, Packet, RELIABLE};

const GOLDEN: &[u8] = &[
    0x11, 3, 7, 18, 2, 0, 9, 0, 0x34, 0x12, 0xfe, 0xff, 4, 3, 2, 1, 3, 0, 0, 0x80, 0xff, 0x6d,
    0x29, 0x11, 0x9b,
];
const SAMPLE: Header = Header {
    kind: Kind::DATA,
    priority: 3,
    hops: 7,
    flags: 0,
    source: 2,
    destination: 9,
    port: 0x1234,
    sequence: 65534,
    session: 0x01020304,
};

#[test]
fn matches_published_c_and_python_vector_and_borrows_payload() {
    let received = Packet::decode(GOLDEN).unwrap();
    assert_eq!(received.header, SAMPLE);
    assert_eq!(received.payload, [0, 128, 255]);
    assert_eq!(received.payload.as_ptr(), GOLDEN[18..].as_ptr());
    assert_eq!(received.reference().unwrap(), None);
    let mut out = [0xee; 26];
    assert_eq!(received.encode(&mut out).unwrap(), GOLDEN);
    assert_eq!(out[25], 0xee);
}

#[test]
fn rpc_reference_is_checked_by_the_c_codec() {
    let extensions = reference_tlv(0x76543210, 0xabcd);
    let packet = Packet {
        header: Header {
            kind: Kind::RESPONSE,
            ..SAMPLE
        },
        extensions: &extensions,
        payload: &[0xa5],
    };
    assert_eq!(extensions, [0x81, 6, 0x10, 0x32, 0x54, 0x76, 0xcd, 0xab]);
    let mut storage = [0; 64];
    let encoded = packet.encode(&mut storage).unwrap();
    let decoded = Packet::decode(encoded).unwrap();
    assert_eq!(decoded.reference(), Ok(Some((0x76543210, 0xabcd))));
    assert_eq!(decoded.extensions.as_ptr(), encoded[18..].as_ptr());
    let missing = Packet {
        extensions: &[],
        ..packet
    };
    assert_eq!(missing.reference(), Err(Error::INVALID));
    assert_eq!(missing.encode(&mut storage), Err(Error::INVALID));
}

#[test]
fn bounds_and_errors_preserve_output() {
    let mut output = [0xee; 24];
    let m = Packet::decode(GOLDEN).unwrap();
    assert_eq!(m.encode(&mut output), Err(Error::NO_SPACE));
    let oversized = vec![0; 65_536];
    let m = Packet {
        payload: &oversized,
        ..m
    };
    assert_eq!(m.encode(&mut output), Err(Error::INVALID));
    let m = Packet {
        payload: &[],
        extensions: &[0; 256],
        ..m
    };
    assert_eq!(m.encode(&mut output), Err(Error::INVALID));
    let m = Packet {
        extensions: &[0xfd, 0],
        ..m
    };
    assert_eq!(m.reference(), Err(Error::UNSUPPORTED));
    assert_eq!(m.encode(&mut output), Err(Error::UNSUPPORTED));
    assert_eq!(output, [0xee; 24]);
    let mut bad = GOLDEN.to_vec();
    bad[18] ^= 2;
    assert_eq!(Packet::decode(&bad), Err(Error::CORRUPT));
    bad[0] = 0x21;
    assert_eq!(Packet::decode(&bad), Err(Error::UNSUPPORTED));
    assert_eq!(Packet::decode(&[]), Err(Error::CORRUPT));
    assert_eq!(Packet::decode(&GOLDEN[..24]), Err(Error::CORRUPT));
}

#[test]
fn zero_length_and_reliable_request_roundtrip() {
    let m = Packet {
        header: Header {
            kind: Kind::REQUEST,
            flags: RELIABLE,
            ..SAMPLE
        },
        extensions: &[],
        payload: &[],
    };
    let mut bytes = [0; 22];
    assert_eq!(Packet::decode(m.encode(&mut bytes).unwrap()).unwrap(), m);
}
