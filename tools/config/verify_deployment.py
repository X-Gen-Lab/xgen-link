#!/usr/bin/env python3
"""Independently check a published format-3 bundle and its derived ledgers."""

import argparse
from hashlib import sha256
import json
from math import gcd
from pathlib import Path, PurePosixPath
import re
import sys

DIGEST = re.compile(r"[0-9a-f]{64}")
REPORTS = ("admission", "fault-domains", "resource", "timing", "topology", "trust")
PARTS = ("xlink_config.c", "xlink_config.h", "xlink_schema.c", "xlink_schema.h", "xlink_fabric_plan.h")
TABLES = ("boards", "devices", "runtimes", "nodes", "schemas", "links", "flows")
QUALIFICATION = ("qualification/plan.json", "qualification/evidence-requirements.json")


def check(expression, reason):
    if not expression:
        raise ValueError(reason)


def decode(data):
    def object_from_pairs(entries):
        result = dict(entries)
        check(len(result) == len(entries), "duplicate JSON member")
        return result

    def nonfinite(value):
        raise ValueError(f"unsupported number {value}")

    return json.loads(data, object_pairs_hook=object_from_pairs, parse_constant=nonfinite)


def file_digests(root):
    paths = {}
    for path in root.rglob("*"):
        check(not path.is_symlink(), f"symlink in deployment: {path}")
        if not path.is_dir():
            check(path.is_file(), f"non-regular deployment file: {path}")
            paths[path.relative_to(root).as_posix()] = sha256(path.read_bytes()).hexdigest()
    return paths


def bundle_identity(root, expected):
    lock = decode((root / "deployment.lock").read_bytes())
    check(set(lock) == {"format", "deployment", "revision", "system_ir_sha256", "files"} and
          lock["format"] == 1, "unsupported deployment lock")
    actual = file_digests(root)
    del actual["deployment.lock"]
    files = lock["files"]
    check(actual.keys() == files.keys(), "lock does not inventory exactly the published files")
    for relative, recorded in files.items():
        path = PurePosixPath(relative)
        check(not path.is_absolute() and path.as_posix() == relative and ".." not in path.parts,
              f"invalid declared path: {relative}")
        check(isinstance(recorded, str) and DIGEST.fullmatch(recorded) and actual[relative] == recorded,
              f"digest mismatch: {relative}")
    check({"system-ir.json", "manifest.schema.json", "manifest.json", "studio.json", *QUALIFICATION,
           *(f"reports/{key}.json" for key in REPORTS)} <= files.keys(), "incomplete deployment artifacts")
    ir_bytes = (root / "system-ir.json").read_bytes()
    ir = decode(ir_bytes)
    reencoded = json.dumps(ir, sort_keys=True, ensure_ascii=False, separators=(",", ":"), allow_nan=False)
    check(ir_bytes == reencoded.encode("utf-8") + b"\n", "IR is not canonical JSON")
    ir_sha = actual["system-ir.json"]
    check(ir_sha == lock["system_ir_sha256"] and (not expected or ir_sha == expected),
          "IR digest does not match its declared identity")
    check(ir.get("format") == 3 and ir.get("compiler_contract") == 1 and
          type(ir["revision"]) is int and 0 < ir["revision"] < 2**64 and
          (ir["name"], ir["revision"]) == (lock["deployment"], lock["revision"]), "invalid IR identity")
    identity = {"name": ir["name"], "revision": ir["revision"], "system_ir_sha256": ir_sha}
    manifest = decode((root / "manifest.json").read_bytes())
    check(manifest.get("source_format") == 3 and manifest["artifacts"] ==
          {k: v for k, v in actual.items() if k != "manifest.json"}, "manifest inventory mismatch")
    check(all(manifest[key] == ir[key] for key in (*TABLES, "fabric", "authority")), "manifest differs from IR")
    return identity, actual, ir, manifest


def verify_resource(summary, pools, where):
    for runtime in summary["runtimes"].values():
        used, capacity = runtime["used"], runtime["capacity"]
        check(used.keys() == capacity.keys() and
              all(0 <= used[key] <= capacity[key] for key in used), f"{where}: runtime resource capacity")
        for direction in ("rx_records", "tx_records"):
            partitions = runtime["class_records"]
            reserves = runtime["class_reserve"]
            check(partitions.keys() == reserves.keys() and
                  sum(r[direction] for r in reserves.values()) <= capacity[direction] and
                  all(0 <= row[direction] <= reserves[cls][direction] for cls, row in partitions.items()),
                  f"{where}: class reserve exceeded")
    for fraction in summary["links"].values():
        check(len(fraction) == 2 and 0 <= fraction[0] < fraction[1], f"{where}: bus capacity exhausted")
    for device in summary["devices"].values():
        for ram in device.values():
            reserved = ram["reserved_bytes"] + ram["fabric_reserved_bytes"]
            check(0 <= reserved <= ram["capacity_bytes"], f"{where}: RAM region exceeded")
    for pool in pools.values():
        amount = sum(x["amount"] for x in pool["claims"])
        control = sum(x["amount"] for x in pool["claims"] if x["purpose"] == "control")
        check(amount == pool["total"] == sum(pool["usage"].values()) and
              0 <= pool["reserve"] <= pool["capacity"] and amount <= pool["capacity"] and
              amount - control <= pool["capacity"] - pool["reserve"], f"{where}: resource pool exceeded")


def verify_schemas(manifest):
    schemas, identities = {}, set()
    for schema in manifest["schemas"]:
        identity = schema["id"], schema["version"]
        key = schema["name"]
        check(key not in schemas and identity not in identities, f"{key}: duplicate schema identity")
        schemas[key] = schema
        identities.add(identity)
        end = 0
        for field in schema["fields"]:
            match = re.fullmatch(r"([iu])(8|16|32|64)", field["type"])
            check(match and field["offset"] == end and 0 < field["count"] <= 4096,
                  f"{key}: invalid fixed-width field")
            bits = int(match[2])
            signed = match[1] == "i"
            min_raw = -2**(bits - 1) if signed else 0
            max_raw = 2**(bits - int(signed)) - 1
            factor = field["scale"]
            num, den = factor["numerator"], factor["denominator"]
            check(min_raw <= field["min"] <= field["max"] <= max_raw and
                  0 < num < 2**32 and 0 < den < 2**32 and gcd(num, den) == 1, f"{key}: invalid numeric contract")
            end += (bits // 8) * field["count"]
        check(schema["byte_order"] == "little" and 0 < end <= 4096 and
              schema["max_encoded_bytes"] == schema["size"] == end, f"{key}: invalid encoded width")
    for pair in manifest["fabric"]["schema_compatibility"]:
        first, second = (schemas[pair[x]] for x in ("producer", "consumer"))
        key = f"{first['name']} to {second['name']}"
        check(pair["compatible_bytes"] is True and first["id"] == second["id"] and
              first["version"] != second["version"] and len(first["fields"]) == len(second["fields"]),
              f"{key}: incompatible schema versions")
        for old, new in zip(first["fields"], second["fields"]):
            check({k: v for k, v in old.items() if k not in ("min", "max")} ==
                  {k: v for k, v in new.items() if k not in ("min", "max")} and
                  new["min"] <= old["min"] <= old["max"] <= new["max"], f"{key}: incompatible field contract")


def verify_scenario(key, scenario, origin, manifest, reports):
    topology = reports["topology"]["scenarios"][key]
    check(topology["paths"] == scenario["topology"]["paths"] and topology["routes"] == scenario["routes"] and
          topology["role_directory"] == scenario["role_directory"], f"{key}: topology differs from IR")
    for report in ("resource", "timing", "admission", "trust"):
        check(reports[report]["scenarios"][key] == scenario[report], f"{key}: {report} differs from IR")
    verify_resource(scenario["resource"], manifest["fabric"]["resource_pools"], key)
    links = {entry["name"]: entry["runtimes"] for entry in manifest["links"]}
    flows = {entry["name"]: entry for entry in manifest["flows"]}
    check(len(flows) == len(manifest["flows"]) and
          flows.keys() == scenario["admission"].keys() == topology["paths"].keys() == scenario["trust"].keys(),
          f"{key}: Flow inventory mismatch")
    for flow_key, flow in scenario["admission"].items():
        where = f"{key}/{flow_key}"
        base = origin["admission"][flow_key]
        timing = scenario["timing"]["flows"][flow_key]
        check(timing["source_jitter_us"] == flows[flow_key]["jitter_us"], f"{where}: source jitter differs from Flow")
        trust = scenario["trust"][flow_key]
        edges = topology["paths"][flow_key]
        check(edges == [{prop: hop[prop] for prop in ("link", "from", "to")} for hop in flow["path"]]
              and all({e["from"], e["to"]} <= set(links[e["link"]]) for e in edges)
              and all(a["to"] == b["from"] for a, b in zip(edges, edges[1:])), f"{where}: invalid route")
        check([row["name"] for row in trust["links"]] == [e["link"] for e in edges] and
              all(row["trusted"] is True for row in trust["links"]) and
              trust["requires"] == origin["trust"][flow_key]["requires"], f"{where}: trust changed")
        layout = origin["topology"]["paths"][flow_key]
        check(base["path"] == flows[flow_key]["path"] and base["bound_us"] == flows[flow_key]["bound_us"],
              f"{where}: primary Flow differs from manifest")
        check((edges != layout) == (flow_key in scenario["routes"]), f"{where}: undeclared route change")
        if edges:
            check(layout and (edges[0]["from"], edges[-1]["to"]) ==
                  (layout[0]["from"], layout[-1]["to"]), f"{where}: logical endpoint changed")
        check(all(base[field] == flow[field] for field in ("id", "kind", "deadline_us", "lifetime_us", "feedback")),
              f"{where}: scenario changed Flow contract")
        if flow["feedback"]:
            check((flow_key in scenario["routes"]) == (flow["feedback"] in scenario["routes"]),
                  f"{where}: independent feedback change")
        check(flow["bound_us"] == timing["bound_us"] == scenario["resource"]["bounds_us"][flow_key],
              f"{where}: inconsistent time bound")
        if flow["deadline_us"]:
            amounts = [timing["source_jitter_us"], timing["dispatch_us"], timing["clock_error_us"], *timing["links_us"],
                       *(work["bound_us"] for work in timing["executor"])]
            limits = [limit for limit in (flow["deadline_us"], flow["lifetime_us"]) if limit]
            check(flow["result"] == "conditional" and all(type(delta) is int and delta >= 0 for delta in amounts)
                  and 0 < sum(amounts) == flow["bound_us"] < min(limits), f"{where}: invalid deadline claim")
        else:
            check(flow["result"] == "best_effort" and flow["bound_us"] is None,
                  f"{where}: an untimed Flow claims a bound")
    faults = reports["fault-domains"]["scenarios"][key]
    check(faults == {"flows": scenario.get("common_causes", {}),
                     "shared_group_fault_domains": scenario.get("shared_group_fault_domains", []),
                     "shared_group_resources": scenario.get("shared_group_resources", [])},
          f"{key}: fault-domain report differs from IR")
    if scenario.get("independent"):
        def affected(path, field):
            return {token for row in faults["flows"].values() for token in row[path][field]}

        check(not (affected("primary", "network_fault_domains") & affected("replacement", "network_fault_domains") or
                   affected("primary", "resources") & affected("replacement", "resources")),
              f"{key}: the group including reverse paths shares a mandatory fault")


def verify(root, expected=None):
    check(root.is_dir() and not root.is_symlink(), "expected a published deployment directory")
    identity, files, ir, manifest = bundle_identity(root, expected)

    def bound(relative):
        doc = decode((root / relative).read_bytes())
        check(doc.get("format") == 3 and all(doc[k] == v for k, v in identity.items()),
              f"provenance mismatch: {relative}")
        return doc

    bound("manifest.json")
    verify_schemas(manifest)
    reports = {key: bound(f"reports/{key}.json") for key in REPORTS}
    studio = bound("studio.json")
    check(studio["manifest"] == "manifest.json" and manifest["studio"]["path"] == "studio.json" and
          studio["reports"] == {f"reports/{key}.json": files[f"reports/{key}.json"] for key in REPORTS} and
          files[manifest["studio"]["path"]] == manifest["studio"]["sha256"], "Studio index mismatch")
    plan, requirements = (bound(path) for path in QUALIFICATION)
    check(plan["soak"]["required_seconds"] == requirements["gates"]["soak"]["required_seconds"] == 259200,
          "invalid duration qualification gate")
    check(sorted(manifest["roles"]) == sorted(row["name"] for row in ir["runtimes"]), "role inventory mismatch")
    origin = ir["scenarios"]["primary"]
    scenario_keys = ir["scenarios"].keys()
    check(scenario_keys == manifest["scenarios"].keys() == plan["scenarios"].keys() and
          all(reports[r]["scenarios"].keys() == scenario_keys for r in REPORTS), "scenario inventory mismatch")
    check(origin["qualification"] == plan["hil"], "HIL inventory mismatch")
    for key, row in ir["scenarios"].items():
        check(re.fullmatch(r"[A-Za-z][A-Za-z0-9_]{0,47}", key), f"invalid scenario name: {key}")
        prefix = "" if key == "primary" else f"roles/{key}/"
        role_dir = prefix.rstrip("/") or "."
        spec = manifest["scenarios"][key]
        check(all(row[field] == value for field, value in spec.items()), f"{key}: scenario differs from IR")
        check(spec["role_directory"] == row["role_directory"] == plan["scenarios"][key]["role_directory"]
              == role_dir and spec["routes"] == row["routes"] == plan["scenarios"][key]["routes"],
              f"{key}: role directory or chosen routes inconsistent")
        check(all(prefix + part in files for part in PARTS), f"{key}: missing role artifacts")
        header = (root / (prefix + "xlink_fabric_plan.h")).read_text(encoding="utf-8")
        check(f'#define XLINK_FABRIC_SYSTEM_IR_SHA256 "{identity["system_ir_sha256"]}"' in header and
              f'#define XLINK_FABRIC_SCENARIO "{key}"' in header, f"{key}: stale compiled role identity")
        if prefix + "abi_report.json" in files:
            abi = decode((root / (prefix + "abi_report.json")).read_bytes())
            check(abi["evidence"] == "compiled_abi_assertions" and abi["scenario"] == key and
                  all(abi[k] == v for k, v in identity.items()), f"{key}: ABI evidence mismatch")
            if "flash" in abi:
                pools = {pool["owner"]: pool["capacity"] for pool in manifest["fabric"]["resource_pools"].values()
                         if pool["kind"] == "flash"}
                layouts = {}
                for runtime in manifest["runtimes"]:
                    device = runtime["device"]
                    capacity = manifest["boards"][manifest["devices"][device]["board"]]["flash_bytes"]
                    layouts[runtime["name"]] = {"capacity_bytes": min(capacity, pools.get(device, capacity)),
                                                "linked_image": "pending"}
                check(abi["flash"].keys() == abi["objects_sha256"].keys() and
                      all(layouts[role] == values for role, values in abi["flash"].items()),
                      f"{key}: impossible ABI Flash layout evidence")
        verify_scenario(key, row, origin, manifest, reports)
    return {"result": "verified", **identity, "files": len(files), "scenarios": len(scenario_keys)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--expected-ir-sha256", metavar="SHA256")
    args = parser.parse_args()
    try:
        print(json.dumps(verify(args.directory, args.expected_ir_sha256), sort_keys=True))
    except (OSError, ValueError, KeyError, TypeError, AttributeError, RecursionError) as error:
        print(f"xlink deployment verification: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
