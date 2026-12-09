#!/usr/bin/env python3
"""Verify the pinned SDK 3 corpus and optionally an SDK 4 robot capture."""

import argparse
from hashlib import sha256
import json
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
PIN = Path(__file__).with_name("sdk3-baseline.json")


def digest(path):
    fingerprint = sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(65536), b""):
            fingerprint.update(chunk)
    return fingerprint.hexdigest()


def check_reference(pin):
    def git(*args):
        return subprocess.check_output(["git", "-C", ROOT, *args], stderr=subprocess.PIPE)

    revision = pin["revision"]
    if git("rev-parse", f"{revision}^{{tree}}").decode().strip() != pin["tree"]:
        raise ValueError("pinned SDK 3 tree differs from Git")
    for name, expected in (pin["vectors"] | pin["resource_ledgers"]).items():
        if sha256(git("show", f"{revision}:{name}")).hexdigest() != expected:
            raise ValueError(f"{name}: pinned digest differs from the SDK 3 Git object")


def verify(robot=None, git_objects=False):
    pin = json.loads(PIN.read_text(encoding="utf-8"))
    if git_objects:
        check_reference(pin)
    for name, expected in pin["vectors"].items():
        if digest(ROOT / name) != expected:
            raise ValueError(f"{name}: SDK 3 protocol vectors changed")
    records = pin["robot"]["records"]
    if robot is not None:
        names = {path.name for path in robot.glob("*.bin")}
        if names != records.keys():
            raise ValueError(f"robot record inventory differs: {sorted(names ^ records.keys())}")
        for name, expected in records.items():
            path = robot / name
            if path.stat().st_size != expected["bytes"] or digest(path) != expected["sha256"]:
                raise ValueError(f"{name}: captured bytes differ from the SDK 3 reference")
    return {"format": 1, "baseline_revision": pin["revision"], "baseline_tree": pin["tree"],
            "vectors_verified": len(pin["vectors"]), "historic_resource_ledgers": len(pin["resource_ledgers"]),
            "original_git_objects_verified": git_objects, "reference_records_matched": len(records) if robot else 0}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--verify-git", action="store_true", help="reconcile the historical tree and ledgers with Git")
    parser.add_argument("--robot", type=Path, help="reference deployment output with nine captured records")
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    try:
        report = verify(args.robot, args.verify_git)
        output = json.dumps(report, indent=2) + "\n"
        if args.output:
            args.output.parent.mkdir(parents=True, exist_ok=True)
            args.output.write_text(output, encoding="utf-8")
        print(output, end="")
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(f"baseline: {error}")


if __name__ == "__main__":
    main()
