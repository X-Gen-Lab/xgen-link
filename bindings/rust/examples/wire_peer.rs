//! Byte-for-byte interoperability peer. Binary data uses stdin and stdout.
use std::io::{self, Read, Write};
use xlink_wire::{reference_tlv, Header, Kind, Packet, RELIABLE};

fn run() -> Result<(), Box<dyn std::error::Error>> {
    let action = std::env::args()
        .nth(1)
        .ok_or("expected emit, roundtrip, reference or reply")?;
    let mut input = Vec::new();
    let mut packet = if action == "emit" {
        Packet {
            header: Header {
                session: 0x01020304,
                source: 2,
                destination: 9,
                port: 0x1234,
                sequence: 65534,
                kind: Kind::DATA,
                priority: 3,
                hops: 7,
                flags: 0,
            },
            extensions: &[],
            payload: &[0, 128, 255],
        }
    } else {
        io::stdin().take(2049).read_to_end(&mut input)?;
        if input.len() > 2048 {
            return Err("peer MTU exceeded".into());
        }
        Packet::decode(&input)?
    };
    let reference;
    match action.as_str() {
        "emit" | "roundtrip" => (),
        "reference" => {
            let (session, sequence) = packet.reference()?.ok_or("packet carries no reference")?;
            println!("{session} {sequence}");
            return Ok(());
        }
        "reply" if packet.header.kind == Kind::REQUEST && packet.header.flags == RELIABLE => {
            reference = reference_tlv(packet.header.session, packet.header.sequence);
            packet.extensions = &reference;
            let h = &mut packet.header;
            std::mem::swap(&mut h.source, &mut h.destination);
            h.kind = Kind::RESPONSE;
            h.flags = 0;
            h.session = 42;
            h.sequence = 0;
        }
        _ => return Err("invalid action or request".into()),
    }
    let mut out = [0; 2048];
    io::stdout().write_all(packet.encode(&mut out)?)?;
    Ok(())
}

fn main() -> std::process::ExitCode {
    match run() {
        Ok(()) => std::process::ExitCode::SUCCESS,
        Err(error) => {
            eprintln!("{error}");
            std::process::ExitCode::FAILURE
        }
    }
}
