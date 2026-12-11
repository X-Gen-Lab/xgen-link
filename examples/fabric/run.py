#!/usr/bin/env python3
"""Build the Fabric reference and archive the SDK, role and fault evidence."""

import argparse
from hashlib import sha256
import json
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
DEPLOYMENT = ROOT / "examples/generated/deployment_fabric.yaml"


def execute(*command, log, timeout=180):
    with log.open("w", encoding="utf-8") as output:
        result = subprocess.run(command, cwd=ROOT, stdout=output,
                                stderr=subprocess.STDOUT, timeout=timeout)
    if result.returncode:
        print(log.read_text(encoding="utf-8")[-6000:], file=sys.stderr)
        result.check_returncode()


def role_build(output, deployment, sdk, scenario, role):
    name = f"{scenario or 'primary'}-{role}"
    build = output / "build" / name
    logs = output / "logs"
    execute("cmake", "-S", ROOT / "examples/generated", "-B", build, "-G", "Ninja",
            f"-DCMAKE_PREFIX_PATH={sdk}", f"-DXLINK_GENERATED_DIR={deployment}",
            f"-DXLINK_GENERATED_SCENARIO={scenario}", f"-DXLINK_GENERATED_SYSTEM_ROLE={role}",
            log=logs / f"{name}-configure.log")
    execute("cmake", "--build", build, "--parallel", "2", log=logs / f"{name}-build.log")
    result = logs / f"{name}-run.log"
    execute(build / "xlink_generated_demo", log=result, timeout=5)
    return result


def file_digest(path):
    return sha256(path.read_bytes()).hexdigest()


def run(output, *, emulated, vcan, smoke_seconds):
    output.mkdir(parents=True)
    logs = output / "logs"
    logs.mkdir()
    build, sdk, deployment = output / "build/sdk", output / "sdk", output / "deployment"
    execute("cmake", "--preset", "fabric", "-B", build, log=logs / "configure.log")
    execute("cmake", "--build", build, "--parallel", "4", log=logs / "build.log", timeout=300)
    execute("cmake", "--install", build, "--prefix", sdk, log=logs / "install.log")
    execute(sys.executable, ROOT / "tools/config/xlink_config.py", DEPLOYMENT,
            "--output", deployment, "--target-cc", "console=cc", "--target-cc", "controller=cc",
            log=logs / "compile-deployment.log")
    execute(sys.executable, ROOT / "tools/config/verify_deployment.py", deployment,
            log=logs / "verify-deployment.log")
    manifest_path = deployment / "manifest.json"
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    journal = output / "control-journal"
    journal.mkdir(mode=0o700)
    execute(build / "examples/xlink_fabric_control", journal, manifest["system_ir_sha256"],
            log=logs / "control.log", timeout=10)
    role_evidence = {}
    for scenario in ("", "backup"):
        for role in ("controller", "console"):
            record = role_build(output, deployment, sdk, scenario, role)
            rows = record.read_text(encoding="utf-8").splitlines()
            count = int(role == "controller")
            expected = [f"generated system: adopted={count} work={count} stopped",
                        f"system_ir_sha256={manifest['system_ir_sha256']}"]
            if rows != expected:
                raise ValueError(f"unexpected generated-role evidence in {record.name}")
            role_evidence[record.name] = file_digest(record)

    trace = output / "generated-trace"
    execute(sys.executable, ROOT / "tests/integration/test_fabric_generated.py",
            "--deployment", deployment, "--sdk", sdk, "--output", trace,
            log=logs / "generated-trace.log")
    execute("ctest", "--test-dir", build, "--no-tests=error",
            "-R", r"fabric|^integration\.linux-(ipc|executor)$",
            "--output-junit", output / "contracts.xml", "--output-on-failure",
            log=logs / "contracts.log", timeout=120)
    robot_args = ["--emulated"] if emulated else []
    if vcan:
        robot_args.extend(("--vcan", vcan))
    execute(sys.executable, ROOT / "examples/robot/run.py", "--build", build,
            "--output", output / "robot", *robot_args, log=logs / "robot.log", timeout=300)
    revision = subprocess.check_output(("git", "rev-parse", "HEAD"), cwd=ROOT, text=True).strip()
    clean = not subprocess.check_output(("git", "status", "--porcelain"), cwd=ROOT, text=True).strip()
    campaign = build / "tests/xlink_fabric_campaign"
    execute(sys.executable, ROOT / "tests/qualification/soak.py", "run",
            "--campaign", campaign, "--deployment", manifest_path, "--revision", revision,
            "--output", output / "smoke", "--workload", "fabric", "--seconds", str(smoke_seconds),
            "--interval", "0.2", log=logs / "smoke.log", timeout=smoke_seconds + 15)
    evidence = {"revision": revision, "clean_checkout": clean, "format": 1,
                "manifest_sha256": file_digest(manifest_path),
                "campaign_sha256": file_digest(campaign),
                "configuration_evidence_sha256": file_digest(logs / "control.log"),
                "studio_trace_view_sha256": file_digest(trace / "trace-view.json"),
                "contracts_sha256": file_digest(output / "contracts.xml"),
                "robot_capture_sha256": file_digest(output / "robot/trace.json"),
                "generated_role_evidence": role_evidence,
                "robot_mode": "processor-emulated" if emulated else "native",
                "can_provider": "vcan" if vcan else "software-forwarder",
                "long_soak_status": "pending", "physical_hil_status": "external"}
    (output / "reference-run.json").write_text(json.dumps(evidence, indent=2) + "\n", encoding="utf-8")
    print(output / "reference-run.json")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", required=True, type=Path, help="new evidence directory")
    parser.add_argument("--emulated", action="store_true", help="run supported AVR and Arm roles in simulators")
    parser.add_argument("--vcan", help="an existing Linux virtual CAN interface")
    parser.add_argument("--smoke-seconds", default=2, type=int)
    args = parser.parse_args()
    if not 1 <= args.smoke_seconds <= 300:
        parser.error("smoke duration must be in [1, 300] seconds")
    try:
        run(args.output.resolve(), emulated=args.emulated, vcan=args.vcan,
            smoke_seconds=args.smoke_seconds)
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        parser.exit(1, f"fabric reference: {error}\n")


if __name__ == "__main__":
    main()
