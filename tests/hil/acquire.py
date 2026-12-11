#!/usr/bin/env python3
"""Prepare a compiled HIL session, record device bytes and seal lab exports."""

import argparse
import csv
import os
from pathlib import Path
import re
import selectors
import shutil
import stat
import sys
import tempfile
import time

from plan import load, plan_path
from qualify import EVENT_COLUMNS, digest, qualify, read_json, require, text, write_report

SESSION = "session.json"


def reference(directory, name):
    relative = Path(text(name, "artifact path"))
    require(not relative.is_absolute() and ".." not in relative.parts, "artifact must be relative to the lab")
    file = (directory / relative).resolve(strict=True)
    require(file.is_relative_to(directory) and file.is_file() and file.stat().st_size,
            f"{name}: expected a nonempty file inside the lab")
    return {"file": relative.as_posix(), "sha256": digest(file)}


def init(build, revision, output, scenarios=None):
    require(re.fullmatch(r"[0-9a-f]{40}", revision) and int(revision, 16), "expected a nonzero Git revision")
    plan, manifest, files = load(build, read_json)
    require(plan["hil"]["devices"], "physical acquisition needs a compiled deployment with declared devices")
    scenario_rows = read_json(scenarios) if scenarios else []
    require(isinstance(scenario_rows, list), "scenario template must be an array")
    if scenario_rows:
        require(set(plan["hil"]["required_kinds"]) <= {row["kind"] for row in scenario_rows},
                "scenario template must cover the compiled qualification plan")
    output.mkdir(parents=True, exist_ok=False)
    lab = output.resolve()
    compiled = lab / "compiled"
    compiled.mkdir()
    (lab / "capture").mkdir()
    (lab / "firmware").mkdir()
    plan_name = plan_path(manifest)
    for name in sorted(files.keys() | {plan_name}):
        target = compiled / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(build / name, target)
    load(compiled, read_json)
    write_report(lab / SESSION, {"format": 1, "revision": revision, "deployment": plan["deployment"],
                                 "qualification_plan": reference(lab, f"compiled/{plan_name}")})
    roles = []
    for identifier, role in manifest["devices"].items():
        board = manifest["boards"][role["board"]]
        roles.append({"id": identifier, "compiled_board": role["board"], "model": None,
                      "mcu_family": None, "revision": None, "serial": None,
                      "clock_hz": board["cpu"]["clock_hz"], "elf_machine": None,
                      "toolchain": None, "build_options": None, "flash_capacity_bytes": board["flash_bytes"],
                      "elf": f"firmware/{identifier}.elf", "map": f"firmware/{identifier}.map",
                      "resources": f"firmware/{identifier}-resources.json",
                      "regions": [{"name": name, "capacity_bytes": region["capacity_bytes"],
                                   "application_reserved_bytes": None, "margin_bytes": None, "stacks": []}
                                  for name, region in board["regions"].items()]})
        if manifest["format"] == 3:
            roles[-1].update(role=next(row["name"] for row in manifest["runtimes"] if row["device"] == identifier),
                             scenario="primary", flash_readback=f"firmware/{identifier}-flash.bin",
                             boot_observation=f"capture/{identifier}-boot.json",
                             build_provenance=f"firmware/{identifier}-build.json")
            for region in roles[-1]["regions"]:
                region["start_address"] = None
    write_report(lab / "settings.example.json", {
        "boards": roles,
        "capture": {"instrument": None, "clock_reference": None, "load": None,
                    "first_us": None, "last_us": None, "max_event_error_us": None,
                    "raw": "capture/waveform.bin", "calibration": "capture/calibration.txt",
                    "events": "capture/events.csv", "attachments": []},
        "scenarios": scenario_rows,
    })
    with (lab / "event-columns.csv").open("w", newline="", encoding="utf-8") as output:
        csv.writer(output).writerow(EVENT_COLUMNS)
    return lab / SESSION


def capture(device, filename, seconds):
    require(sys.platform != "win32" and 0 < seconds <= 3600, "device capture needs a supported duration in (0, 3600]")
    descriptor = os.open(device, os.O_RDONLY | os.O_NONBLOCK | os.O_NOCTTY)
    try:
        require(stat.S_ISCHR(os.fstat(descriptor).st_mode), "select a character device with externally configured line settings")
        with filename.open("xb") as destination, selectors.DefaultSelector() as waiter:
            waiter.register(descriptor, selectors.EVENT_READ)
            end = time.monotonic() + seconds
            while (left := end - time.monotonic()) > 0:
                if not waiter.select(left):
                    break
                try:
                    block = os.read(descriptor, 65536)
                except BlockingIOError:
                    continue
                if not block:
                    break
                destination.write(block)
            require(destination.tell() > 0, "device produced no capture data")
    finally:
        os.close(descriptor)


def seal(directory, settings, output=None):
    directory = directory.resolve(strict=True)
    session_file = directory / SESSION
    session = read_json(session_file)
    require(session["format"] == 1, "unsupported acquisition session format")
    plan = session["qualification_plan"]
    require(reference(directory, plan["file"]) == plan, "compiled plan changed during acquisition")
    acquisition = read_json(settings)
    manifest = {"format": 1, "mode": "physical", "revision": session["revision"],
                "deployment": session["deployment"], "qualification_plan": plan,
                "scenarios": acquisition["scenarios"], "boards": acquisition["boards"],
                "capture": acquisition["capture"]}
    for board in manifest["boards"]:
        for key in ("elf", "map", "resources"):
            board[key] = reference(directory, board[key])
        for key in ("flash_readback", "boot_observation", "build_provenance"):
            if key in board:
                board[key] = reference(directory, board[key])
    projected = manifest["capture"]
    for key in ("raw", "calibration", "events"):
        projected[key] = reference(directory, projected[key])
    projected["attachments"] = [reference(directory, entry) for entry in projected.get("attachments", [])]
    temporary = None
    try:
        with tempfile.NamedTemporaryFile(dir=directory, prefix=".sealed-acquisition-", delete=False) as stream:
            temporary = Path(stream.name)
        write_report(temporary, manifest)
        _, protected = qualify(temporary, directory)
        destination = (directory / "manifest.json" if output is None else output).resolve()
        require(destination not in {session_file, settings.resolve(), *protected},
                "manifest cannot overwrite session inputs or evidence")
        write_report(destination, manifest, replace=False)
        return destination
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    prepare = commands.add_parser("init", help="freeze a generated plan and create lab input templates")
    prepare.add_argument("--deployment", required=True, type=Path)
    prepare.add_argument("--revision", required=True)
    prepare.add_argument("--output", required=True, type=Path)
    prepare.add_argument("--scenarios", type=Path, help="optional product-specific scenario template")
    record = commands.add_parser("capture-stream", help="record raw bytes from a configured character device")
    record.add_argument("--device", required=True, type=Path)
    record.add_argument("--output", required=True, type=Path)
    record.add_argument("--seconds", required=True, type=float)
    finish = commands.add_parser("seal", help="hash and verify lab exports before writing a manifest")
    finish.add_argument("--lab", required=True, type=Path)
    finish.add_argument("--settings", required=True, type=Path)
    finish.add_argument("--output", type=Path)
    args = parser.parse_args()
    try:
        if args.command == "init":
            print(init(args.deployment, args.revision, args.output, args.scenarios))
        elif args.command == "capture-stream":
            capture(args.device, args.output, args.seconds)
            print(args.output)
        else:
            print(seal(args.lab, args.settings, args.output))
    except (OSError, ValueError, KeyError, TypeError, csv.Error) as error:
        sys.exit(f"acquisition: {error}")


if __name__ == "__main__":
    main()
