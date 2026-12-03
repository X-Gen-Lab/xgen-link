"""Cross-check a portable C11 peer, the M0 Python reader and an independent writer."""

import argparse
import ctypes as C
import importlib.util
import json
import os
from pathlib import Path
import shlex
import struct
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
M0 = HERE.parents[2] / "docs/specification/vectors"
FIXTURES = json.loads((M0 / "encoding.json").read_text(encoding="utf-8"))
spec = importlib.util.spec_from_file_location("m1_reference_reader", M0 / "check_encoding.py")
reference = importlib.util.module_from_spec(spec)
spec.loader.exec_module(reference)
profile = json.loads((HERE / "workloads.json").read_text(encoding="utf-8"))
WORKLOADS = {row["name"]: row for row in profile["workloads"]}
LIMIT = profile["cap_bytes"]
KINDS = {"SAMPLE": 1, "REQUEST": 3, "RESPONSE": 4}
STATUS = ("OK", "LENGTH", "CAPACITY", "CRC", "FIELDS", "TLV", "UNSUPPORTED",
          "MAPPING", "SCHEMA", "GENERATION", "CAPABILITY", "FORMAT", "UNBOUND",
          "DUPLICATE", "AMBIGUOUS", "STALE", "GAP", "HOPS")

U8, U16, U32, U64, SIZE = C.c_uint8, C.c_uint16, C.c_uint32, C.c_uint64, C.c_size_t
BYTES = C.POINTER(U8)


class Identity(C.Structure):
    _fields_ = [(key, U16) for key in ("domain", "source", "destination",
                                       "source_endpoint", "destination_endpoint")] + [
        ("kind", U8), ("traffic_class", U8), ("source_generation", U64),
        ("target_generation", U64), ("flow", U32), ("schema", U16)]


class Binding(C.Structure):
    _fields_ = [("id", Identity), ("payload_size", U16), ("required_capabilities", U8)]


class Message(C.Structure):
    _fields_ = [("id", Identity), ("message_id", U64), ("requester_generation", U64),
                ("transaction_id", U64), ("sequence", U32), ("outcome", U8),
                ("payload_size", U16), ("payload", BYTES)]


class Channel(C.Structure):
    _fields_ = [("key", U32), ("max_advance", U32), ("priority", U8), ("active", U8)]


class Frame(C.Structure):
    _fields_ = [("identifier", U32), ("data", U8 * 8)]


def build_codec(directory):
    """Build the research-only shared object in the caller's scratch directory."""
    library = Path(directory) / "codec.so"
    compiler = shlex.split(os.environ.get("CC", "cc"))
    subprocess.run([*compiler, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                    "-pedantic", "-fPIC", "-shared", str(HERE / "codec.c"),
                    "-o", str(library)], check=True)
    peer = C.CDLL(str(library.resolve()))
    binding, message, channel = [C.POINTER(t) for t in (Binding, Message, Channel)]
    signatures = {
        "m1_encode": [binding, message, SIZE, BYTES, SIZE, C.POINTER(SIZE)],
        "m1_decode": [binding, BYTES, SIZE, SIZE, message],
        "m1_wrap": [BYTES, SIZE, SIZE, U8, BYTES, SIZE],
        "m1_forward": [BYTES, SIZE, SIZE, BYTES, SIZE],
        "m1_local_hop": [binding, BYTES, SIZE, SIZE, message],
        "m1_compact_encode": [binding, channel, message, C.POINTER(Frame)],
        "m1_compact_decode": [binding, channel, U32, U8, BYTES, SIZE, C.POINTER(U32), message],
        "m1_matches": [message, message],
    }
    for name, arguments in signatures.items():
        function = getattr(peer, name)
        function.argtypes = arguments
        function.restype = C.c_int
    return peer


def check(actual, expected, label):
    if actual != expected:
        raise ValueError(f"{label}: expected {expected!r}, got {actual!r}")


def octets(data):
    return (U8 * len(data)).from_buffer_copy(data)


def local(name):
    """Independent logical input, also the expected representation for a local consumer."""
    row = WORKLOADS[name]
    key = {"SAMPLE": "motion", "REQUEST": "query", "RESPONSE": "reply"}[row["kind"]]
    logical = dict(FIXTURES["logical"][key])
    logical["source"] = [*logical["source"][:2], row["source_endpoint"]]
    logical["destination"] = [*logical["destination"][:2], row["destination_endpoint"]]
    if row["kind"] == "SAMPLE":
        logical.update(flow_id=row["flow"], schema=row["schema"])
        if name != "sample-motion":
            logical["payload"] = bytes(range(row["payload_bytes"])).hex(" ")
    return logical


def as_message(name, logical):
    row = WORKLOADS[name]
    domain, source, source_endpoint = logical["source"]
    target_domain, destination, destination_endpoint = logical["destination"]
    check(target_domain, domain, "same-domain profile")
    flow = logical.get("flow_id", row["flow"])
    schema = row["schema_id"]
    if "schema" in logical:
        schema = next((r["schema_id"] for r in WORKLOADS.values() if r["schema"] == logical["schema"]), 0)
    identity = Identity(domain, source, destination, source_endpoint, destination_endpoint,
                        KINDS[logical["kind"]], logical["traffic_class"], logical["source_generation"],
                        logical["target_generation"], flow, schema)
    data = octets(bytes.fromhex(logical["payload"]))
    return Message(identity, logical.get("message_id", 0), logical.get("requester_generation", 0),
                   logical.get("transaction_id", 0), logical.get("sequence", 0),
                   logical.get("outcome", 0), len(data), data)


def binding_for(name):
    row = WORKLOADS[name]
    return Binding(as_message(name, local(name)).id, row["payload_bytes"], 0)


def read_message(name, message):
    row = WORKLOADS[name]
    identity = message.id
    check((identity.flow, identity.schema), (row["flow"], row["schema_id"]), "static mapping")
    result = {
        "kind": next(name for name, value in KINDS.items() if value == identity.kind),
        "source": [identity.domain, identity.source, identity.source_endpoint],
        "destination": [identity.domain, identity.destination, identity.destination_endpoint],
        "source_generation": identity.source_generation, "target_generation": identity.target_generation,
        "traffic_class": identity.traffic_class,
        "payload": C.string_at(message.payload, message.payload_size).hex(" ")}
    if result["kind"] == "SAMPLE":
        result.update(flow_id=identity.flow, schema=row["schema"], sequence=message.sequence)
    else:
        result.update(message_id=message.message_id, requester_generation=message.requester_generation,
                      transaction_id=message.transaction_id)
        if result["kind"] == "RESPONSE":
            result["outcome"] = message.outcome
    return result


def py_encode(logical):
    """Build candidate A from typed values with struct, independent of the C peer."""
    kind = logical["kind"]
    src_gen, dst_gen = logical["source_generation"], logical["target_generation"]
    if kind == "SAMPLE":
        extension = struct.pack("<BBQQI", 0x81, 20, src_gen, dst_gen, logical["sequence"])
    else:
        extension = struct.pack("<BBQQQBBQQ", 0x82, 24, src_gen, logical["message_id"], dst_gen,
                                0x83, 16, logical["requester_generation"], logical["transaction_id"])
        if kind == "RESPONSE":
            extension += struct.pack("<BBB", 0x84, 1, logical["outcome"])
    domain, src, src_ep = logical["source"]
    _, dst, dst_ep = logical["destination"]
    data = bytes.fromhex(logical["payload"])
    base = struct.pack("<BBBB6H", 0xa0 | KINDS[kind], 0, logical["traffic_class"],
                       16 + len(extension), len(data), src, dst, src_ep, dst_ep, domain)
    raw = base + extension + data
    return raw + struct.pack("<I", reference.crc32c(raw))


def python_read(name, raw):
    """Check the three extra opaque schemas using the same wire contract as SAMPLE.

    M0's original reader accepts only its four-byte velocity mapping and two-byte
    RPC. The additional SAMPLEs have their own explicit static endpoints and size.
    """
    if name in ("sample-motion", "rpc-request", "rpc-response"):
        peers = {(d, n): g for d, n, g in FIXTURES["active_generations"]}
        return reference.canonical(raw, {"max_pdu": LIMIT}, peers, FIXTURES)
    row = WORKLOADS[name]
    if not 20 <= len(raw) <= LIMIT:
        raise ValueError("opaque SAMPLE size")
    body = reference.checked_record(raw)
    vt, flags, traffic, header, length, src, dst, src_ep, dst_ep, domain = struct.unpack_from("<BBBB6H", body)
    if (vt, flags, traffic) != (0xa1, 0, 1) or header < 16 or header > len(body):
        raise ValueError("opaque SAMPLE header")
    if (length, len(body) - header) != (row["payload_bytes"], row["payload_bytes"]):
        raise ValueError("opaque SAMPLE schema")
    fields = reference.extensions(body[16:header], False)
    check(set(fields), {1}, "opaque identity")
    source_gen, target_gen, sequence = struct.unpack("<QQI", fields[1])
    if (domain, src, dst, src_ep, dst_ep, source_gen, target_gen) != (
            1, 0x101, 0x102, row["source_endpoint"], row["destination_endpoint"], 7, 9):
        raise ValueError("opaque SAMPLE deployment")
    return {"kind": "SAMPLE", "source": [domain, src, src_ep],
            "destination": [domain, dst, dst_ep], "traffic_class": traffic,
            "source_generation": source_gen, "target_generation": target_gen,
            "flow_id": row["flow"], "schema": row["schema"], "sequence": sequence,
            "payload": body[header:].hex(" ")}


def encode(peer, name, logical, limit=LIMIT):
    binding = binding_for(name)
    message = as_message(name, logical)
    out, written = (U8 * limit)(), SIZE()
    check(STATUS[peer.m1_encode(binding, message, limit, out, len(out), C.byref(written))],
          "OK", f"{name} encode")
    return bytes(out[:written.value])


def workload_records(peer):
    """Return actual C-produced, immutable E2E PDUs for all six deployments."""
    return {name: encode(peer, name, local(name)) for name in WORKLOADS}


def decode_workload(peer, name, pdu, limit=LIMIT):
    raw = octets(pdu)
    message = Message()
    check(STATUS[peer.m1_decode(binding_for(name), raw, len(raw), limit, message)],
          "OK", f"{name} receive")
    return read_message(name, message)


def wrap(peer, pdu, hops, limit=LIMIT):
    if not 0 <= hops <= 255:
        raise ValueError("remaining hops must fit u8")
    out = (U8 * (len(pdu) + 5))()
    check(STATUS[peer.m1_wrap(octets(pdu), len(pdu), limit, hops, out, len(out))], "OK", "wrap")
    return bytes(out)


def forward(peer, envelope, limit=LIMIT):
    out = (U8 * len(envelope))()
    check(STATUS[peer.m1_forward(octets(envelope), len(envelope), limit, out, len(out))],
          "OK", "forward")
    return bytes(out)


def decode_hop(peer, name, envelope, limit=LIMIT):
    raw = octets(envelope)
    message = Message()
    check(STATUS[peer.m1_local_hop(binding_for(name), raw, len(raw), limit, message)],
          "OK", f"{name} local hop")
    return read_message(name, message)


def sentinel(output):
    C.memset(C.byref(output), 0xa5, C.sizeof(output))
    return bytes(output)


def m0_vectors(peer):
    """Use the unchanged corpus as both rejection oracle and semantic known answer."""
    aliases = {"motion": "sample-motion", "motion_wrap": "sample-motion",
               "query": "rpc-request", "reply": "rpc-response"}
    positive = FIXTURES["logical"]
    for family in ("canonical", "compact", "hop"):
        for case in FIXTURES[family]:
            raw = octets(bytes.fromhex(case[{"canonical": "pdu", "compact": "data", "hop": "ingress"}[family]]))
            expect = case["expect"]
            name = aliases.get(expect, "sample-motion")
            # Select a manifest without trusting it to validate any on-wire fields.
            if family == "canonical" and len(raw) and raw[0] & 0x0f in (3, 4):
                name = "rpc-request" if raw[0] & 0x0f == 3 else "rpc-response"
            binding = binding_for(name)
            binding.required_capabilities = bool(case.get("requires"))
            if "target_generation" in case:
                binding.id.target_generation = case["target_generation"]
            output = Message()
            old = sentinel(output)
            label = f"{family}/{case['case']}"
            if family == "canonical":
                status = peer.m1_decode(binding, raw, len(raw), case.get("max_pdu", 128), output)
            elif family == "compact":
                mapping = FIXTURES["binding"]
                channel = Channel(mapping["can_key"], mapping["sequence_gap_max"], mapping["priority"],
                                  case.get("binding_active", True))
                prev = U32(case["previous"]) if "previous" in case else None
                status = peer.m1_compact_decode(binding, channel, int(case["id"], 16),
                                                case["frame"] == "extended-data", raw, len(raw), prev, output)
            elif case.get("local"):
                status = peer.m1_local_hop(binding, raw, len(raw), 128, output)
            else:
                output = (U8 * len(raw))()
                old = sentinel(output)
                status = peer.m1_forward(raw, len(raw), 128, output, len(raw))
            if expect in positive:
                check(STATUS[status], "OK", label)
                check(read_message(name, output), positive[expect], label)
            elif expect == "LOCAL":
                check(STATUS[status], "OK", label)
                check(read_message(name, output), positive["motion"], label)
            elif expect == "FORWARD":
                check(STATUS[status], "OK", label)
                check(bytes(output), bytes.fromhex(case["egress"]), label)
            else:
                check(STATUS[status], expect, label)
                check(bytes(output), old, f"{label} output atomicity")


def check_workloads(peer):
    rows = []
    for name, pdu in workload_records(peer).items():
        row = WORKLOADS[name]
        expected = local(name)
        python_pdu = py_encode(expected)
        check(pdu, python_pdu, f"{name} bytes")
        check(python_read(name, pdu), expected, f"{name} C → Python")
        check(decode_workload(peer, name, python_pdu), expected, f"{name} Python → C")
        envelope = wrap(peer, pdu, 1)
        check((pdu[-4:].hex(), envelope[-4:].hex()),
              (row["pdu_crc_le"], row["one_hop_crc_le"]), f"{name} fixed trace CRCs")
        check(envelope[1:-4], pdu, f"{name} immutable")
        check(envelope[-4:], struct.pack("<I", reference.crc32c(envelope[:-4])), f"{name} hop CRC")
        delivered = forward(peer, envelope)
        check(delivered[0], 0, f"{name} hop decrement")
        check(delivered[1:-4], pdu, f"{name} transit identity")
        check(decode_hop(peer, name, delivered), expected, f"{name} local")
        sizes = [len(pdu), len(envelope), (len(envelope) + 3) // 4, (len(envelope) + 59) // 60]
        check(sizes, [row[key] for key in ("pdu_bytes", "hop_bytes", "classic", "fd")], name)
        rows.append({"name": name, "pdu_hex": pdu.hex(), "hop_hex": envelope.hex(),
                     "payload_bytes": row["payload_bytes"], "pdu_bytes": sizes[0],
                     "hop_bytes": sizes[1], "classic_frames": sizes[2], "fd_frames": sizes[3]})
    return rows


def compact_frame(peer, logical):
    """Return the C encoder's one Extended Classic CAN data frame (ID, data)."""
    mapping = FIXTURES["binding"]
    channel = Channel(mapping["can_key"], mapping["sequence_gap_max"], mapping["priority"], 1)
    message = as_message("sample-motion", logical)
    frame = Frame()
    check(STATUS[peer.m1_compact_encode(binding_for("sample-motion"), channel, message, frame)],
          "OK", "compact encode")
    return frame.identifier, bytes(frame.data)


def check_known_writers(peer, rows):
    by_name = {item["name"]: item["pdu_hex"] for item in rows}
    for case in FIXTURES["canonical"]:
        if case["case"] in ("sample", "rpc-request", "rpc-response"):
            name = "sample-motion" if case["case"] == "sample" else case["case"]
            check(bytes.fromhex(by_name[name]), bytes.fromhex(case["pdu"]), f"{name} original literal")
    for fields in (("motion", 0x01020304), ("motion_wrap", 0), ("motion", 0xffffffff)):
        logical = dict(FIXTURES["logical"][fields[0]], sequence=fields[1])
        identifier, data = compact_frame(peer, logical)
        case = {"id": f"{identifier:08x}", "frame": "extended-data", "data": data.hex()}
        check(reference.compact(case, FIXTURES["binding"]), logical, "C compact → Python")
        check(identifier, 0x08000123, "CAN arbitration identifier")
        check(data, struct.pack("<Ihh", fields[1], -123, 45), "Python compact → C bytes")


def check_boundaries(peer):
    name = "sample-motion"
    base = local(name)
    pdu = py_encode(base)
    binding = binding_for(name)
    message = as_message(name, base)
    for limit, capacity in ((len(pdu) - 1, 128), (128, len(pdu) - 1), (0, 0)):
        out, written = (U8 * 128)(), SIZE(910)
        old = sentinel(out)
        check(STATUS[peer.m1_encode(binding, message, limit, out, capacity, C.byref(written))],
              "CAPACITY", "bounded encoder")
        check((bytes(out), written.value), (old, 910), "bounded encoder output")
    for mutate, expected in [
            (lambda m: setattr(m.id, "flow", m.id.flow + 1), "MAPPING"),
            (lambda m: setattr(m.id, "schema", m.id.schema + 1), "MAPPING"),
            (lambda m: setattr(m.id, "destination_endpoint", 0), "FIELDS"),
            (lambda m: setattr(m.id, "source_generation", 11), "GENERATION"),
            (lambda m: setattr(m, "payload", None), "SCHEMA")]:
        bad = as_message(name, base)
        mutate(bad)
        out, written = (U8 * 128)(), SIZE(910)
        old = sentinel(out)
        check(STATUS[peer.m1_encode(binding, bad, len(out), out, len(out), C.byref(written))],
              expected, "local admission")
        check((bytes(out), written.value), (old, 910), "rejected local output")
    beyond = octets(b"")
    marker = Message()
    old_marker = sentinel(marker)
    check(STATUS[peer.m1_decode(binding, beyond, 0, 128, marker)], "LENGTH", "empty record")
    check(bytes(marker), old_marker, "empty record output")
    envelope = wrap(peer, pdu, 1)
    for fn, args in ((peer.m1_wrap, (octets(pdu), len(pdu), LIMIT, 1)),
                     (peer.m1_forward, (octets(envelope), len(envelope), LIMIT))):
        out = (U8 * len(envelope))()
        old = sentinel(out)
        check(STATUS[fn(*args, out, len(out) - 1)], "CAPACITY", "hop destination limit")
        check(bytes(out), old, "hop rejected output")
    wrong = struct.pack("<BBBB6H", 0xa1, 0, 1, 250, 65535, 257, 258, 64, 65, 1)
    # A fabricated length that can wrap on a 16-bit size_t cannot authorize any read.
    check(STATUS[peer.m1_decode(binding, octets(wrong + bytes(4)), 20, 128, marker)],
          "LENGTH", "checked geometry")
    # A 16-bit payload field can reach 65535 only when the ABI size and deployment permit the entire PDU.
    large = bytes(range(256)) * 255 + bytes(range(255))
    binding.payload_size = len(large)
    message.payload = octets(large)
    message.payload_size = len(large)
    out, written = (U8 * (42 + len(large)))(), SIZE(910)
    old = sentinel(out)
    check(STATUS[peer.m1_encode(binding, message, 65535, out, len(out), C.byref(written))],
          "CAPACITY", "narrow path")
    check((bytes(out), written.value), (old, 910), "narrow path output")
    check(STATUS[peer.m1_encode(binding, message, len(out), out, len(out), C.byref(written))],
          "OK", "host maximum payload")
    check(bytes(out), py_encode(dict(base, payload=large.hex())), "maximum payload writer")
    decoded = Message()
    check(STATUS[peer.m1_decode(binding, out, written.value, len(out), decoded)], "OK", "maximum read")
    check(C.string_at(decoded.payload, decoded.payload_size), large, "maximum borrowed data")
    # Maximum u8 header with a valid unknown optional item must leave payload aligned at H.
    header = bytearray(pdu[:38])
    header[3] = 255
    body = bytes(header) + bytes((17, 215)) + bytes(215) + bytes.fromhex(base["payload"])
    long_header = body + struct.pack("<I", reference.crc32c(body))
    check(decode_workload(peer, name, long_header), base, "maximum header")
    # Ensure repeated/descending/zero and optionally marked known TLVs fail with a valid CRC.
    for tag, length, expect in ((0, 0, "TLV"), (1, 20, "TLV"), (0x81, 20, "TLV"),
                               (0x82, 24, "FIELDS"), (0x97, 1, "UNSUPPORTED")):
        header = bytearray(pdu[:38])
        if tag == 1:
            header[16] = tag
            extension = b""
        else:
            extension = bytes((tag, length)) + bytes(length)
        header[3] += len(extension)
        body = bytes(header) + extension + bytes.fromhex(base["payload"])
        variant = body + struct.pack("<I", reference.crc32c(body))
        check(STATUS[peer.m1_decode(binding_for(name), octets(variant), len(variant), LIMIT, marker)],
              expect, "valid CRC with invalid extension")
        check(bytes(marker), old_marker, "invalid extension publishes nothing")


def check_compact_admission(peer):
    logical = local("sample-motion")
    message = as_message("sample-motion", logical)
    for key, window, priority, active, required, schema, expected in (
            (1 << 26, 1, 2, 1, 0, 1, "MAPPING"),
            (2, 0, 2, 1, 0, 1, "MAPPING"),
            (2, 1 << 31, 2, 1, 0, 1, "MAPPING"),
            (2, 1, 8, 1, 0, 1, "MAPPING"),
            (2, 1, 2, 0, 0, 1, "UNBOUND"),
            (2, 1, 2, 1, 1, 1, "CAPABILITY"),
            (2, 1, 2, 1, 0, 4, "SCHEMA")):
        channel = Channel(key, window, priority, active)
        binding = binding_for("sample-motion")
        binding.required_capabilities, binding.id.schema = required, schema
        frame = Frame()
        old = sentinel(frame)
        check(STATUS[peer.m1_compact_encode(binding, channel, message, frame)], expected, "compact admission")
        check(bytes(frame), old, "refused CAN TX")


def check_variants_and_correlation(peer):
    for name in WORKLOADS:
        for value in (0, 1, 0x80000000, 0xffffffff, (1 << 60) + 1, (1 << 64) - 1):
            local_value = local(name)
            if WORKLOADS[name]["kind"] == "SAMPLE":
                local_value["sequence"] = value & 0xffffffff
            else:
                local_value.update(message_id=value ^ 0xaaaaaaaaaaaaaaaa, transaction_id=value)
            reference_bytes = py_encode(local_value)
            check(encode(peer, name, local_value), reference_bytes, f"{name} identity writer")
            check(decode_workload(peer, name, reference_bytes), local_value, f"{name} identity reader")
            check(python_read(name, reference_bytes), local_value, f"{name} independent reader")

    request = as_message("rpc-request", local("rpc-request"))
    for label in ("valid", "message_id", "transaction_id", "requester_generation", "domain",
                  "source", "destination", "source_endpoint", "destination_endpoint",
                  "source_generation", "target_generation", "kind"):
        response = as_message("rpc-response", local("rpc-response"))
        if label != "valid":
            owner = response if label in ("message_id", "requester_generation", "transaction_id") else response.id
            setattr(owner, label, getattr(owner, label) ^ 1)
        check(peer.m1_matches(request, response), int(label in ("valid", "message_id")), f"RPC {label}")


def verify(directory):
    peer = build_codec(directory)
    m0_vectors(peer)
    rows = check_workloads(peer)
    check_known_writers(peer, rows)
    check_boundaries(peer)
    check_compact_admission(peer)
    check_variants_and_correlation(peer)
    return rows


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--json", action="store_true", help="emit C-produced raw PDUs, hops and sizes")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as scratch:
        evidence = verify(scratch)
    if args.json:
        print(json.dumps(evidence, indent=2))
    else:
        count = sum(len(FIXTURES[family]) for family in ("canonical", "compact", "hop"))
        print(f"{count} M0 vectors and {len(evidence)} bidirectional C/Python workloads passed, "
              "including Compact/Local equivalence, hop forwarding, RPC correlation and boundary checks.")
