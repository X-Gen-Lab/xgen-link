"""Move actual encoder output across Classic CAN and CAN FD to the receiving endpoint."""

import json
from pathlib import Path
import sys
import tempfile

from codec import check as native
from layout import check as layout
from local import LocalSlot
from transport.segmentation import round_trip_record, segment_frames


HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[1] / "docs/specification/vectors"))
from assurance import protection


CASES = {
    "sample0": "sample-empty", "sample4": "sample-motion", "sample8": "sample-eight",
    "sample256": "sample-bulk", "request2": "rpc-request", "response2": "rpc-response",
}


def equal(observed, expected, label):
    if observed != expected:
        raise ValueError(f"{label}: expected {expected!r}, observed {observed!r}")


def transfer(envelope, mtu, count, data_bytes):
    recovered, actual = round_trip_record(envelope, mtu)
    equal((recovered, actual), (envelope, count), f"MTU {mtu} reassembly")
    equal(sum(map(len, segment_frames(envelope, mtu, 0))), data_bytes, f"MTU {mtu} data bytes")
    return recovered


def protected_motion(peer, pdu, message):
    fixtures = json.loads((HERE / "assurance/vectors.json").read_text())
    config = fixtures["associations"]["end"]
    assoc = protection.Association(config["scope"], config["id"], bytes.fromhex(config["key"]), config["prefix"])
    record = protection.seal(pdu, 1, assoc, 10)
    equal(record, bytes.fromhex(fixtures["expected_records"]["end"]), "protected input")
    first = transfer(record, 8, 20, 160)
    forwarded = protection.route_end(first)
    equal(forwarded, bytes.fromhex(fixtures["expected_records"]["end_forwarded"]), "protected relay")
    last = transfer(forwarded, 64, 2, 88)
    window = protection.ReplayWindow(assoc, 0)

    def inspect(clear):
        equal(native.decode_workload(peer, "sample-motion", clear), message, "authenticated endpoint")

    equal(protection.open_record(last, protection.END, inspect, assoc, window), pdu, "protected delivery")
    try:
        protection.open_record(last, protection.END, inspect, assoc, window)
    except protection.Invalid:
        return
    raise ValueError("protected endpoint accepted a repeated counter")


def run(peer):
    captures = json.loads((HERE / "layout/vectors.json").read_text())["workloads"]
    messages = layout.workloads()
    pdus = native.workload_records(peer)
    equal(set(pdus), set(CASES.values()), "C producer workload coverage")
    equal(sorted(item["name"] for item in captures), sorted(CASES), "literal coverage")
    slot = LocalSlot(messages)
    for row in captures:
        case = row["name"]
        binding = CASES[case]
        message = messages[case]
        submitted = native.local(binding)
        data = bytearray.fromhex(submitted["payload"])
        equal(slot.submit(case, {**submitted, "target_generation": 0}, data, 0, 5), "binding", "old binding")
        equal(slot.submit(case, submitted, data, 0, 5), "queued", "deferred local copy")
        equal(slot.submit(case, submitted, data, 1, 5), "busy", "local capacity")
        equal(slot.submit("missing", submitted, data, 1, 5), "binding", "unknown local route")
        number = "sequence" if submitted["kind"] == "SAMPLE" else "transaction_id"
        bits = 32 if submitted["kind"] == "SAMPLE" else 64
        for value in (-1, 1 << bits, None):
            equal(slot.submit(case, {**submitted, number: value}, data, 1, 5), "identity", f"{case} width")
        if submitted["kind"] != "SAMPLE":
            invalid = [{**submitted, "requester_generation": 0}]
            if submitted["kind"] == "RESPONSE":
                invalid.append({**submitted, "outcome": 1})
            for bad in invalid:
                equal(slot.submit(case, bad, data, 1, 5), "identity", f"{case} local RPC refusal")
                try:
                    native.encode(peer, binding, bad)
                except ValueError:
                    pass
                else:
                    raise ValueError(f"{case}: Canonical admitted a refused RPC")
        data[:] = bytes(len(data))
        equal(slot.poll(1), message, f"{case} COPY after caller reuses storage")
        equal(slot.poll(2), None, "single local dispatch")
        equal(slot.submit(case, submitted, data, 3, 5), "queued", "last-second admission")
        equal(slot.poll(5), None, "expiry at adoption")
        pdu = pdus[binding]
        equal(pdu, bytes.fromhex(row["a_pdu"]), f"{case} C encoder vs independent A literal")
        envelope = native.wrap(peer, pdu, 1)
        a_size, e_size, classic, classic_bytes, fd, fd_bytes = row["a_cost"]
        equal((len(pdu), len(envelope)), (a_size, e_size), f"{case} A length")
        first_hop = transfer(envelope, 8, classic, classic_bytes)
        forwarded = native.forward(peer, first_hop)
        equal(forwarded, layout.guarded(b"\x00" + pdu), f"{case} immutable PDU after forwarding")
        last_hop = transfer(forwarded, 64, fd, fd_bytes)
        equal(native.decode_hop(peer, binding, last_hop), message, f"{case} C receiving endpoint")

        short = layout.encode_short(message)
        equal(short, bytes.fromhex(row["b_pdu"]), f"{case} B encoder vs literal")
        short_envelope = layout.guarded(b"\x01" + short)
        b_size, e_size, classic, classic_bytes, fd, fd_bytes = row["b_cost"]
        equal((len(short), len(short_envelope)), (b_size, e_size), f"{case} B length")
        for mtu, count, size in ((8, classic, classic_bytes), (64, fd, fd_bytes)):
            received = transfer(short_envelope, mtu, count, size)
            equal(layout.guarded(received[:-4]), received, f"{case} B envelope checksum")
            equal(layout.decode_short(received[1:-4], messages.values()), message, f"{case} B endpoint")
    protected_motion(peer, pdus["sample-motion"], messages["sample4"])
    print("6 local deliveries and 24 layout/MTU comparisons passed, including "
          "6 C-encoded Classic-to-FD routed deliveries. The protected route rejected replay.")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as directory:
        run(native.build_codec(directory))
