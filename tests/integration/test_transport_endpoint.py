"""Verify M1 records on the M3 endpoint and seed the standalone codec fuzzer."""

import argparse
import json
from pathlib import Path
import struct
import subprocess

ROOT = Path(__file__).resolve().parents[2]


def crc32c(data):
    crc = 0xffffffff
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ (0x82f63b78 if crc & 1 else 0)
    return (crc ^ 0xffffffff).to_bytes(4, "little")


def envelope(pdu):
    raw = b"\x01" + pdu
    return raw + crc32c(raw)


def mutate(pdu, offset, value):
    body = bytearray(pdu[:-4])
    body[offset] = value
    return envelope(body + crc32c(body))


def canonical_pdus():
    rows = json.loads((ROOT / "tests/research/m1/layout/vectors.json").read_text())["workloads"]
    return {row["name"]: bytes.fromhex(row["a_pdu"]) for row in rows}


def messaging_envelopes():
    message = b"\x82\x18" + struct.pack("<QQQ", 7, 0x20, 9)
    transaction = b"\x83\x10" + struct.pack("<QQ", 9, 0x40)
    ack = b"\x85\x09" + struct.pack("<QB", 0x20, 2)
    data = b"\x86\x11" + struct.pack("<QIIB", 0x60, 17, 0, 2)
    for name, kind, details, payload in (
        ("event", 0xA2, b"", b"evt"),
        ("group-event", 0xA8, b"", b"evt"),
        ("terminal-response", 0xA4, transaction + b"\x84\x01\x02", b""),
        ("ack", 0xA5, ack, b""),
        ("stream-data", 0xA6, data, b"1024"),
    ):
        extensions = message + details
        header = struct.pack("<4B6H", kind, 0, 2, 16 + len(extensions), len(payload),
                             0x101, 0x102, 0x40, 0x41, 1)
        body = header + extensions + payload
        yield name, envelope(body + crc32c(body))


def write_corpus(output):
    output.mkdir(parents=True, exist_ok=True)
    pdus = canonical_pdus()
    for name, pdu in pdus.items():
        (output / name).write_bytes(envelope(pdu))
    (output / "group-sample").write_bytes(mutate(pdus["sample4"], 0, 0xA7))
    for name, record in messaging_envelopes():
        (output / name).write_bytes(record)
    vectors = json.loads((ROOT / "tests/vectors/encoding.json").read_text())
    transit = next(row for row in vectors["hop"] if row["case"] == "opaque-to-router")
    (output / "opaque-transit").write_bytes(bytes.fromhex(transit["ingress"]))
    (output / "zero-hops").write_bytes(bytes.fromhex(transit["egress"]))
    sample = next(row for row in vectors["compact"] if row["case"] == "motion")
    (output / "compact").write_bytes(bytes.fromhex(sample["data"]))
    protected = json.loads((ROOT / "tests/research/m1/assurance/vectors.json").read_text())
    for name in ("hop", "hop_resealed", "end", "end_forwarded"):
        (output / f"protected-{name}").write_bytes(bytes.fromhex(protected["expected_records"][name]))


def main(peer):
    profiles = json.loads((ROOT / "tests/research/m1/codec/workloads.json").read_text())["workloads"]
    known = canonical_pdus()
    names = ["sample0", "sample4", "sample8", "sample256", "request2", "response2"]

    def run(i, data, status):
        result = subprocess.run([peer, str(i), data.hex(), status], capture_output=True,
                                text=True, timeout=5)
        if result.returncode:
            raise RuntimeError(f"{names[i]} ({status}): {result.stderr}")
        if bytes.fromhex(result.stdout) != envelope(known[names[i]]):
            raise ValueError(f"production encoder differs from literal {names[i]}")

    subprocess.run([peer], check=True, timeout=5)
    for i, name in enumerate(names):
        pdu = known[name]
        raw = envelope(pdu)
        if raw[-4:].hex() != profiles[i]["one_hop_crc_le"]:
            raise ValueError(f"inconsistent frozen outer CRC for {name}")
        run(i, raw, "ok")
        run(i, raw[:-1] + bytes([raw[-1] ^ 1]), "corrupt")
        bad_inner = pdu[:-1] + bytes([pdu[-1] ^ 1])
        run(i, envelope(bad_inner), "corrupt")
        run(i, mutate(pdu, 2, pdu[2] ^ 1), "denied")
        run(i, mutate(pdu, 18, pdu[18] ^ 1), "denied")
    pdu = known["sample4"]
    for tag, status in ((7, "ok"), (0x87, "unsupported"), (0x85, "corrupt"), (1, "corrupt")):
        h = pdu[3]
        body = bytearray(pdu[:h] + bytes([tag, 1, 7]) + pdu[h:-4])
        body[3] += 3
        run(1, envelope(body + crc32c(body)), status)
    run(1, mutate(pdu, 17, 19), "corrupt")
    run(1, mutate(pdu, 4, 5), "corrupt")
    run(4, mutate(known["request2"], 44, 6), "denied")
    run(5, mutate(known["response2"], 62, 7), "unsupported")
    print("Six fixed Canonical A records, independent CRCs, TLVs, Compact generation and timed adoption passed.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--peer")
    action.add_argument("--write-corpus", type=Path)
    args = parser.parse_args()
    if args.peer:
        main(args.peer)
    else:
        write_corpus(args.write_corpus)
