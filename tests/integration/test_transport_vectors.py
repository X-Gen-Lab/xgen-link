"""Compare each direction of the production segmented CAN binding with the M1 records."""

import argparse
import json
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
M1 = ROOT / "tests/research/m1"
sys.path.insert(0, str(M1 / "transport"))
from segmentation import segment_frames

WORKLOADS = {
    "sample0": "sample-empty", "sample4": "sample-motion", "sample8": "sample-eight",
    "sample256": "sample-bulk", "request2": "rpc-request", "response2": "rpc-response",
}


def load(path):
    return json.loads((M1 / path).read_text(encoding="utf-8"))


def run(peer, direction, mtu, data, *args):
    result = subprocess.run([peer, direction, str(mtu), *args], input=data, capture_output=True, timeout=10)
    if result.returncode:
        raise RuntimeError(f"{direction} MTU {mtu}: peer returned {result.returncode}, "
                           f"{result.stderr.decode(errors='replace')}")
    return result.stdout


def cross_check(peer, mtu, record, frames, case, schema_index=None):
    # A length byte preserves the physical DLC boundaries through the test pipe.
    trace = b"".join(bytes([len(frame)]) + frame for frame in frames)
    if run(peer, "tx", mtu, record) != trace:
        raise ValueError(f"{case}: TX frame data or DLC differ at MTU {mtu}")
    if run(peer, "rx", mtu, trace) != record:
        raise ValueError(f"{case}: RX bytes differ at MTU {mtu}")
    if schema_index is not None:
        run(peer, "deliver", mtu, trace, str(schema_index))


def verify(peer):
    witness = load("transport/vectors.json")["format_witness"]
    raw = bytes.fromhex(witness["record"])
    transfer_id = witness["transfer_id"]
    for mtu, bus in [(8, "classic"), (64, "fd")]:
        literal = [bytes.fromhex(frame) for frame in witness[bus]]
        cross_check(peer, mtu, raw, literal, "literal 9-byte transfer")

    records = {row["name"]: row for row in load("layout/vectors.json")["workloads"]}
    profiles = {row["name"]: row for row in load("codec/workloads.json")["workloads"]}
    if records.keys() != WORKLOADS.keys():
        raise ValueError("M1 transport workload inventory changed")
    for schema_index, (name, profile_name) in enumerate(WORKLOADS.items()):
        row, profile = records[name], profiles[profile_name]
        pdu = bytes.fromhex(row["a_pdu"])
        record = b"\x01" + pdu + bytes.fromhex(profile["one_hop_crc_le"])
        for mtu, index in ((8, 2), (64, 4)):
            frames = segment_frames(record, mtu, transfer_id)
            if [len(frames), sum(map(len, frames))] != row["a_cost"][index:index + 2]:
                raise ValueError(f"{row['name']}: inconsistent fixed M1 geometry at MTU {mtu}")
            cross_check(peer, mtu, record, frames, name, schema_index)

    # Exercise each FD DLC transition, multi-frame tails, and both u8 and u16 boundaries.
    sizes = (*range(1, 66), 119, 120, 121, 254, 255, 256, 257, 32767, 32768, 65534, 65535)
    pattern = bytes(range(251))
    for size in sizes:
        record = (pattern * ((size + len(pattern) - 1) // len(pattern)))[:size]
        for mtu in (8, 64):
            cross_check(peer, mtu, record, segment_frames(record, mtu, transfer_id), f"{size} bytes")
    print(f"Matched both directions on Classic CAN and CAN FD for the literal transfer, "
          f"six Canonical envelopes through kernel dispatch and {len(sizes)} record lengths.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--peer", required=True, type=Path)
    verify(parser.parse_args().peer.resolve())
