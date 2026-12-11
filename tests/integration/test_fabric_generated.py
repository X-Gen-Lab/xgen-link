#!/usr/bin/env python3
"""Build a generated controller and verify evidence from actual local Flow use."""

import argparse
from hashlib import sha256
import json
from pathlib import Path
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
EXAMPLE = ROOT / "examples/fabric/generated_role"


def digest(path):
    return sha256(path.read_bytes()).hexdigest()


def demand(condition, message):
    if not condition:
        raise ValueError(message)


def run(deployment, sdk, output):
    output.mkdir(parents=True)
    manifest_path = deployment / "manifest.json"
    subprocess.run([sys.executable, ROOT / "tools/config/verify_deployment.py", deployment],
                   check=True, timeout=30)
    manifest = json.loads(manifest_path.read_bytes())
    flow, = (row for row in manifest["flows"] if row["name"] == "local_speed")
    controller, = (owner for owner in manifest["runtimes"] if owner["name"] == "controller")
    demand(manifest["format"] == 3 and not flow["path"],
           "expected the generated format-3 local_speed controller")

    build = output / "build"
    subprocess.run(["cmake", "-S", EXAMPLE, "-B", build, "-G", "Ninja",
                    f"-DCMAKE_PREFIX_PATH={sdk}", f"-DXLINK_GENERATED_DIR={deployment}"],
                   check=True, timeout=60)
    subprocess.run(["cmake", "--build", build, "--parallel", "2"], check=True, timeout=60)
    program = build / "xlink_generated_fabric_role"
    shipped_program = output / "controller.elf"
    shutil.copyfile(program, shipped_program)
    capture, bundle, view = (output / filename for filename in
                              ("controller.xlfx", "acquisition.json", "trace-view.json"))
    manifest_sha, program_sha = digest(manifest_path), digest(shipped_program)
    demand(digest(program) == program_sha, "packaged producer does not match the running ELF")
    observed = subprocess.run([program, capture, manifest_sha, program_sha], check=True,
                              text=True, stdout=subprocess.PIPE, timeout=10)
    (output / "controller.log").write_text(observed.stdout, encoding="utf-8")
    demand(observed.stdout.splitlines() == [
        "generated local_speed: adopted=2 withdrawn=1 stale=denied original_expiry=timeout"],
        "controller did not satisfy all Flow lifecycle assertions")

    target_domain, target_node, _, target_generation = flow["target"]
    capture_sha = digest(capture)
    acquisition = {"schema": "xlink.fabric-acquisition", "format": 1,
                   "manifest_sha256": manifest_sha,
                   "producers": [{"id": 1, "boot_incarnation": 1,
                                  "domain_generation": controller["executor"]["generation"],
                                  "origin": [target_domain, target_node, target_generation],
                                  "clock_domain": 1, "role": "application",
                                  "firmware_sha256": program_sha,
                                  "captures": [{"path": capture.name, "sha256": capture_sha}]}]}
    bundle.write_text(json.dumps(acquisition, indent=2) + "\n", encoding="utf-8")
    subprocess.run([sys.executable, ROOT / "tools/diagnostics/fabric_trace.py",
                    manifest_path, bundle, "--output", view], check=True, timeout=15)
    studio = json.loads(view.read_bytes())
    events = studio["events"]
    demand(studio["manifest_sha256"] == manifest_sha and
           studio["system_ir_sha256"] == manifest["system_ir_sha256"] and
           not studio["capture_incomplete"], "Studio did not verify deployment and capture identity")
    demand([row["stage"] for row in events] == ["adopted", "dropped", "adopted"] and
           [row["recorded_final_use"] for row in events] == [True, False, True] and
           all(row["matches_deployment"] and row["flow_id"] == flow["id"] and
               row["clock_interval_us"] is None for row in events),
           "Studio did not preserve the consumer outcome")
    demand([row["serial"] for row in events] == [0, 1, 2],
           "a stale or expired retry reached the runtime's sample sequence")
    print(observed.stdout, end="")
    print(view)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--deployment", required=True, type=Path)
    parser.add_argument("--sdk", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path, help="new evidence directory")
    args = parser.parse_args()
    try:
        run(args.deployment.resolve(), args.sdk.resolve(), args.output.resolve())
    except (OSError, KeyError, ValueError, subprocess.SubprocessError) as error:
        parser.exit(1, f"generated fabric role: {error}\n")


if __name__ == "__main__":
    main()
