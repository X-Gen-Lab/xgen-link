"""Compare two same-domain Canonical prefixes on the M1 workload."""

import json
from pathlib import Path
import struct


HERE = Path(__file__).resolve().parent
M0 = HERE.parents[2] / "docs/specification/vectors/encoding.json"
MAX_PDU = 320
KIND = {"SAMPLE": 1, "REQUEST": 3, "RESPONSE": 4}
PREFIX = struct.Struct("<BB5H")
EXTENTS = {1: 20, 2: 24, 3: 16, 4: 1}
REQUIRED = {"SAMPLE": {1}, "REQUEST": {2, 3}, "RESPONSE": {2, 3, 4}}


class Rejected(ValueError):
    """The record or its active binding cannot support this delivery."""


def check(actual, expected, context):
    if actual != expected:
        raise ValueError(f"{context}: expected {expected!r}, observed {actual!r}")


def crc_octet(value):
    for _ in range(8):
        value = (value >> 1) ^ (0x82F63B78 if value & 1 else 0)
    return value


CRC_TABLE = tuple(crc_octet(value) for value in range(256))


def crc32c(data):
    value = 0xFFFFFFFF
    for octet in data:
        value = CRC_TABLE[(value ^ octet) & 255] ^ (value >> 8)
    return value ^ 0xFFFFFFFF


def guarded(body):
    return body + crc32c(body).to_bytes(4, "little")


def workloads():
    logical = json.loads(M0.read_text(encoding="utf-8"))["logical"]
    messages = {
        "sample4": logical["motion"], "request2": logical["query"], "response2": logical["reply"],
    }
    for length, source_ep, flow, schema in (
        (0, 0x42, 70002, "empty-v1"), (8, 0x44, 70003, "octets8-v1"),
        (256, 0x46, 70004, "octets256-v1"),
    ):
        messages[f"sample{length}"] = {
            **logical["motion"], "source": [1, 257, source_ep], "destination": [1, 258, source_ep + 1],
            "schema": schema, "flow_id": flow, "payload": bytes(range(length)).hex(" "),
        }
    return messages


def encode_short(message):
    """Encode a valid, bound application descriptor using the B prefix."""
    kind = message["kind"]
    sgen, dgen = message["source_generation"], message["target_generation"]
    if kind == "SAMPLE":
        fields = [(1, struct.pack("<QQI", sgen, dgen, message["sequence"]))]
    else:
        fields = [
            (2, struct.pack("<3Q", sgen, message["message_id"], dgen)),
            (3, struct.pack("<2Q", message["requester_generation"], message["transaction_id"])),
        ]
        if kind == "RESPONSE":
            fields.append((4, bytes((message["outcome"],))))
    extensions = b"".join(bytes((0x80 | tag, len(value))) + value for tag, value in fields)
    domain, source, source_ep = message["source"]
    destination_domain, destination, destination_ep = message["destination"]
    if domain != destination_domain:
        raise Rejected("domain")
    header = PREFIX.pack(0xC0 | (KIND[kind] << 2) | message["traffic_class"],
                         PREFIX.size + len(extensions), source, destination,
                         source_ep, destination_ep, domain)
    return guarded(header + extensions + bytes.fromhex(message["payload"]))


def split_short(pdu, transit=False):
    if not PREFIX.size + 4 <= len(pdu) <= MAX_PDU:
        raise Rejected("capacity")
    packed, head, src, dst, sep, dep, domain = PREFIX.unpack_from(pdu)
    if not PREFIX.size <= head <= len(pdu) - 4:
        raise Rejected("length")
    if crc32c(pdu[:-4]) != int.from_bytes(pdu[-4:], "little"):
        raise Rejected("crc")
    code = (packed >> 2) & 7
    if packed >> 5 != 6 or code not in KIND.values():
        raise Rejected("kind")
    if not all((src, dst, sep, dep, domain)):
        raise Rejected("address")
    previous = 0
    offset = PREFIX.size
    fields = {}
    while offset < head:
        if offset + 2 > head:
            raise Rejected("tlv")
        tag, size = pdu[offset:offset + 2]
        number = tag & 0x7F
        offset += 2
        if number <= previous or size > head - offset:
            raise Rejected("tlv")
        if number in EXTENTS:
            if tag < 0x80 or size != EXTENTS[number]:
                raise Rejected("tlv")
            fields[number] = pdu[offset:offset + size]
        elif tag >= 0x80 and not transit:
            raise Rejected("critical")
        offset += size
        previous = number
    kind = next(name for name, number in KIND.items() if number == code)
    return kind, (packed & 3), [domain, src, sep], [domain, dst, dep], fields, pdu[head:-4]


def decode_short(pdu, bindings):
    kind, traffic, source, target, fields, payload = split_short(pdu)
    if fields.keys() != REQUIRED[kind]:
        raise Rejected("fields")
    matches = [entry for entry in bindings if entry["kind"] == kind and
               (entry["source"], entry["destination"]) == (source, target)]
    if len(matches) != 1 or matches[0]["traffic_class"] != traffic:
        raise Rejected("mapping")
    binding = matches[0]
    if len(payload) != len(bytes.fromhex(binding["payload"])):
        raise Rejected("schema")
    msg = {"kind": kind, "traffic_class": traffic, "source": source,
           "destination": target, "payload": payload.hex(" ")}
    if kind == "SAMPLE":
        sgen, dgen, msg["sequence"] = struct.unpack("<QQI", fields[1])
        msg.update(flow_id=binding["flow_id"], schema=binding["schema"])
    else:
        sgen, msg["message_id"], dgen = struct.unpack("<3Q", fields[2])
        requester, msg["transaction_id"] = struct.unpack("<2Q", fields[3])
        if requester != (sgen if kind == "REQUEST" else dgen):
            raise Rejected("transaction")
        msg["requester_generation"] = requester
        if kind == "RESPONSE":
            msg["outcome"] = fields[4][0]
            if msg["outcome"] != 0:
                raise Rejected("outcome")
    if not sgen or not dgen or (sgen, dgen) != (binding["source_generation"], binding["target_generation"]):
        raise Rejected("generation")
    msg.update(source_generation=sgen, target_generation=dgen)
    return msg


def cost(pdu):
    envelope = guarded(bytes([1]) + pdu)
    classic = [4 + len(envelope[i:i + 4]) for i in range(0, len(envelope), 4)]
    fd = [4 + len(envelope[i:i + 60]) for i in range(0, len(envelope), 60)]
    dlc = (*range(9), 12, 16, 20, 24, 32, 48, 64)
    return [len(pdu), len(envelope), len(classic), sum(classic), len(fd),
            sum(next(cap for cap in dlc if cap >= used) for used in fd)]


def prefix_verdict(prefix, layout, limit, outer=None):
    """Inspect a proper PDU prefix. Only reject or defer, never accept."""
    if outer is not None and outer > limit:
        return "reject"
    if len(prefix) > limit:
        return "reject"
    if layout == "A" and len(prefix) >= 6:
        head = prefix[3]
        payload = int.from_bytes(prefix[4:6], "little")
        if head < 16 or head > limit - 4 or payload > limit - 4 - head:
            return "reject"
    if layout == "B" and len(prefix) >= 2:
        if prefix[1] < PREFIX.size or prefix[1] > limit - 4:
            return "reject"
    return "defer"


def first_rejection(pdu, layout, limit, outer=None):
    return next((i for i in range(len(pdu) + 1)
                 if prefix_verdict(pdu[:i], layout, limit, outer) == "reject"), None)


def verify():
    vectors = json.loads((HERE / "vectors.json").read_text(encoding="utf-8"))["workloads"]
    messages = workloads()
    check(len(vectors), len(messages), "workload count")
    check({v["name"] for v in vectors}, set(messages), "workload coverage")
    check(crc32c(b"123456789"), 0xE3069283, "CRC32C check string")
    baseline = json.loads(M0.read_text(encoding="utf-8"))
    reference = {v["case"]: bytes.fromhex(v["pdu"]) for v in baseline["canonical"]}
    names = {"sample4": "sample", "request2": "rpc-request", "response2": "rpc-response"}
    captures = {}
    for vector in vectors:
        name = vector["name"]
        message = messages[name]
        a = bytes.fromhex(vector["a_pdu"])
        b = bytes.fromhex(vector["b_pdu"])
        captures[name] = (a, b)
        if name in names:
            check(a, reference[names[name]], f"{name} M0 literal")
        check(guarded(a[:-4]), a, f"{name} independent A CRC")
        check(encode_short(message), b, f"{name} B encode")
        check(decode_short(b, messages.values()), message, f"{name} B decode")
        check(a[6:-4], b[2:-4], f"{name} routing, extensions and payload")
        check(len(b), len(a) - 4, f"{name} base saving")
        for layout, pdu in (("A", a), ("B", b)):
            check(cost(pdu), vector[f"{layout.lower()}_cost"], f"{name} {layout} link cost")
    a_bulk, b_bulk = captures["sample256"]
    check(first_rejection(a_bulk, "A", 128), 6, "A excess declared length")
    check(first_rejection(b_bulk, "B", 128), 129, "B excess delimited length")
    for layout, pdu in (("A", a_bulk), ("B", b_bulk)):
        check(first_rejection(pdu, layout, 128, outer=len(pdu)), 0, f"{layout} bounded framing")
        check(first_rejection(pdu, layout, len(pdu)), None, f"{layout} exact capacity")
    verify_boundaries(captures, messages.values())
    return vectors


def verify_boundaries(captures, bindings):
    _, sample = captures["sample4"]
    _, request = captures["request2"]
    _, response = captures["response2"]
    # Preserve the CRC on each changed body except for the CRC-specific check.
    def replace_bytes(record, offset, change):
        body = bytearray(record[:-4])
        body[offset:offset + len(change)] = change
        return guarded(bytes(body))

    def add_extension(extension):
        head = sample[1]
        body = bytes((sample[0], head + len(extension))) + sample[2:head]
        return guarded(body + extension + sample[head:-4])

    check(decode_short(add_extension(b"\x11\x01\xbe"), bindings),
          decode_short(sample, bindings), "optional extension")
    sample_message = decode_short(sample, bindings)
    conflicting = {**sample_message, "flow_id": sample_message["flow_id"] + 1}
    try:
        decode_short(sample, [*bindings, conflicting])
    except Rejected as err:
        check(str(err), "mapping", "ambiguous manifest")
    else:
        raise ValueError("ambiguous manifest produced a sample")
    for seq in (0, 0xFFFFFFFF):
        changed = {**sample_message, "sequence": seq, "payload": "00 80 ff 7f"}
        check(decode_short(encode_short(changed), bindings), changed, "SAMPLE identity and value")
    for raw in (request, response):
        rpc = decode_short(raw, bindings)
        for mid, txid in ((0, (1 << 64) - 1), ((1 << 64) - 1, 0)):
            changed = {**rpc, "message_id": mid, "transaction_id": txid}
            check(decode_short(encode_short(changed), bindings), changed, "independent RPC IDs")
    critical = add_extension(b"\x91\x01\xbe")
    split_short(critical, transit=True)
    cases = [
        (sample[:-1], "crc"), (sample + bytes(320), "capacity"),
        (replace_bytes(sample, 0, b"\x65"), "kind"),
        (replace_bytes(sample, 1, b"\x01"), "length"),
        (replace_bytes(sample, 2, b"\0\0"), "address"),
        (replace_bytes(sample, 12, b"\x01"), "tlv"),
        (replace_bytes(sample, 13, b"\x15"), "tlv"),
        (add_extension(b"\x80\x00"), "tlv"), (add_extension(b"\x81\x00"), "tlv"),
        (critical, "critical"), (replace_bytes(request, 6, b"\x52\x00"), "mapping"),
        (replace_bytes(sample, 22, b"\0" * 8), "generation"),
        (replace_bytes(response, 40, b"\x09"), "transaction"),
        (replace_bytes(response, response[1] - 1, b"\x01"), "outcome"),
        (guarded(sample[:-5]), "schema"),
    ]
    for i, (record, expected) in enumerate(cases):
        try:
            decode_short(record, bindings)
        except Rejected as err:
            check(str(err), expected, f"negative case {i}")
        else:
            raise ValueError(f"negative case {i} was accepted")


if __name__ == "__main__":
    rows = verify()
    for row in rows:
        print(f"{row['name']:10s}  A {row['a_cost']}  B {row['b_cost']}")
    print(f"{len(rows)} Canonical layout comparisons passed, including prefix limits and endpoint rejection")
