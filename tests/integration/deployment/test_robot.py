"""Exercise reference-role executables with independent wire and service inputs."""

import argparse
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "docs/specification/vectors"))
from check_encoding import canonical, checked_record, crc32c


CONTROLLER = [1, 0x0102, 0x41]
LINUX = [1, 0x0201, 0x51]
SERVICE = [1, 0x0103, 0x61]
PEERS = {(1, CONTROLLER[1]): 9, (1, LINUX[1]): 11, (1, SERVICE[1]): 13}
DEPLOYMENT = {
    "binding": {"source": CONTROLLER, "destination": LINUX, "traffic_class": 1,
                "flow_id": "status", "schema": "velocity-i16-v1"},
    "rpc_binding": {"client": LINUX, "service": SERVICE, "traffic_class": 2,
                    "request_bytes": 2, "response_bytes": 2},
}


def invoke(*argv, data=None, accepted=True):
    result = subprocess.run(argv, input=data, capture_output=True, timeout=8)
    if accepted and result.returncode != 0:
        details = result.stderr.decode(errors="replace")
        raise RuntimeError(f"{argv} failed ({result.returncode}): {details}")
    if not accepted and not 0 < result.returncode < 128:
        raise RuntimeError(f"{argv} must reject normally, exit code was {result.returncode}")
    return result.stdout


def equal(actual, expected, case):
    if actual != expected:
        raise ValueError(f"{case}: expected {expected!r}, received {actual!r}")


def add_crc(body):
    return body + struct.pack("<I", crc32c(body))


def unpack(wire):
    outer = checked_record(wire)
    return outer[0], outer[1:]


def inspect(wire, hops, kind):
    allowance, pdu = unpack(wire)
    equal(allowance, hops, f"{kind} hop allowance")
    record = canonical(pdu, {}, PEERS, DEPLOYMENT)
    equal(record["kind"], kind, "Canonical kind")
    return record


def change_field(wire, offset, fmt, value):
    """Change a fixed-width field and renew both CRCs to reach semantic checks."""
    hops, pdu = unpack(wire)
    body = bytearray(checked_record(pdu))
    struct.pack_into(fmt, body, offset, value)
    return add_crc(bytes([hops]) + add_crc(bytes(body)))


def exchange(directory, command, raw, *, accepted=True):
    source, destination = directory / "in.bin", directory / "out.bin"
    source.write_bytes(raw)
    destination.unlink(missing_ok=True)
    invoke(*command, source, destination, accepted=accepted)
    if accepted:
        return destination.read_bytes()
    equal(destination.exists(), False, "rejected input published output")


def routed(directory, relay, wire):
    hops, pdu = unpack(wire)
    transmitted = exchange(directory, relay, wire)
    equal(transmitted, add_crc(bytes([hops - 1]) + pdu), "immutable PDU across failover")
    return transmitted


def frame(record):
    return struct.pack("<H", len(record)) + record


def samples(directory, args, relay):
    leaf = directory / "leaf.bin"
    invoke(args.leaf, leaf)
    published = leaf.read_bytes()
    equal(published, bytes.fromhex("04 03 02 01 85 ff 2d 00"), "fixed leaf mailbox")

    for seq, linear, angular in (
        struct.unpack("<Ihh", published),
        (0xFFFFFFFF, 101, -32768),
        (0, -101, 32767),
        (0x11223344, 37, 0),
    ):
        raw = struct.pack("<Ihh", seq, linear, angular)
        status = exchange(directory, [args.controller], raw)
        equal(len(status), 51, "clear status record size")
        record = inspect(status, 2, "SAMPLE")
        equal(record["sequence"], seq, "sample identity")
        adopted = min(100, max(-100, linear))
        equal(struct.unpack("<hh", bytes.fromhex(record["payload"])),
              (adopted, angular), "adopted velocities")
        final = directory / "monitor.bin"
        final.write_bytes(routed(directory, relay, status))
        equal(json.loads(invoke(args.monitor, final)), {
            "sequence": seq, "linear_mm_s": adopted, "angular_mrad_s": angular,
        }, "Linux business observation of the routed record")

    for incomplete in (b"", published[:-1], published + b"\0"):
        exchange(directory, [args.controller], incomplete, accepted=False)

    hops, pdu = unpack(status)
    for invalid in (
        status[:-1], status + b"\0", bytes([hops ^ 1]) + status[1:],
        add_crc(b"\0" + pdu),
        change_field(status, 14, "<H", 2),  # foreign domain
        change_field(status, 18, "<Q", 8),  # previous source generation
    ):
        exchange(directory, relay, invalid, accepted=False)

    # The relay owns only the hop envelope, even when the endpoint adds a TLV.
    body = bytearray(checked_record(pdu))
    header_size = body[3]
    extension = bytes.fromhex("31 02 00 ff")
    body[header_size:header_size] = extension
    body[3] += len(extension)
    routed(directory, relay, add_crc(bytes([hops]) + add_crc(bytes(body))))

    # Transit checks the sender. The endpoint also fences its own generation.
    final.write_bytes(routed(directory, relay, change_field(status, 26, "<Q", 10)))
    invoke(args.monitor, final, accepted=False)
    for truncated in (b"\x33", struct.pack("<H", len(status)) + status[:-1]):
        equal(invoke(*relay, "session", data=truncated, accepted=False), b"",
              "a truncated session frame must not publish a handoff")


def rpc(directory, args, relay):
    original, received = directory / "request.bin", directory / "reply.bin"
    for requested in (None, 17, 2000):
        value = 1200 if requested is None else requested
        invoke(args.config, "request", original, *([] if requested is None else [str(value)]))
        request = original.read_bytes()
        call = inspect(request, 2, "REQUEST")
        equal(call["payload"], struct.pack("<H", value).hex(" "), "requested limit")
        forwarded = routed(directory, relay, request)
        reply = exchange(directory, [args.config, "serve"], forwarded)
        completion = inspect(reply, 2, "RESPONSE")
        equal(completion["payload"], call["payload"], "applied limit")
        equal(completion["transaction_id"], call["transaction_id"], "RPC correlation")
        equal(completion["outcome"], 0, "RPC outcome")
        received.write_bytes(routed(directory, relay, reply))
        invoke(args.config, "verify", original, received)

    # Independently valid wire records with a wrong epoch, result or operation
    # must reach the endpoint's business and pending-transaction checks.
    for invalid in (
        forwarded[:-1], forwarded + b"\0",
        change_field(forwarded, 34, "<Q", 12),  # Message TLV target generation
        change_field(forwarded, forwarded[4], "<H", 2001),  # application limit
    ):
        exchange(directory, [args.config, "serve"], invalid, accepted=False)

    good = received.read_bytes()
    invoke(args.config, "verify", original, received, "29999")
    invoke(args.config, "verify", original, received, "30000", accepted=False)
    conflicting = directory / "changed-retry.bin"
    conflicting.write_bytes(change_field(forwarded, forwarded[4], "<H", 1))
    original_ingress = directory / "original-ingress.bin"
    original_ingress.write_bytes(forwarded)
    unsent = directory / "unsent.bin"
    invoke(args.config, "serve", original_ingress, unsent, conflicting, accepted=False)
    equal(unsent.exists(), False, "conflicting retry published a result")

    for invalid in (
        good[:-1], good + b"\0",
        change_field(good, 18, "<Q", 12),  # Message TLV source generation
        change_field(good, 52, "<Q", call["transaction_id"] ^ 1),
        change_field(good, good[4], "<H", 1999),
    ):
        received.write_bytes(invalid)
        invoke(args.config, "verify", original, received, accepted=False)
    rejected_reply = change_field(good, 52, "<Q", call["transaction_id"] ^ 1)
    for feedback in (b"", frame(rejected_reply)):
        outgoing = invoke(args.config, "client", str(value), data=feedback, accepted=False)
        equal(outgoing, frame(request) * 2, "one unresolved request and retry in the live client")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for role in ("leaf", "controller", "relay", "config", "monitor"):
        parser.add_argument("--" + role, type=Path, required=True)
    parser.add_argument("--vcan", metavar="IFACE")
    args = parser.parse_args()
    relay = [args.relay] + (["--vcan", args.vcan] if args.vcan else [])
    with tempfile.TemporaryDirectory(prefix="xlink-robot-") as tmp:
        samples(Path(tmp), args, relay)
        rpc(Path(tmp), args, relay)
    print("Verified independent sample adoption, immutable routing, RPC results and invalid-input refusal.")


if __name__ == "__main__":
    main()
