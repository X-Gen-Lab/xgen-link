#!/usr/bin/env python3
"""Exercise the binary capture produced by the C SDK through the host adapter."""

import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile

TOOL = Path(__file__).resolve().parents[2] / "tools/diagnostics/xlink_trace.py"


def manifest_fixture(path):
    data = {"format": 2, "name": "trace_fixture", "nodes": [
        {"domain": 1, "id": 258, "generation": 9},
        {"domain": 1, "id": 513, "generation": 11}],
        "links": [{"id": 1, "name": "drive_can", "generation": 11}],
        "flows": [{"id": 70002, "name": "display_speed", "kind": "sample",
                   "path": [{"link": "drive_can"}], "source": [1, 258, 65, 9],
                   "target": [1, 513, 81, 11]}]}
    path.write_text(json.dumps(data), encoding="utf-8")
    return path


def inspect(manifest, trace, output, studio=None):
    args = [sys.executable, TOOL, manifest, trace, "--output", output]
    if studio:
        args.extend(("--studio-cli", studio))
    return subprocess.run(args, text=True, capture_output=True, timeout=18)


def run(args, directory):
    manifest = args.manifest or manifest_fixture(directory / "manifest.json")
    recorded = directory / "trace.xltr"
    digest = hashlib.sha256(manifest.read_bytes()).hexdigest()
    subprocess.run([args.capture.resolve(), recorded, digest], check=True, timeout=10)
    output = directory / "trace-view.json"
    result = inspect(manifest, recorded, output, args.studio_cli)
    assert result.returncode == 0, result.stderr
    verified = output.read_bytes()
    view = json.loads(verified)
    assert view["format"] == 1 and view["manifest_sha256"] == digest
    assert view["observer"] == {"id": [1, 513, 11], "clock_domain": 50}
    assert view["metrics"] == {"captured": 5, "dropped": 1, "high_water": 5, "pending_at_export": 5}
    assert [r["stage"] for r in view["events"]] == ["observed", "admitted", "received", "adopted", "adopted"]
    assert [r["recorded_final_use"] for r in view["events"]] == [False, False, False, True, False]
    assert not view["events"][4]["matches_deployment"]
    assert all(r["serial"] == 0x01020304 and r["flow"] == "display_speed" and
               "payload" not in r for r in view["events"])
    if args.studio_cli:
        assert view["studio_project"]["revision"] == json.loads(manifest.read_bytes())["name"]

    wire = recorded.read_bytes()
    wrong_clock = bytearray(wire)
    wrong_clock[80 + 72:80 + 72 + 8] = (1).to_bytes(8, "little")
    malformed = directory / "malformed.xltr"
    for sample, expected in ((wire[:15], "truncated"), (wire[:-1], "count"),
                             (wire[:4] + b"\x02" + wire[5:], "unsupported"),
                             (wrong_clock, "regresses")):
        malformed.write_bytes(sample)
        result = inspect(manifest, malformed, output)
        assert result.returncode != 0 and expected in result.stderr and output.read_bytes() == verified
    altered = directory / "altered.json"
    altered.write_bytes(manifest.read_bytes() + b"\n")
    result = inspect(altered, recorded, output)
    assert result.returncode != 0 and "different manifest" in result.stderr
    assert inspect(manifest, recorded, recorded).returncode != 0 and recorded.read_bytes() == wire
    print("SDK trace export preserves stage, generation, loss and manifest identity")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path, help="SDK diagnostic contract executable")
    parser.add_argument("--manifest", type=Path, help="generated robot manifest instead of a minimal fixture")
    parser.add_argument("--studio-cli", type=Path, help="validate the generated robot CAN view as well")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="xlink-trace-export-") as temporary:
        run(args, Path(temporary))


if __name__ == "__main__":
    main()
