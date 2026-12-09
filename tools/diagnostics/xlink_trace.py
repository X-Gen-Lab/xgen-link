#!/usr/bin/env python3
"""Validate SDK evidence against its manifest and produce a metadata-only Trace view."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

HEADER = struct.Struct("<4sBBH32sQHHHHQQHHI")
RECORD = struct.Struct("<6Q2I7H2B")
STAGES = ("", "observed", "admitted", "received", "adopted", "completed",
          "expired", "dropped", "state")
KINDS = {"sample": (0xa1, 0xa7), "event": (0xa2, 0xa8), "request": (0xa3,),
         "response": (0xa4,), "ack": (0xa5,), "stream": (0xa6,),
         "stream_feedback": (0xa6,)}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def unique_object(items):
    obj = {}
    for name, value in items:
        require(name not in obj, f"duplicate field {name}")
        obj[name] = value
    return obj


def array(record, field):
    value = record.get(field)
    require(isinstance(value, list), f"{field} must be an array")
    return value


def number(value, bits, label):
    require(type(value) is int and 0 < value < (1 << bits), f"invalid {label}")
    return value


def name(value, label):
    require(isinstance(value, str) and value, f"invalid {label}")
    return value


def address(value):
    require(isinstance(value, list) and len(value) == 4, "invalid manifest endpoint")
    return tuple(number(v, 16 if i < 3 else 64, "endpoint address or generation")
                 for i, v in enumerate(value))


def validate_manifest(data):
    manifest = json.loads(data, object_pairs_hook=unique_object)
    require(isinstance(manifest, dict) and type(manifest.get("format")) is int and
            manifest["format"] in (1, 2), "unsupported deployment manifest format")
    name(manifest.get("name"), "deployment name")
    nodes, links, flows = {}, {}, {}
    link_names = set()
    for node in array(manifest, "nodes"):
        require(isinstance(node, dict), "invalid manifest node")
        key = (number(node.get("domain"), 16, "node domain"),
               number(node.get("id"), 16, "node id"))
        require(key not in nodes, "duplicate manifest node")
        nodes[key] = number(node.get("generation"), 64, "node generation")
    for link in array(manifest, "links"):
        require(isinstance(link, dict), "invalid manifest link")
        key = number(link.get("id"), 16, "link id")
        label = name(link.get("name"), "link name")
        require(key not in links and label not in link_names, "duplicate manifest link")
        link_names.add(label)
        links[key] = (label, number(link.get("generation"), 64, "link generation"))
    for flow in array(manifest, "flows"):
        require(isinstance(flow, dict), "invalid manifest flow")
        key = number(flow.get("id"), 32, "flow id")
        kind = name(flow.get("kind"), "flow kind")
        require(key not in flows and kind in KINDS, "duplicate flow or unsupported flow kind")
        source, target = address(flow.get("source")), address(flow.get("target"))
        require(all(nodes.get(endpoint[:2]) == endpoint[3] for endpoint in (source, target)),
                "flow uses an undeclared node activation")
        path = array(flow, "path")
        require(all(isinstance(hop, dict) and isinstance(hop.get("link"), str) and
                    hop["link"] in link_names for hop in path), "event path cites an unknown link")
        flows[key] = (name(flow.get("name"), "flow name"), kind, source, target,
                      {hop["link"] for hop in path})
    return manifest, nodes, links, flows


def event_view(values, origin, nodes, links, flows):
    (timestamp, link_generation, serial, correlation, source_generation, target_generation,
     flow_id, detail, source_domain, source_id, source_endpoint, target_domain, target_id,
     target_endpoint, link_id, stage, kind) = values
    source = (source_domain, source_id, source_endpoint, source_generation)
    target = (target_domain, target_id, target_endpoint, target_generation)
    require(0 < stage < len(STAGES) and bool(link_id) == bool(link_generation) and
            (all(source) or not any(source)) and (all(target) or not any(target)),
            "invalid trace event identity or stage")
    require(stage == 1 or stage >= 7 or (flow_id and kind and all(source) and all(target)),
            "trace work stage lacks complete evidence metadata")
    flow = flows.get(flow_id)
    link = links.get(link_id)
    known_path = flow is not None and (
        (link and link[0] in flow[4] and link[1] == link_generation)
        if link_id else not flow[4])
    matching = bool(known_path and source == flow[2] and target == flow[3] and kind in KINDS[flow[1]])
    current_observer = nodes.get(origin[:2]) == origin[2]
    from_target = origin == (target_domain, target_id, target_generation)
    return {"timestamp_us": timestamp, "stage": STAGES[stage], "flow_id": flow_id,
            "flow": flow[0] if flow else None, "kind": kind, "detail": detail,
            "source": source, "target": target, "link_id": link_id,
            "link_generation": link_generation, "serial": serial, "correlation": correlation,
            "matches_deployment": matching, "current_observer": current_observer,
            "recorded_final_use": stage == 4 and matching and current_observer and from_target}


def inspect_trace(manifest_path, trace_path):
    data = manifest_path.read_bytes()
    manifest, nodes, links, flows = validate_manifest(data)
    expected = hashlib.sha256(data).digest()
    with trace_path.open("rb") as stream:
        header = stream.read(HEADER.size)
        require(len(header) == HEADER.size, "truncated trace header")
        (magic, version, header_size, item_size, digest, generation, domain, node, clock,
         reserved, captured, dropped, high_water, pending, count) = HEADER.unpack(header)
        require((magic, version, header_size, item_size, reserved) ==
                (b"XLTR", 1, HEADER.size, RECORD.size, 0), "unsupported trace format or geometry")
        require(digest == expected, "trace belongs to different manifest bytes")
        require(generation and domain and node and clock and count <= pending <= high_water <= captured,
                "inconsistent observer or capture counters")
        require(os.fstat(stream.fileno()).st_size == HEADER.size + count * RECORD.size,
                "trace event count and file length disagree")
        events = []
        origin = (domain, node, generation)
        for _ in range(count):
            item = event_view(RECORD.unpack(stream.read(RECORD.size)), origin, nodes, links, flows)
            require(not events or events[-1]["timestamp_us"] <= item["timestamp_us"],
                    "producer clock regresses")
            events.append(item)
    return manifest, {"format": 1, "schema": "xlink.trace-view", "deployment": manifest["name"],
                      "manifest_format": manifest["format"], "manifest_sha256": expected.hex(),
                      "observer": {"id": origin, "clock_domain": clock},
                      "metrics": {"captured": captured, "dropped": dropped,
                                  "high_water": high_water, "pending_at_export": pending},
                      "events": events}


def studio_project(studio, manifest, folder):
    config = manifest.get("studio")
    require(isinstance(config, dict) and config.get("path") == "studio.json",
            "deployment has no generated Studio CAN project")
    project = folder / "studio.json"
    if manifest["format"] >= 2:
        require(hashlib.sha256(project.read_bytes()).hexdigest() == config.get("sha256"),
                "Studio CAN project digest differs from the deployment")
    result = subprocess.run([str(studio.resolve()), "validate", "--project", str(project)],
                            text=True, capture_output=True, timeout=15, check=True)
    value = json.loads(result.stdout, object_pairs_hook=unique_object)
    require(isinstance(value, dict) and value.get("revision") == manifest["name"],
            "Studio project revision differs from the deployment")
    return value


def write_output(path, view):
    if path is None:
        json.dump(view, sys.stdout, ensure_ascii=False, indent=2)
        sys.stdout.write("\n")
        return
    fd, pending = tempfile.mkstemp(dir=path.parent, prefix=f".{path.name}.")
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as stream:
            json.dump(view, stream, ensure_ascii=False, indent=2)
            stream.write("\n")
        os.replace(pending, path)
    finally:
        Path(pending).unlink(missing_ok=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("trace", type=Path)
    parser.add_argument("--output", type=Path, help="atomic JSON output, default stdout")
    parser.add_argument("--studio-cli", type=Path, help="also validate the generated CAN view with this Studio CLI")
    args = parser.parse_args()
    try:
        evidence = {args.manifest.resolve(), args.trace.resolve()}
        if args.studio_cli:
            evidence.add((args.manifest.parent / "studio.json").resolve())
        if args.output:
            require(args.output.resolve() not in evidence, "output would overwrite evidence or project")
        manifest, view = inspect_trace(args.manifest, args.trace)
        if args.studio_cli:
            view["studio_project"] = studio_project(args.studio_cli, manifest, args.manifest.parent)
        write_output(args.output, view)
    except (ValueError, OSError, struct.error, subprocess.SubprocessError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
