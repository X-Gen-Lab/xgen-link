#!/usr/bin/env python3
"""Run real installed roles against a compiled deployment and a changed plan."""

import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

import yaml

from fabric_release import campaign_gate, required_gates
from soak import REQUIRED_SECONDS, digest, run

ROOT = Path(__file__).resolve().parents[2]


def command(*args):
    subprocess.run(args, check=True, timeout=55)


def generate(source, output):
    command(sys.executable, ROOT / "tools/config/xlink_config.py", source, "--output", output)


def build(root, sdk, scenario, options):
    deployment = root / "deployment"
    assembly = deployment if scenario == "primary" else deployment / "roles" / scenario
    build_dir = root / scenario
    command("cmake", "-S", ROOT / "examples/fabric/deployed", "-B", build_dir, "-G", "Ninja",
            f"-DCMAKE_PREFIX_PATH={sdk}", f"-DXLINK_GENERATED_DIR={assembly}",
            f"-DCMAKE_BUILD_TYPE={options.build_config}", f"-DCMAKE_C_COMPILER={options.cc}",
            f"-DCMAKE_C_FLAGS={options.c_flags}", f"-DCMAKE_EXE_LINKER_FLAGS={options.link_flags}")
    command("cmake", "--build", build_dir, "--parallel", "2")
    return build_dir / "xlink_deployed_worker"


def rejects(action, reason):
    try:
        action()
    except ValueError as error:
        assert reason in str(error), error
    else:
        raise AssertionError(f"did not reject {reason}")


def check(root, options):
    revision = "1" * 40
    sdk = root / "sdk"
    command("cmake", "--install", options.parent, "--config", options.build_config, "--prefix", sdk)
    spec = ROOT / "examples/generated/deployment_fabric.yaml"
    deployment = root / "deployment"
    generate(spec, deployment)
    manifest = deployment / "manifest.json"
    results, package = {}, {"revision": revision, "deployed_workloads": {}}
    for scenario in ("primary", "backup"):
        binary = build(root, sdk, scenario, options)
        output = root / f"observed-{scenario}"
        results[scenario] = run(binary, manifest, output, revision, 1, 0.1, "deployed", scenario)
        package["deployed_workloads"][scenario] = {"sha256": digest(binary)}
    primary, backup = results["primary"], results["backup"]
    assert primary["binary_sha256"] != backup["binary_sha256"]
    assert primary["startup"]["paths"]["70003"] != backup["startup"]["paths"]["70003"]
    assert all(row["result"] == "smoke" and all(row["final_counters"].values()) for row in results.values())
    checked = campaign_gate([root / "observed-primary", root / "observed-backup"], package,
                            REQUIRED_SECONDS, ROOT, deployment, results.keys())
    assert checked["result"] == "pending" and set(checked["scenarios"]) == results.keys()

    altered = root / "altered"
    altered.mkdir()
    model = yaml.safe_load(spec.read_text(encoding="utf-8"))
    flow = next(row for row in model["flows"] if row["name"] == "local_speed")
    flow["period_us"] *= 2
    schema = spec.parent / model["schema_file"]
    (altered / schema.name).write_bytes(schema.read_bytes())
    input_path = altered / "input.yaml"
    input_path.write_text(yaml.safe_dump(model), encoding="utf-8")
    generate(input_path, altered / "deployment")
    changed = altered / "deployment/manifest.json"
    original = root / "primary/xlink_deployed_worker"
    rejects(lambda: run(original, changed, root / "wrong-plan", revision, 1, 0.1, "deployed", "primary"),
            "running roles or paths differ")
    assert not (root / "wrong-plan/seal.json").exists()
    changed_run = run(build(altered, sdk, "primary", options), changed, altered / "observed", revision, 1, 0.1,
                      "deployed", "primary")
    assert changed_run["periods_us"]["70001"] == 2 * primary["periods_us"]["70001"]
    assert changed_run["final_counters"]["70001"] < changed_run["final_counters"]["70002"]
    legacy = root / "legacy"
    run(options.legacy_binary, manifest, legacy, revision, 1, 0.1, "fabric")
    rejects(lambda: campaign_gate([legacy], package, REQUIRED_SECONDS, ROOT, deployment, results.keys()),
            "requires a deployed workload")

    required = argparse.Namespace(require_product=True, require_soak=False, require_hil=False)
    pending = {"result": "pending"}
    passed = {"result": "passed"}
    gates = {"package": passed, "continuous_soak": pending, "physical_hil": pending}
    assert required_gates(required, {"gates": gates}) == ["continuous_soak", "physical_hil"]
    assert required_gates(required, {"gates": {**gates, "continuous_soak": passed}}) == ["physical_hil"]
    assert required_gates(required, {"gates": {**gates, "physical_hil": passed}}) == ["continuous_soak"]
    assert required_gates(required, {"gates": dict.fromkeys(gates, passed)}) == []
    print("deployed workloads, changed model, legacy rejection and strict gates passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("parent", type=Path)
    parser.add_argument("build_config")
    parser.add_argument("legacy_binary", type=Path)
    parser.add_argument("--cc", required=True)
    parser.add_argument("--c-flags", required=True)
    parser.add_argument("--link-flags", required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="xlink-deployed-contract-") as scratch:
        check(Path(scratch), args)
