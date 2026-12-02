"""Exchange actual encoded packets among Rust, Python and the installed SDK's C peer."""
import argparse
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tools"))
from xlink import Kind, Packet, decode, encode
from xlink.wire import RELIABLE


def invoke(peer, action, raw=b""):
    return subprocess.run([peer, action], input=raw, capture_output=True, check=True,
                          timeout=10).stdout


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--c-peer", type=Path, required=True)
    parser.add_argument("--rust-peer", type=Path, required=True)
    args = parser.parse_args()
    c, rust = args.c_peer.resolve(), args.rust_peer.resolve()
    sample = Packet(Kind.DATA, 2, 9, 0x1234, 65534, 0x01020304, bytes([0, 128, 255]),
                    priority=3, hops=7)
    golden = bytes.fromhex("11030712020009003412feff0403020103000080ff6d29119b")
    assert encode(sample) == invoke(c, "emit") == invoke(rust, "emit") == golden
    for first, second in [(rust, c), (c, rust)]:
        raw = invoke(second, "roundtrip", invoke(first, "roundtrip", golden))
        assert decode(raw) == sample
    request = Packet(Kind.REQUEST, 23, 71, 0x9222, 0xfedb, 0xabcdef01,
                     b"\x00\xffreply", flags=RELIABLE)
    returned = []
    for responder, receiver in [(c, rust), (rust, c)]:
        request_wire = invoke(receiver, "roundtrip", encode(request))
        response = invoke(responder, "reply", request_wire)
        checked = invoke(receiver, "roundtrip", response)
        decoded = decode(checked)
        assert decoded.type == Kind.RESPONSE and decoded.payload == request.payload
        assert (decoded.source, decoded.destination, decoded.port) == (71, 23, request.port)
        assert decoded.reference == (request.session, request.sequence)
        assert invoke(rust, "reference", checked).strip() == b"2882400001 65243"
        returned.append(checked)
    assert returned[0] == returned[1]
    print("C, Python and Rust agree on DATA and both RPC response directions")


if __name__ == "__main__":
    main()
