#!/usr/bin/env python3
"""Create visibly synthetic HIL inputs and exercise the qualification CLI."""

import argparse
import copy
import csv
import hashlib
import json
import os
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

RUNNER = Path(__file__).with_name("qualify.py")
COLUMNS = ("scenario", "trial", "time_us", "event", "board", "value")


def artifact(directory, name, contents):
    path = directory / name
    path.write_bytes(contents)
    return {"file": name, "sha256": hashlib.sha256(contents).hexdigest()}


def json_bytes(value):
    return (json.dumps(value, indent=2) + "\n").encode()


def synthetic_board(directory, name, machine):
    header = bytearray(52)
    header[:7] = b"\x7fELF\x01\x01\x01"
    struct.pack_into("<H", header, 18, machine)
    struct.pack_into("<H", header, 40, len(header))
    return {
        "id": name, "model": f"Synthetic {name}", "revision": "fixture",
        "serial": f"fixture-{name}", "clock_hz": 16_000_000, "elf_machine": machine,
        "toolchain": "synthetic ELF header", "build_options": "fixture",
        "flash_capacity_bytes": 32768,
        "elf": artifact(directory, f"{name}.elf", bytes(header)),
        "map": artifact(directory, f"{name}.map", b"synthetic link-map placeholder\n"),
        "resources": artifact(directory, f"{name}-resources.json", json_bytes({
            "flash_bytes": 1632, "regions": [
                {"name": "sram", "static_bytes": 45, "driver_extra_bytes": 12,
                 "peak_dynamic_bytes": 0, "stacks": [{"owner": "executor", "observed_bytes": 110}]}]
        })),
        "regions": [
            {"name": "sram", "capacity_bytes": 512, "application_reserved_bytes": 128,
             "margin_bytes": 144, "stacks": [
                 {"owner": "executor", "reserved_bytes": 128, "additional_irq_bytes": 12}]}],
    }


def write_events(directory, rows, sort=True):
    points = directory / "events.csv"
    with points.open("w", newline="", encoding="utf-8") as file:
        writer = csv.writer(file)
        writer.writerow(COLUMNS)
        writer.writerows(sorted(rows, key=lambda row: row[2]) if sort else rows)
    return {"file": points.name, "sha256": hashlib.sha256(points.read_bytes()).hexdigest()}


def make_fixture(directory):
    directory.mkdir(parents=True, exist_ok=True)
    rows = []

    def record(scenario, *events, trial="1"):
        rows.extend((scenario, trial, *event) for event in events)

    def control(name, start, outcome, end, trial, identity):
        record(name, (start, "sample", "leaf", identity),
               (start + 20, "tx_submit", "leaf", ""), (start + 40, "bus_start", "instrument", ""),
               (start + 200, "bus_end", "instrument", ""),
               (start + 250, "rx_anchor", "controller", ""),
               (end, outcome, "controller", identity), trial=trial)

    # Interleaving the two independent traces checks the per-trial grouping.
    control("control", 100, "adopt", 1000, "1", "sample-generation7-seq22")
    control("control", 200, "adopt", 1200, "2", "sample-generation7-seq23")
    control("expired", 5000, "expire", 9996, "1", "sample-generation7-seq24")
    record("failover", (10000, "cut", "instrument", "primary"),
           (10200, "detected", "controller", "primary"),
           (10550, "response", "instrument", "output-inhibited"),
           (10700, "readmitted", "host", "backup"),
           (11000, "recovered", "controller", "backup"))
    old, new = "issuer7-slot1", "issuer8-slot1"
    record("shutdown", (12000, "borrow", "controller", old),
           (12200, "stop", "controller", old), (12300, "last_access", "controller", old),
           (12320, "irq_drained", "controller", old), (12400, "release", "controller", old),
           (12500, "reuse", "controller", new),
           (12600, "old_completion_rejected", "controller", old))
    request, reply = "rpc-peer11-id9-request", "rpc-peer13-id19-result"
    record("commission", (13000, "request", "host", request), (13850, "effect", "config", request),
           (14000, "first_reply", "config", reply), (14300, "reply_lost", "instrument", reply),
           (23000, "retry", "host", request), (23800, "cached_reply", "config", reply),
           (24500, "completed", "host", reply))
    record("protected", (25000, "lease_committed", "host", "0:8"), (25100, "seal", "host", "1"),
           (25200, "accepted", "config", "1"), (25300, "power_cut", "instrument", ""),
           (25400, "restarted", "host", ""), (25450, "rx_closed", "config", ""),
           (25500, "restore_floor", "config", "8"), (25550, "replay_rejected", "config", "1"),
           (25600, "lease_committed", "host", "8:16"), (25700, "seal", "host", "8"),
           (25800, "accepted", "config", "8"), (25900, "store_error", "host", "storage"),
           (26000, "seal_rejected", "host", "storage"))

    plan = {
        "format": 1, "mode": "fixture", "deployment": "synthetic M8 training trace",
        "revision": "0" * 40,
        "boards": [synthetic_board(directory, name, machine) for name, machine in (
            ("leaf", 83), ("controller", 40), ("host", 3), ("config", 83))],
        "capture": {
            "instrument": "synthetic test fixture", "clock_reference": "synthetic 1 µs steps",
            "load": "fixture frames in scheduled order", "first_us": 100, "last_us": 27000,
            "max_event_error_us": 2,
            "raw": artifact(directory, "instrument.txt", b"synthetic raw capture for CLI verification\n"),
            "calibration": artifact(directory, "clock.txt", b"synthetic calibration: +/-2 us\n"),
            "events": write_events(directory, rows),
        },
        "scenarios": [
            {"id": "control", "kind": "control", "source": "leaf", "target": "controller",
             "result": "adopt", "lifespan_us": 5000, "deadline_us": 5000, "min_trials": 2},
            {"id": "expired", "kind": "control", "source": "leaf", "target": "controller",
             "result": "expire", "lifespan_us": 5000, "deadline_us": 5000, "min_trials": 1},
            {"id": "failover", "kind": "link", "monitor": "controller", "router": "host",
             "primary": "primary", "backup": "backup", "response": "output-inhibited",
             "detection_us": 300, "response_us": 700, "recovery_us": 1200, "min_trials": 1},
            {"id": "shutdown", "kind": "ownership", "board": "controller", "drain_us": 300, "min_trials": 1},
            {"id": "commission", "kind": "rpc", "client": "host", "server": "config",
             "deadline_us": 30000, "min_trials": 1},
            {"id": "protected", "kind": "security", "sender": "host", "receiver": "config",
             "key_namespace": "test-key", "prefix": 3, "min_trials": 1}
        ]
    }
    return plan, rows


def next_fixture(directory):
    plan, rows = make_fixture(directory)

    def record(scenario, *events):
        rows.extend((scenario, "1", *event) for event in events)

    record("reboot", (27000, "old_binding", "controller", "7"),
           (27050, "power_cut", "instrument", ""), (27100, "restarted", "controller", "8"),
           (27150, "new_binding", "controller", "8"), (27200, "old_on_bus", "instrument", "7"),
           (27250, "old_generation_rejected", "controller", "7"),
           (27300, "current_on_bus", "instrument", "8"), (27350, "adopt", "controller", "8"))
    record("busoff", (28000, "active", "controller", "8"),
           (28050, "fault_injected", "instrument", "CAN1"), (28120, "bus_off", "controller", "CAN1"),
           (28150, "mailboxes_fenced", "controller", "8"), (28200, "isolation_confirmed", "instrument", "CAN1"),
           (28250, "controller_restarted", "controller", "9"), (28350, "new_binding", "controller", "9"),
           (28400, "old_completion_rejected", "controller", "8"), (28450, "recovered", "instrument", "CAN1"))
    record("saturation", (30000, "load_on", "instrument", "CAN1"), (30050, "sample", "leaf", "1"),
           (30100, "background_rejected", "controller", "6"), (30150, "adopt", "controller", "1"),
           (30200, "load_window", "instrument", "182"), (30300, "sample", "leaf", "2"),
           (30350, "adopt", "controller", "2"), (30400, "load_window", "instrument", "179"),
           (30400, "load_off", "instrument", "CAN1"))
    plan["capture"]["last_us"] = 31000
    plan["capture"]["events"] = write_events(directory, rows)
    plan["scenarios"][0]["flow"] = plan["scenarios"][1]["flow"] = "motion"
    plan["scenarios"][4]["flow"] = "commission"
    plan["scenarios"].extend([
        {"id": "reboot", "kind": "reboot", "board": "controller", "recovery_us": 350, "min_trials": 1},
        {"id": "busoff", "kind": "bus-off", "board": "controller", "link": "CAN1", "detection_us": 100,
         "recovery_us": 450, "min_trials": 1},
        {"id": "saturation", "kind": "overload", "flow": "motion", "source": "leaf", "target": "controller",
         "link": "CAN1", "min_load_permille": 800, "min_windows": 2, "max_window_us": 250,
         "min_observation_us": 390, "min_samples": 2, "deadline_us": 5000, "lifespan_us": 5000, "min_trials": 1},
    ])
    devices = {}
    compiler_boards = {}
    for board, family in zip(plan["boards"], ("avr-tiny", "stm32f4", "", "avr-mega")):
        name = board["id"]
        board.update(compiled_board=name, mcu_family=family)
        devices[name] = {"board": name}
        compiler_boards[name] = {"cpu": {"clock_hz": 16_000_000}, "flash_bytes": board["flash_capacity_bytes"],
                                 "regions": {"sram": {"capacity_bytes": board["regions"][0]["capacity_bytes"]}}}
    compiled = directory / "compiled"
    compiled.mkdir()
    name = plan["deployment"]
    manifest = {"format": 2, "name": name, "devices": devices, "boards": compiler_boards,
                "links": [{"name": "primary", "kind": "can_classic"}, {"name": "backup", "kind": "uart"},
                          {"name": "CAN1", "kind": "can_classic"}],
                "flows": [{"name": "motion", "kind": "sample"}, {"name": "commission", "kind": "request"}]}
    hashes = {"manifest_sha256": artifact(compiled, "manifest.json", json_bytes(manifest))["sha256"]}
    for name_ in ("resource_report", "timing_report", "topology"):
        hashes[f"{name_}_sha256"] = artifact(compiled, f"{name_}.json", json_bytes({"deployment": name}))["sha256"]
    plan_data = {"format": 1, "deployment": name, **hashes,
                 "hil": {"devices": list(devices), "min_physical_mcu_families": 2,
                         "required_kinds": [row["kind"] for row in plan["scenarios"] if row["id"] != "expired"],
                         "flows": {"motion": {"deadline_us": 5000, "lifetime_us": 5000},
                                   "commission": {"deadline_us": 30000, "lifetime_us": 30000}}},
                 "soak": {"required_seconds": 259200}}
    descriptor = artifact(compiled, "qualification_plan.json", json_bytes(plan_data))
    descriptor["file"] = f"compiled/{descriptor['file']}"
    plan["qualification_plan"] = descriptor
    return plan, rows


def check_next():
    from acquire import init, seal
    from qualify import qualify

    with tempfile.TemporaryDirectory(prefix="xlink-next-hil-") as temp:
        directory = Path(temp)
        setup, rows = next_fixture(directory)
        manifest = directory / "manifest.json"
        manifest.write_bytes(json_bytes(setup))
        report, _ = qualify(manifest, directory, allow_fixture=True)
        assert report["result"] == "fixture-verified" and len(report["scenarios"]) == 9
        assert report["scenarios"]["busoff"]["trials"]["1"]["new_generation"] == 9
        assert report["scenarios"]["saturation"]["trials"]["1"]["minimum_load_permille"] == 877

        def rejected(changed, reason, evidence=None, *, fixture=True):
            changed["capture"]["events"] = write_events(directory, rows if evidence is None else evidence)
            manifest.write_bytes(json_bytes(changed))
            try:
                qualify(manifest, directory, allow_fixture=fixture)
            except (ValueError, OSError) as error:
                if reason not in str(error):
                    raise
            else:
                raise AssertionError(reason)

        edited = copy.deepcopy(setup)
        edited["mode"] = "physical"
        rejected(edited, "nonzero firmware revision", fixture=False)
        edited = copy.deepcopy(setup)
        edited["scenarios"] = edited["scenarios"][:-1]
        rejected(edited, "missing required scenario kinds")
        edited = copy.deepcopy(setup)
        for target in edited["boards"]:
            target["mcu_family"] = "all-same"
        rejected(edited, "missing physical MCU families")
        edited = copy.deepcopy(setup)
        edited["scenarios"][0]["deadline_us"] = 5001
        rejected(edited, "looser than the compiled Flow")
        edited = copy.deepcopy(setup)
        edited["boards"][0]["flash_capacity_bytes"] += 1
        rejected(edited, "flash budget differs from the compiled board")
        weak = [(*row[:-1], "125") if row[0] == "saturation" and row[2] == 30200 else row for row in rows]
        rejected(setup, "below the declared overload", weak)
        stale = [(*row[:-1], "8") if row[0] == "busoff" and row[3] == "new_binding" else row for row in rows]
        rejected(setup, "reused a retired generation", stale)
        old = [(*row[:-1], "7") if row[0] == "reboot" and row[3] == "adopt" else row for row in rows]
        rejected(setup, "adopted a retired generation", old)

        session = init(directory / "compiled", "1" * 40, directory / "lab")
        assert session.exists() and (session.parent / "event-columns.csv").exists()
        try:
            seal(session.parent, session.parent / "settings.example.json")
        except (ValueError, OSError):
            assert not (session.parent / "manifest.json").exists()
        else:
            raise AssertionError("template was promoted to captured evidence")

        release = RUNNER.parents[1] / "qualification/release.py"
        output = directory / "release-pending.json"
        outcome = subprocess.run([sys.executable, str(release), "--deployment", str(directory / "compiled"),
                                  "--revision", "1" * 40, "--output", str(output), "--strict"],
                                 capture_output=True, text=True, timeout=10)
        assert outcome.returncode == 2, outcome.stderr
        verdict = json.loads(output.read_text(encoding="utf-8"))
        assert verdict["result"] == "pending" and {"soak", "physical_hil"} <= set(verdict["pending"])

        if sys.platform == "linux":
            import tty
            master, slave = os.openpty()
            try:
                tty.setraw(slave)
                test_bytes = b"raw character-device observations\r\x00\n"
                os.write(master, test_bytes)
                output = directory / "serial.bin"
                outcome = subprocess.run([sys.executable, str(RUNNER.with_name("acquire.py")), "capture-stream",
                                          "--device", os.ttyname(slave), "--output", str(output), "--seconds", "0.1"],
                                         capture_output=True, text=True, timeout=10)
                assert outcome.returncode == 0, outcome.stderr
                assert output.read_bytes() == test_bytes
            finally:
                os.close(slave)
                os.close(master)
        (directory / "compiled" / "timing_report.json").write_text("{}", encoding="utf-8")
        rejected(setup, "SHA-256 mismatch")
        print("Compiled HIL fixture verified for nine scenarios, with ten additional rejection paths")


def self_test():
    with tempfile.TemporaryDirectory(prefix="xlink-hil-selftest-") as temp:
        directory = Path(temp)
        plan, rows = make_fixture(directory)
        manifest = directory / "manifest.json"
        report = directory / "report.json"
        rejections = 0

        def run(spec, once, expected=None, fixture=True, output=report, sort=True):
            nonlocal rejections
            spec["capture"]["events"] = write_events(directory, once, sort)
            manifest.write_bytes(json_bytes(spec))
            command = [sys.executable, str(RUNNER), str(manifest), "--evidence",
                       str(directory), "--output", str(output)]
            if fixture:
                command.append("--fixture")
            process = subprocess.run(command, capture_output=True, text=True, timeout=10)
            if expected is None:
                assert process.returncode == 0, process.stderr
            else:
                assert process.returncode != 0 and expected in process.stderr, process
                rejections += 1
            return process

        run(plan, rows)
        good = report.read_bytes()
        observed = json.loads(good)
        assert observed["mode"] == "fixture" and observed["result"] == "fixture-verified"
        assert len(observed["scenarios"]) == 6
        assert observed["scenarios"]["expired"]["trials"]["1"]["source_age_upper_us"] == 5000
        assert observed["scenarios"]["protected"]["trials"]["1"]["resumed_counter"] == 8
        assert observed["resources"]["leaf"]["regions"]["sram"]["unallocated_bytes"] == 55
        run(plan, rows, "fixture evidence", fixture=False)
        run(plan, rows, "cannot overwrite", output=directory / "instrument.txt")
        run(plan, rows, "capture order or range", sort=False)
        run(plan, [row for row in rows if row[:2] != ("control", "2")], "missing recorded trials")

        def change(name, trial, event, **fields):
            index = {key: COLUMNS.index(key) for key in fields}
            copy_rows = list(rows)
            selected = [i for i, row in enumerate(rows)
                        if tuple(row[i] for i in (0, 1, 3)) == (name, trial, event)]
            assert len(selected) == 1
            item = list(rows[selected[0]])
            for key, value in fields.items():
                item[index[key]] = value
            copy_rows[selected[0]] = tuple(item)
            return copy_rows

        run(plan, change("control", "1", "adopt", time_us=5096), "source-age upper bound 5000")
        run(plan, change("expired", "1", "expire", time_us=9995), "source-age upper bound 4999")
        run(plan, change("failover", "1", "response", value="wrong-output"), "physical response differs")
        run(plan, change("failover", "1", "detected", time_us=10297), "detection_us: upper bound 301")
        run(plan, change("shutdown", "1", "release", time_us=12324), "overlap at the declared clock precision")
        repeated = next(row for row in rows if row[:2] == ("shutdown", "1") and row[3] == "release")
        run(plan, [*rows, repeated], "event order or multiplicity")
        run(plan, change("commission", "1", "cached_reply", value="wrong-response"), "reply or cached result changed")
        run(plan, change("protected", "1", "restore_floor", value="7"), "RX reopen can admit")
        repeated_leases = [(name, "2", time_us, event, board, value)
                           for name, _, time_us, event, board, value in rows if name == "protected"]
        run(plan, [*rows, *repeated_leases], "overlapping durable reservations")
        changed = copy.deepcopy(plan)
        changed["boards"][0]["regions"][0]["stacks"][0]["additional_irq_bytes"] = 19
        run(changed, rows, "stack 129 exceeds reserve 128")
        changed["boards"][0]["regions"][0]["stacks"][0]["additional_irq_bytes"] = 12
        changed["boards"][0]["regions"][0]["application_reserved_bytes"] = 184
        run(changed, rows, "required SRAM 513 exceeds 512")
        changed = copy.deepcopy(plan)
        changed["boards"][0]["elf_machine"] = 40
        run(changed, rows, "firmware ELF architecture differs")
        (directory / "instrument.txt").write_text("changed", encoding="utf-8")
        run(plan, rows, "SHA-256 mismatch")
        assert report.read_bytes() == good
        print(f"HIL fixture verified with {rejections} rejection paths and preserved report on failure")
    check_next()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--write-fixture", type=Path)
    args = parser.parse_args()
    if args.write_fixture:
        target = args.write_fixture
        if target.exists() and (not target.is_dir() or any(target.iterdir())):
            sys.exit("fixture directory must be new or empty")
        plan, _ = make_fixture(target)
        manifest = target / "manifest.json"
        manifest.write_bytes(json_bytes(plan))
        print(manifest)
    else:
        self_test()
