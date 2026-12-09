#!/usr/bin/env python3
"""Reconcile SDK 4 software, soak and physical qualification evidence."""

import argparse
import json
from pathlib import Path
import re
import sys
import xml.etree.ElementTree as ET

from abi import TARGETS
from baseline import ROOT, digest, verify as verify_baseline
from soak import revision, verify as verify_soak

sys.path.insert(0, str(ROOT / "tests/hil"))
from plan import PLAN, load
from qualify import qualify as verify_hil, read_json, require, write_report

NATIVE = {"contract.system", "contract.runtime_records", "contract.reconfigure", "contract.diagnostics",
          "contract.stm32_port", "qualification.fault-campaign", "integration.system-paths",
          "qualification.hil-evidence", "integration.installed-sdk", "integration.profiles",
          "contract.security", "contract.snapshot", "contract.protected_codec", "contract.delivery"}
VECTORS = {"canonical-sample", "compact-sample", "rpc-reply", "bad-crc"}


def junit(paths):
    tested = set()
    for path in paths:
        root = ET.parse(path).getroot()
        require(root.tag in ("testsuites", "testsuite"), "expected a CTest JUnit report")
        cases = list(root.iter("testcase"))
        require(cases, f"{path.name}: empty CTest report")
        for case in cases:
            if case.find("skipped") is not None:
                continue
            name = case.attrib["name"]
            require(case.find("failure") is None and case.find("error") is None and
                    case.attrib.get("status", "run") == "run", f"test {name!r} did not pass")
            tested.add(name)
    missing = sorted(NATIVE - tested)
    return {"result": "passed" if not missing else "pending", "passed": len(tested), "missing": missing,
            "reports_sha256": [digest(path) for path in paths]}


def abi(directory):
    results = {}
    for target, (_, _, width, encoding, machine) in TARGETS.items():
        elf, report_path = directory / f"{target}.elf", directory / f"{target}.json"
        report = read_json(report_path)
        data = elf.read_bytes()[:20]
        endian = "little" if encoding == 1 else "big"
        require(data[:6] == b"\x7fELF" + bytes((width, encoding)) and
                int.from_bytes(data[18:20], endian) == machine, f"{target}: wrong ABI in linked image")
        require(report["target"] == target and report["endian"] == endian and
                report["elf_sha256"] == digest(elf) and set(report["verified"]) == VECTORS and
                report["compiler"] and report["emulator"], f"{target}: incomplete or inconsistent execution report")
        map_path = directory / f"{target}.map"
        require(map_path.stat().st_size > 0, f"{target}: empty link map")
        results[target] = {"elf_sha256": report["elf_sha256"], "map_sha256": digest(map_path),
                           "report_sha256": digest(report_path)}
    return {"result": "passed", "targets": results}


def fuzz(path):
    text = path.read_text(encoding="utf-8", errors="replace")
    results = re.findall(r"^Done (\d+) runs in \d+ second\(s\)", text, re.MULTILINE)
    require(len(results) == 1 and int(results[0]) >= 5000 and
            not re.search(r"ERROR: (?:AddressSanitizer|UndefinedBehaviorSanitizer|libFuzzer)|runtime error:", text),
            "fuzz log does not show at least 5,000 successful instrumented executions")
    return {"result": "passed", "executions": int(results[0]), "log_sha256": digest(path)}


def robot(directory, baseline):
    trace = read_json(directory / "trace.json")
    require(trace["execution"] == "simavr+qemu+linux" and trace["device_link"].startswith("vcan:"),
            "reference deployment must include MCU instruction simulation and Linux kernel vcan evidence")
    counts = read_json(directory / "can-counters.json")
    require(trace["device_link"] == f"vcan:{counts['interface']}" and counts["expected_frames"] == 68 and
            all(counts[key]["packets"] == 68 and not counts[key]["errors"] and not counts[key]["dropped"]
                for key in ("tx", "rx")), "reference vcan link counters differ from the expected exchange")
    evidence = ROOT / "tests/integration/deployment"
    sys.path.insert(0, str(evidence))
    from evidence import verify
    verify(directory)
    return {"result": "passed", "reference_records_matched": baseline["reference_records_matched"],
            "trace_sha256": digest(directory / "trace.json"), "counters_sha256": digest(directory / "can-counters.json")}


def audit(args):
    require(revision(args.revision), "expected a nonzero Git revision")
    config, _, files = load(args.deployment, read_json)
    identity = {"deployment": config["deployment"], "revision": args.revision,
                "deployment_manifest_sha256": files["manifest.json"],
                "qualification_plan_sha256": digest(args.deployment / PLAN)}
    baseline = verify_baseline(args.robot)
    checks = {"wire_baseline": {"result": "passed", **baseline}, "native": junit(args.ctest),
              "cross_abi": abi(args.abi) if args.abi else {"result": "pending"},
              "fuzz": fuzz(args.fuzz_log) if args.fuzz_log else {"result": "pending"},
              "reference_robot": robot(args.robot, baseline) if args.robot else {"result": "pending"},
              "soak": {"result": "pending", "required_seconds": config["soak"]["required_seconds"]},
              "physical_hil": {"result": "pending", "required_kinds": config["hil"]["required_kinds"]}}
    if args.soak:
        source = read_json(args.soak / "run.json")
        keys = ("deployment_manifest_sha256", "revision")
        require(all(source[key] == identity[key] for key in keys),
                "soak belongs to another revision or deployment")
        if (args.soak / "seal.json").exists():
            observed = verify_soak(args.soak)
            checks["soak"]["observed"] = observed
            if observed["result"] == "duration-complete" and observed["observed_elapsed_ns"] >= (
                    config["soak"]["required_seconds"] * 1_000_000_000):
                checks["soak"]["result"] = "passed"
        else:
            checks["soak"]["status"] = "unsealed"
    require(bool(args.hil_manifest) == bool(args.hil_evidence), "HIL needs both the manifest and raw evidence")
    if args.hil_manifest:
        report, _ = verify_hil(args.hil_manifest, args.hil_evidence)
        require(report["result"] == "physical-evidence-accepted" and
                all(report.get(key) == value for key, value in identity.items()),
                "HIL belongs to another revision or unbound deployment")
        checks["physical_hil"] = {"result": "passed", "manifest_sha256": digest(args.hil_manifest),
                                  "mcu_families": report["mcu_families"],
                                  "scenarios": {key: value["kind"] for key, value in report["scenarios"].items()}}
    waiting = [name for name, gate in checks.items() if gate["result"] != "passed"]
    software_waiting = sorted(set(waiting) - {"soak", "physical_hil"})
    status = "qualified" if not waiting else "software-ready" if not software_waiting else "pending"
    return {"format": 1, **identity, "result": status, "pending": waiting, "gates": checks}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--deployment", type=Path, required=True, help="compiled deployment directory")
    parser.add_argument("--revision", required=True)
    parser.add_argument("--ctest", type=Path, action="append", default=[], help="CTest JUnit report, repeatable")
    parser.add_argument("--abi", type=Path, help="target execution evidence from abi.py")
    parser.add_argument("--fuzz-log", type=Path)
    parser.add_argument("--robot", type=Path, help="reference deployment with vcan counters")
    parser.add_argument("--soak", type=Path, help="uninterrupted progress journal and seal")
    parser.add_argument("--hil-manifest", type=Path)
    parser.add_argument("--hil-evidence", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    gates = parser.add_mutually_exclusive_group()
    gates.add_argument("--require-software", action="store_true", help="require all software gates")
    gates.add_argument("--strict", action="store_true", help="require all software and product gates")
    args = parser.parse_args()
    try:
        result = audit(args)
        destination = args.output.resolve()
        write_report(destination, result, replace=False)
        print(json.dumps({"result": result["result"], "pending": result["pending"], "report": str(args.output)}))
        if ((args.strict and result["result"] != "qualified") or
                (args.require_software and result["result"] == "pending")):
            sys.exit(2)
    except (OSError, ValueError, KeyError, TypeError, ET.ParseError) as error:
        sys.exit(f"release qualification: {error}")


if __name__ == "__main__":
    main()
