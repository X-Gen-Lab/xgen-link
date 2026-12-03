"""Check the M0 encoding candidates against literal, language-neutral vectors."""

import argparse
import json
from pathlib import Path
import struct


class Rejected(Exception):
    """The candidate rejected this input before exposing a message."""


def crc32c(data):
    checksum = 0xffffffff
    for byte in data:
        checksum ^= byte
        for _ in range(8):
            checksum = (checksum >> 1) ^ (0x82f63b78 if checksum & 1 else 0)
    return checksum ^ 0xffffffff


def checked_record(raw):
    if len(raw) < 4:
        raise Rejected("LENGTH")
    body, checksum = raw[:-4], raw[-4:]
    if crc32c(body) != int.from_bytes(checksum, "little"):
        raise Rejected("CRC")
    return body


def extensions(data, transit):
    known_lengths = {1: 20, 2: 24, 3: 16, 4: 1}
    fields = {}
    previous = 0
    offset = 0
    while offset < len(data):
        if len(data) - offset < 2:
            raise Rejected("TLV")
        tag, size = data[offset:offset + 2]
        number = tag & 0x7f
        offset += 2
        if number <= previous or size > len(data) - offset:
            raise Rejected("TLV")
        if number in known_lengths:
            if not tag & 0x80 or size != known_lengths[number]:
                raise Rejected("TLV")
            fields[number] = data[offset:offset + size]
        elif tag & 0x80 and not transit:
            raise Rejected("UNSUPPORTED")
        offset += size
        previous = number
    return fields


def canonical(raw, case, peers, fixtures, transit=False):
    if len(raw) > case.get("max_pdu", 128):
        raise Rejected("CAPACITY")
    if len(raw) < 20:
        raise Rejected("LENGTH")
    vt, flags, traffic, head, n, src, dst, sep, dep, domain = struct.unpack_from(
        "<BBBBHHHHHH", raw)
    if head < 16 or head > len(raw) - 4 or n != len(raw) - 4 - head:
        raise Rejected("LENGTH")
    checked_record(raw)
    kinds = {1: "SAMPLE", 3: "REQUEST", 4: "RESPONSE"}
    if vt >> 4 != 0xa or (vt & 0xf) not in kinds or flags or traffic > 3:
        raise Rejected("UNSUPPORTED")
    if not all((src, dst, sep, dep, domain)):
        raise Rejected("FIELDS")
    fields = extensions(raw[16:head], transit)
    if transit:
        return
    kind = kinds[vt & 0xf]
    required = {"SAMPLE": {1}, "REQUEST": {2, 3}, "RESPONSE": {2, 3, 4}}
    if fields.keys() != required[kind]:
        raise Rejected("FIELDS")
    message = {"kind": kind, "source": [domain, src, sep],
               "destination": [domain, dst, dep], "traffic_class": traffic,
               "payload": raw[head:-4].hex(" ")}
    if kind == "SAMPLE":
        source_gen, target_gen, message["sequence"] = struct.unpack("<QQI", fields[1])
        binding = fixtures["binding"]
        if any(message[field] != binding[field] for field in ("source", "destination", "traffic_class")):
            raise Rejected("MAPPING")
        if n != 4:
            raise Rejected("SCHEMA")
        message["flow_id"] = binding["flow_id"]
        message["schema"] = binding["schema"]
    else:
        rpc = fixtures["rpc_binding"]
        source, target = (rpc["client"], rpc["service"]) if kind == "REQUEST" else (rpc["service"], rpc["client"])
        if message["source"] != source or message["destination"] != target or traffic != rpc["traffic_class"]:
            raise Rejected("MAPPING")
        length = rpc["request_bytes"] if kind == "REQUEST" else rpc["response_bytes"]
        if n != length:
            raise Rejected("SCHEMA")
        source_gen, message["message_id"], target_gen = struct.unpack("<QQQ", fields[2])
        requester_gen, message["transaction_id"] = struct.unpack("<QQ", fields[3])
        if requester_gen != (source_gen if kind == "REQUEST" else target_gen):
            raise Rejected("FIELDS")
        message["requester_generation"] = requester_gen
        if kind == "RESPONSE":
            message["outcome"] = fields[4][0]
            if message["outcome"] != 0:
                raise Rejected("UNSUPPORTED")
    if not source_gen or not target_gen:
        raise Rejected("FIELDS")
    if source_gen != peers.get((domain, src)) or target_gen != case.get(
            "target_generation", peers.get((domain, dst))):
        raise Rejected("GENERATION")
    if case.get("requires"):
        raise Rejected("CAPABILITY")
    return {**message, "source_generation": source_gen, "target_generation": target_gen}


def compact(case, binding):
    data = bytes.fromhex(case["data"])
    identifier = int(case["id"], 16)
    if case["frame"] != "extended-data" or not 0 <= identifier < 1 << 29 or len(data) != 8:
        raise Rejected("FORMAT")
    if identifier != (binding["priority"] << 26 | binding["can_key"]):
        raise Rejected("MAPPING")
    if not case.get("binding_active", True):
        raise Rejected("UNBOUND")
    if case.get("requires"):
        raise Rejected("CAPABILITY")
    sequence = int.from_bytes(data[:4], "little")
    previous = case.get("previous")
    if previous is not None:
        advance = (sequence - previous) % (1 << 32)
        if advance == 0:
            raise Rejected("DUPLICATE")
        if advance == 1 << 31:
            raise Rejected("AMBIGUOUS")
        if advance > 1 << 31:
            raise Rejected("STALE")
        if advance > binding["sequence_gap_max"]:
            raise Rejected("GAP")
    return {"kind": "SAMPLE", "source": binding["source"],
            "destination": binding["destination"], "source_generation": binding["source_generation"],
            "target_generation": binding["target_generation"], "traffic_class": binding["traffic_class"],
            "flow_id": binding["flow_id"], "schema": binding["schema"],
            "sequence": sequence, "payload": data[4:].hex(" ")}


def hop(case, peers, fixtures):
    raw = bytes.fromhex(case["ingress"])
    if not 25 <= len(raw) <= 133:
        raise Rejected("LENGTH")
    body = checked_record(raw)
    remaining, pdu = body[0], body[1:]
    if case.get("local", False):
        canonical(pdu, case, peers, fixtures)
        return "LOCAL"
    canonical(pdu, case, peers, fixtures, transit=True)
    if remaining == 0:
        raise Rejected("HOPS")
    forwarded = bytes([remaining - 1]) + pdu
    forwarded += crc32c(forwarded).to_bytes(4, "little")
    if forwarded != bytes.fromhex(case["egress"]):
        raise ValueError(f"{case['case']}: wrong forwarded envelope")
    return "FORWARD"


def verify(path):
    fixtures = json.loads(path.read_text(encoding="utf-8"))
    if crc32c(b"123456789") != 0xe3069283:
        raise ValueError("CRC32C check value")
    binding = fixtures["binding"]
    peers = {(domain, node): gen for domain, node, gen in fixtures["active_generations"]}
    readers = {"canonical": lambda c: canonical(bytes.fromhex(c["pdu"]), c, peers, fixtures),
               "compact": lambda c: compact(c, binding), "hop": lambda c: hop(c, peers, fixtures)}
    results = {}
    for family, read in readers.items():
        for case in fixtures[family]:
            key = family, case["case"]
            if key in results:
                raise ValueError(f"Duplicate vector {key}")
            try:
                result = read(case)
            except Rejected as failure:
                result = str(failure)
            expected = fixtures["logical"].get(case["expect"], case["expect"])
            if result != expected:
                raise ValueError(f"{key}: expected {expected!r}, got {result!r}")
            results[key] = result
    equivalent = fixtures["equivalence"]
    local = fixtures["logical"][equivalent["local"]]
    for family in ("compact", "canonical"):
        if results[family, equivalent[family]] != local:
            raise ValueError(f"{family} differs from the local semantic record")
    pair = fixtures["rpc_pair"]
    request = results["canonical", pair["request"]]
    response = results["canonical", pair["response"]]
    for forward, reverse in (("source", "destination"), ("destination", "source"),
                             ("source_generation", "target_generation"), ("target_generation", "source_generation"),
                             ("transaction_id", "transaction_id"), ("requester_generation", "requester_generation")):
        if request[forward] != response[reverse]:
            raise ValueError(f"RPC pair disagrees on {forward}")
    print(f"{len(results)} encoding and hop vectors passed, plus representation equivalence and RPC correlation")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("vectors", nargs="?", type=Path, default=Path(__file__).with_name("encoding.json"))
    verify(parser.parse_args().vectors)
