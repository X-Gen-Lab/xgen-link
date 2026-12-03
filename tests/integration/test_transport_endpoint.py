"""Compare independently stored M1 Canonical PDU and envelope bytes to the production SDK."""

import argparse
import json
from pathlib import Path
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


def main(peer):
    rows = json.loads((ROOT / "research/m1/layout/vectors.json").read_text())["workloads"]
    profiles = json.loads((ROOT / "research/m1/codec/workloads.json").read_text())["workloads"]
    known = {r["name"]: bytes.fromhex(r["a_pdu"]) for r in rows}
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
    for tag, status in ((5, "ok"), (0x85, "unsupported"), (1, "corrupt")):
        h = pdu[3]
        body = bytearray(pdu[:h] + bytes([tag, 1, 7]) + pdu[h:-4])
        body[3] += 3
        run(1, envelope(body + crc32c(body)), status)
    run(1, mutate(pdu, 17, 19), "corrupt")
    run(1, mutate(pdu, 4, 5), "corrupt")
    run(4, mutate(known["request2"], 44, 6), "denied")
    print("Six fixed Canonical A records, independent CRCs, TLVs, Compact generation and timed adoption passed.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--peer", type=Path, required=True)
    main(parser.parse_args().peer.resolve())
