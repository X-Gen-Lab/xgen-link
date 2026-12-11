#!/usr/bin/env python3
"""Verify distributed Fabric captures and export a Studio trace view."""

import argparse
from collections import defaultdict, deque
from hashlib import sha256
import json
from pathlib import Path, PurePosixPath
import re
import struct
import sys

from xlink_trace import (RECORD, STAGES, array, event_view, name, number,
                         require, unique_object, validate_manifest, write_output)

HEADER = struct.Struct("<4sBBH32s32sQQQIHHHBBQQQHHHH")
ANNOTATION = struct.Struct("<QIIQQQ")
ITEM_SIZE = RECORD.size + ANNOTATION.size
PRODUCER_ROLE = {"driver": 1, "runtime": 2, "application": 3}
EXTRA_STAGES = ("submitted", "driver_completed", "resource_peak", "faulted")
STAGE_VIEW = STAGES + EXTRA_STAGES
DRIVER = {"observed", "submitted", "driver_completed"}
RUNTIME = {"admitted", "received"}
APPLICATION = {"adopted", "completed"}
MAX_TIME = 2**64 - 1


def fields(value, required, optional, where):
    require(isinstance(value, dict) and required <= value.keys() <= required | optional,
            f"{where} has missing or unknown fields")


def json_object(data):
    obj = json.loads(data, object_pairs_hook=unique_object)
    require(isinstance(obj, dict), "expected a JSON object")
    return obj


def digest(value, label):
    require(isinstance(value, str) and re.fullmatch("[0-9a-f]{64}", value) and
            int(value, 16), f"invalid {label} digest")
    return value


def integer(value, lo, hi, label):
    require(type(value) is int and lo <= value <= hi, f"invalid {label}")
    return value


def resolve_capture(base, value):
    relative = PurePosixPath(name(value, "capture path"))
    require(not relative.is_absolute() and ".." not in relative.parts and
            relative.suffix == ".xlfx", "capture path must name a relative .xlfx file")
    path = (base / relative).resolve()
    require(path.is_relative_to(base), "capture path leaves the acquisition directory")
    return path


def artifact(manifest_path, relative, expected, sources):
    path = (manifest_path.parent / relative).resolve()
    sources.add(path)
    with path.open("rb") as stream:
        data = stream.read()
    require(sha256(data).hexdigest() == digest(expected, relative),
            f"{relative} digest differs from the manifest")
    return data


def deployment(manifest_path, sources):
    raw = manifest_path.read_bytes()
    manifest = json_object(raw)
    require(type(manifest.get("format")) is int and manifest["format"] == 3,
            "Fabric trace requires manifest format 3")
    number(manifest.get("revision"), 64, "deployment revision")
    ir_digest = manifest.get("system_ir_sha256")
    ir = json_object(artifact(manifest_path, "system-ir.json", ir_digest, sources))
    identity = {"name": manifest.get("name"), "revision": manifest["revision"]}
    require(ir.get("format") == 3 and all(ir.get(key) == value for key, value in identity.items()),
            "System IR belongs to a different deployment")
    artifacts = manifest.get("artifacts")
    require(isinstance(artifacts, dict), "manifest lacks its artifact digest table")
    topology = json_object(artifact(manifest_path, "reports/topology.json",
                                    artifacts.get("reports/topology.json"), sources))
    require(topology.get("format") == 3 and topology.get("system_ir_sha256") == ir_digest and
            all(topology.get(key) == value for key, value in identity.items()),
            "topology belongs to a different deployment or IR")

    # The production compiler retains its checked SDK 4 wire declarations.
    # Use the existing trace validator for that projection.
    _, nodes, links, flows = validate_manifest(json.dumps({**manifest, "format": 2}))
    by_name = {row[0]: row for row in flows.values()}
    require(len(by_name) == len(flows), "duplicate manifest flow name")
    names = {row[0] for row in links.values()}
    scenarios = topology.get("scenarios")
    require(isinstance(scenarios, dict) and "primary" in scenarios,
            "topology lacks the primary path scenario")
    for scenario in scenarios.values():
        require(isinstance(scenario, dict) and isinstance(scenario.get("paths"), dict),
                "invalid topology scenario")
        for flow, path in scenario["paths"].items():
            require(flow in by_name and isinstance(path, list), "unknown topology flow or path")
            for hop in path:
                require(isinstance(hop, dict) and isinstance(hop.get("link"), str) and
                        hop["link"] in names, "topology cites an unknown link")
                by_name[flow][4].add(hop["link"])

    feedback = {}
    for row in array(manifest, "flows"):
        if "feedback" in row:
            backward = name(row["feedback"], "feedback flow")
            origin = by_name[row["name"]]
            target = by_name.get(backward)
            kinds = {"request": "response", "event": "ack", "stream": "stream_feedback"}
            require(target and target[1] == kinds.get(origin[1]) and
                    origin[2:4] == (target[3], target[2]), "inconsistent feedback flow")
            feedback[row["name"]] = (backward, target[1])
    return manifest, sha256(raw).hexdigest(), nodes, links, flows, feedback


def mapping(value):
    if value is None:
        return None
    fields(value, {"reference", "from_local_us", "until_local_us", "offset_min_us", "offset_max_us"},
           set(), "clock mapping")
    name(value["reference"], "clock reference")
    start = integer(value["from_local_us"], 0, MAX_TIME, "clock mapping start")
    integer(value["until_local_us"], start + 1, MAX_TIME, "clock mapping end")
    low = integer(value["offset_min_us"], -(2**63), 2**63 - 1, "lower clock offset")
    integer(value["offset_max_us"], low, 2**63 - 1, "upper clock offset")
    return value


def mapped(timestamp, clock):
    if clock is None or not clock["from_local_us"] <= timestamp < clock["until_local_us"]:
        return None
    lo = timestamp + clock["offset_min_us"]
    hi = timestamp + clock["offset_max_us"]
    require(0 <= lo <= hi <= MAX_TIME, "clock interval exceeds the reference domain")
    return {"reference": clock["reference"], "earliest_us": lo, "latest_us": hi}


def producer(row):
    fields(row, {"id", "boot_incarnation", "domain_generation", "origin", "clock_domain",
                 "role", "firmware_sha256", "captures"}, {"clock_mapping"}, "producer")
    key = (number(row["id"], 32, "producer ID"),
           number(row["boot_incarnation"], 64, "device boot incarnation"),
           number(row["domain_generation"], 64, "execution domain generation"))
    origin = row["origin"]
    require(isinstance(origin, list) and len(origin) == 3, "invalid producer origin")
    origin = (number(origin[0], 16, "origin domain"), number(origin[1], 16, "origin node"),
              number(origin[2], 64, "origin node generation"))
    clock_domain = number(row["clock_domain"], 16, "producer clock domain")
    role = name(row["role"], "producer role")
    require(role in PRODUCER_ROLE, "unknown producer role")
    firmware = digest(row["firmware_sha256"], "firmware")
    clock = mapping(row.get("clock_mapping"))
    info = {"id": key, "origin": origin, "clock_domain": clock_domain, "role": role,
            "firmware_sha256": firmware, "clock_mapping": clock}
    return info, array(row, "captures")


def decode_event(data, offset, info, nodes, links, flows):
    trace = RECORD.unpack_from(data, offset)
    sequence, pred_id, reserved, pred_boot, pred_gen, pred_sequence = ANNOTATION.unpack_from(
        data, offset + RECORD.size)
    pred = (pred_id, pred_boot, pred_gen, pred_sequence)
    identity = (*info["id"], sequence)
    require(not reserved and sequence > 0 and (all(pred) or not any(pred)),
            "invalid event or predecessor identity")
    require(pred[:3] != identity[:3] or pred[3] < sequence, "forward in-stream predecessor")
    stage = trace[-2]
    require(0 < stage < len(STAGE_VIEW), "invalid Fabric evidence stage")
    label = STAGE_VIEW[stage]
    legacy_stage = min(stage, len(STAGES) - 1)
    if label in {"submitted", "driver_completed"}:
        legacy_stage = 2  # Work at the driver must carry complete Flow identity.
        require(trace[-3], "driver work stage lacks a link binding")
    row = event_view((*trace[:-2], legacy_stage, trace[-1]), info["origin"], nodes, links, flows)
    role = info["role"]
    if label in DRIVER:
        require(role == "driver", "driver stage reported by a different owner")
    if label in RUNTIME:
        require(role == "runtime", "runtime stage reported by a different owner")
    if label in APPLICATION:
        target = row["target"]
        require(role == "application" and info["origin"] == (*target[:2], target[3]),
                "application evidence must come from the target activation")
    if label == "faulted":
        require(row["detail"], "fault evidence lacks a reason code")

    if label == "resource_peak":
        require(not (row["flow_id"] or row["kind"] or row["link_id"] or any(row["source"]) or
                     any(row["target"]) or any(pred)) and row["detail"] and
                0 <= row["serial"] <= row["correlation"] and row["correlation"],
                "invalid resource peak")
        row["resource_peak"] = {"pool": row["detail"], "peak": row["serial"],
                                "capacity": row["correlation"]}

    current = row["matches_deployment"] and row["current_observer"]
    row.update(id=identity, predecessor=pred if pred_id else None, stage=label,
               clock_interval_us=mapped(row["timestamp_us"], info["clock_mapping"]),
               recorded_final_use=label == "adopted" and current,
               recorded_business_completion=label == "completed" and current)
    return row


def decode_chunk(data, info, expected, nodes, links, flows):
    require(len(data) >= HEADER.size, "truncated Fabric trace header")
    (magic, version, hsize, item_size, manifest_hash, firmware, boot, generation, node_gen,
     producer_id, domain, node, clock_domain, role, reserved, captured, dropped, attempted,
     high_water, pending, count, capacity) = HEADER.unpack_from(data)
    require((magic, version, hsize, item_size, reserved) ==
            (b"XLFX", 1, HEADER.size, ITEM_SIZE, 0), "unsupported Fabric trace geometry")
    require(manifest_hash.hex() == expected, "Fabric trace belongs to a different manifest")
    require((producer_id, boot, generation) == info["id"] and
            (domain, node, node_gen) == info["origin"] and clock_domain == info["clock_domain"] and
            role == PRODUCER_ROLE[info["role"]] and firmware.hex() == info["firmware_sha256"],
            "capture producer identity, authority or firmware differs from its acquisition")
    require(capacity and count <= pending <= high_water <= min(capacity, captured) and
            captured + dropped == attempted, "inconsistent Fabric capture counters")
    require(len(data) == HEADER.size + count * ITEM_SIZE, "Fabric record count and file length disagree")
    rows = [decode_event(data, offset, info, nodes, links, flows)
            for offset in range(HEADER.size, len(data), ITEM_SIZE)]
    require(all(row["id"][-1] <= attempted for row in rows), "sequence exceeds the capture horizon")
    counters = {"captured": captured, "dropped": dropped, "attempted": attempted,
                "high_water": high_water, "pending_at_last_export": pending, "capacity": capacity}
    return rows, counters


def load_producer(info, captures, expected, base, sources, nodes, links, flows):
    merged, counters = [], None
    for capture in captures:
        fields(capture, {"path", "sha256"}, set(), "capture")
        path = resolve_capture(base, capture["path"])
        require(path not in sources, "duplicate capture file")
        sources.add(path)
        with path.open("rb") as stream:
            data = stream.read(HEADER.size + 65535 * ITEM_SIZE + 1)
        require(sha256(data).hexdigest() == digest(capture["sha256"], "capture"),
                "capture digest differs from its acquisition")
        rows, snapshot = decode_chunk(data, info, expected, nodes, links, flows)
        if counters is not None:
            require(snapshot["capacity"] == counters["capacity"] and
                    all(snapshot[field] >= counters[field] for field in
                        ("captured", "dropped", "attempted", "high_water")),
                    "capture counters regressed or ring geometry changed")
        counters = snapshot
        for row in rows:
            if merged:
                require(row["id"][-1] > merged[-1]["id"][-1],
                        "duplicate or reordered producer sequence")
                require(row["timestamp_us"] >= merged[-1]["timestamp_us"], "producer clock regresses")
            merged.append(row)
        require(len(merged) <= snapshot["captured"], "more received records than capture reported")
    if counters is not None:
        counters.update(exported_records=len(merged),
                        missing_captured_records=counters["captured"] - len(merged))
    incomplete = counters is None or bool(counters["dropped"] or counters["missing_captured_records"])
    return {**info, "counters": counters, "capture_incomplete": incomplete}, merged


def same_operation(cause, effect, feedback):
    if not cause["matches_deployment"] or not effect["matches_deployment"]:
        return False
    if cause["flow_id"] == effect["flow_id"]:
        return (cause["serial"], cause["correlation"]) == (effect["serial"], effect["correlation"])
    paired = feedback.get(cause["flow"])
    if not paired or paired[0] != effect["flow"]:
        return False
    operation = cause["serial"] if paired[1] == "ack" else cause["correlation"]
    return bool(operation and operation == effect["correlation"])


def duration(cause, effect):
    if cause["id"][:3] == effect["id"][:3]:
        local = effect["timestamp_us"] - cause["timestamp_us"]
        return {"earliest_us": local, "latest_us": local, "basis": "producer_clock"}
    a, b = cause["clock_interval_us"], effect["clock_interval_us"]
    if a is None or b is None or a["reference"] != b["reference"]:
        return None
    lo = b["earliest_us"] - a["latest_us"]
    hi = b["latest_us"] - a["earliest_us"]
    require(hi >= 0, "causal edge contradicts the clock intervals")
    return {"earliest_us": max(0, lo), "latest_us": hi, "basis": a["reference"]}


def verify_graph(streams, feedback):
    rows = {row["id"]: row for values in streams.values() for row in values}
    indegree = dict.fromkeys(rows, 0)
    successors = defaultdict(set)

    def connect(cause, effect):
        if effect not in successors[cause]:
            successors[cause].add(effect)
            indegree[effect] += 1

    for timeline in streams.values():
        for first, second in zip(timeline, timeline[1:]):
            connect(first["id"], second["id"])

    for row in rows.values():
        ref = row["predecessor"]
        status, interval = "unspecified", None
        if ref and ref not in rows:
            status = "missing_capture" if ref[:3] in streams else "missing_producer"
        if ref in rows:
            cause = rows[ref]
            require(same_operation(cause, row, feedback), "causal edge links different operations")
            connect(ref, row["id"])
            status, interval = "recorded", duration(cause, row)
        row.update(predecessor_status=status, predecessor_latency_us=interval)

    frontier = deque(key for key, degree in indegree.items() if degree == 0)
    visited = 0
    while frontier:
        node = frontier.popleft()
        visited += 1
        for successor in successors[node]:
            indegree[successor] -= 1
            if indegree[successor] == 0:
                frontier.append(successor)
    require(visited == len(rows), "causal dependency cycle")
    return [rows[key] for key in sorted(rows)]


def inspect_bundle(manifest_path, bundle_path, sources):
    manifest, expected, nodes, links, flows, feedback = deployment(manifest_path, sources)
    bundle = json_object(bundle_path.read_bytes())
    fields(bundle, {"schema", "format", "manifest_sha256", "producers"}, set(), "acquisition")
    require(bundle["schema"] == "xlink.fabric-acquisition" and type(bundle["format"]) is int and
            bundle["format"] == 1, "unsupported Fabric acquisition format")
    require(digest(bundle["manifest_sha256"], "manifest") == expected,
            "acquisition belongs to a different manifest")
    collected, streams = [], {}
    for definition in array(bundle, "producers"):
        info, captures = producer(definition)
        key = info["id"]
        require(key not in streams, "duplicate producer activation")
        summary, streams[key] = load_producer(info, captures, expected, bundle_path.parent, sources,
                                               nodes, links, flows)
        collected.append(summary)
    require(collected, "acquisition lacks the expected producers")
    rows = verify_graph(streams, feedback)
    return {"schema": "xlink.fabric-trace-view", "format": 1, "deployment": manifest["name"],
            "revision": manifest["revision"], "manifest_sha256": expected,
            "system_ir_sha256": manifest["system_ir_sha256"],
            "capture_incomplete": (any(row["capture_incomplete"] for row in collected) or
                                   any(row["predecessor_status"].startswith("missing_") for row in rows)),
            "producers": sorted(collected, key=lambda entry: entry["id"]), "events": rows}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("manifest", type=Path, help="compiler manifest format 3")
    parser.add_argument("acquisition", type=Path, help="versioned trusted acquisition bundle")
    parser.add_argument("--output", type=Path, help="atomic JSON output (default stdout)")
    args = parser.parse_args()
    try:
        manifest, bundle = args.manifest.resolve(), args.acquisition.resolve()
        sources = {manifest, bundle}
        view = inspect_bundle(manifest, bundle, sources)
        require(args.output is None or args.output.resolve() not in sources,
                "output would overwrite acquisition or compiler evidence")
        write_output(args.output, view)
    except (OSError, ValueError, RecursionError, struct.error) as error:
        parser.exit(1, f"fabric-trace: {error}\n")


if __name__ == "__main__":
    main()
