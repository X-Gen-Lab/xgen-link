#!/usr/bin/env python3
"""Inspect captures emitted by the C SDK and exercise acquisition boundaries."""

import argparse
from hashlib import sha256
import json
from pathlib import Path
import subprocess
import sys
import tempfile

TOOL = Path(__file__).resolve().parents[2] / "tools/diagnostics/fabric_trace.py"


def write_json(path, value):
    path.write_text(json.dumps(value, sort_keys=True), encoding="utf-8")
    return sha256(path.read_bytes()).hexdigest()


def manifest_fixture(directory):
    ir = write_json(directory / "system-ir.json",
                    {"format": 3, "name": "trace_fixture", "revision": 17})
    (directory / "reports").mkdir()
    topology = write_json(directory / "reports/topology.json",
                          {"format": 3, "name": "trace_fixture", "revision": 17,
                           "system_ir_sha256": ir, "scenarios": {
                              "primary": {"paths": {"display_speed": [{"link": "drive_can"}]}},
                              "recovery": {"paths": {"display_speed": [{"link": "backup_uart"}]}}}})
    manifest = directory / "manifest.json"
    digest = write_json(manifest, {
        "format": 3, "name": "trace_fixture", "revision": 17, "system_ir_sha256": ir,
        "artifacts": {"reports/topology.json": topology},
        "nodes": [{"domain": 1, "id": 258, "generation": 9},
                  {"domain": 1, "id": 513, "generation": 11}],
        "links": [{"id": 1, "name": "drive_can", "generation": 11},
                  {"id": 2, "name": "backup_uart", "generation": 7}],
        "flows": [{"id": 70002, "name": "display_speed", "kind": "sample",
                   "path": [{"link": "drive_can"}], "source": [1, 258, 65, 9],
                   "target": [1, 513, 81, 11]}]})
    return manifest, digest


def capture_entry(path):
    return {"path": path.name, "sha256": sha256(path.read_bytes()).hexdigest()}


def inspect(manifest, bundle, output):
    args = [sys.executable, TOOL, manifest, bundle, "--output", output]
    return subprocess.run(args, text=True, capture_output=True, timeout=15)


def exercise(binary, directory, manifest):
    synthetic = manifest is None
    if synthetic:
        manifest, digest = manifest_fixture(directory)
    else:
        digest = sha256(manifest.read_bytes()).hexdigest()
    driver, app = directory / "driver.xlfx", directory / "application.xlfx"
    subprocess.run([binary.resolve(), driver, app, digest], check=True, timeout=10)
    driver_data, app_data = driver.read_bytes(), app.read_bytes()
    bundle, output = directory / "bundle.json", directory / "trace-view.json"
    acquisition = {
        "schema": "xlink.fabric-acquisition", "format": 1, "manifest_sha256": digest,
        "producers": [
            {"id": 123, "boot_incarnation": 3, "domain_generation": 6, "origin": [1, 258, 9],
             "clock_domain": 10, "role": "driver", "firmware_sha256": "ab" + "00" * 31,
             "captures": [capture_entry(driver)], "clock_mapping": {
                 "reference": "reference-boot-1", "from_local_us": 100, "until_local_us": 103,
                 "offset_min_us": 0, "offset_max_us": 1}},
            {"id": 321, "boot_incarnation": 4, "domain_generation": 8, "origin": [1, 513, 11],
             "clock_domain": 20, "role": "application", "firmware_sha256": "cd" + "00" * 31,
             "captures": [capture_entry(app)], "clock_mapping": {
                 "reference": "reference-boot-1", "from_local_us": 11, "until_local_us": 12,
                 "offset_min_us": 93, "offset_max_us": 95}}]}
    write_json(bundle, acquisition)

    def passing():
        result = inspect(manifest, bundle, output)
        assert result.returncode == 0, result.stderr
        return json.loads(output.read_bytes())

    def reject(message):
        before = output.read_bytes()
        result = inspect(manifest, bundle, output)
        assert result.returncode != 0 and message in result.stderr, result.stderr
        assert output.read_bytes() == before

    view = passing()
    assert view["schema"] == "xlink.fabric-trace-view"
    assert view["revision"] == json.loads(manifest.read_bytes())["revision"]
    assert view["manifest_sha256"] == digest and view["capture_incomplete"]
    assert view["producers"][0]["counters"] == {
        "captured": 4, "dropped": 1, "attempted": 5, "high_water": 4, "capacity": 4,
        "pending_at_last_export": 4, "exported_records": 4, "missing_captured_records": 0}
    events = view["events"]
    assert [row["stage"] for row in events] == [
        "submitted", "driver_completed", "resource_peak", "faulted", "adopted", "completed"]
    assert not events[1]["recorded_final_use"] and not events[1]["recorded_business_completion"]
    assert events[2]["resource_peak"] == {"pool": 2, "peak": 3, "capacity": 4}
    assert events[3]["detail"] == 8
    assert events[4]["recorded_final_use"] and events[5]["recorded_business_completion"]
    assert events[4]["predecessor"] == [123, 3, 6, 2] and events[4]["predecessor_status"] == "recorded"
    assert events[4]["clock_interval_us"] is None and events[4]["predecessor_latency_us"] is None
    assert events[5]["predecessor_latency_us"] == {
        "earliest_us": 4, "latest_us": 4, "basis": "producer_clock"}

    app_mapping = acquisition["producers"][1]["clock_mapping"]
    app_mapping["until_local_us"] = 16
    write_json(bundle, acquisition)
    converted = passing()["events"]
    assert converted[4]["clock_interval_us"] == {
        "reference": "reference-boot-1", "earliest_us": 105, "latest_us": 107}
    assert converted[4]["predecessor_latency_us"] == {
        "earliest_us": 2, "latest_us": 5, "basis": "reference-boot-1"}
    assert converted[5]["clock_interval_us"] is None

    app_mapping.update(offset_min_us=79, offset_max_us=80)
    write_json(bundle, acquisition)
    reject("contradicts the clock intervals")
    app_mapping.update(offset_min_us=93, offset_max_us=95)

    driver_info = acquisition["producers"][0]
    omitted = driver_info["captures"].pop()
    write_json(bundle, acquisition)
    view = passing()
    assert view["producers"][0]["counters"] is None and view["capture_incomplete"]
    assert [row["predecessor_status"] for row in view["events"]] == ["missing_capture", "recorded"]
    driver_info["captures"].append(omitted)

    driver_info["role"] = "application"
    write_json(bundle, acquisition)
    reject("identity, authority or firmware")
    driver_info["role"] = "driver"

    driver_file = driver_info["captures"][0]
    bad = bytearray(driver_data)
    bad[140 + 70] = 4  # A driver cannot report adoption for the application.
    driver.write_bytes(bad)
    driver_file.update(capture_entry(driver))
    write_json(bundle, acquisition)
    reject("evidence must come from the target")

    bad = bytearray(driver_data)
    bad[140 + 112 + 16] ^= 1  # Different operation serial with a known predecessor.
    driver.write_bytes(bad)
    driver_file.update(capture_entry(driver))
    write_json(bundle, acquisition)
    reject("causal edge links different operations")

    bad = bytearray(driver_data)
    bad[140 + 80:140 + 84] = (321).to_bytes(4, "little")
    for offset, number in ((88, 4), (96, 8), (104, 1)):
        bad[140 + offset:140 + offset + 8] = number.to_bytes(8, "little")
    driver.write_bytes(bad)
    driver_file.update(capture_entry(driver))
    app_mapping["until_local_us"] = 12
    write_json(bundle, acquisition)
    reject("causal dependency cycle")

    driver.write_bytes(driver_data)
    driver_file.update(capture_entry(driver))
    acquisition["producers"].append(driver_info)
    write_json(bundle, acquisition)
    reject("duplicate producer activation")
    acquisition["producers"].pop()

    write_json(bundle, acquisition)
    assert passing()["events"][4]["recorded_final_use"]
    if synthetic:
        backup = bytearray(driver_data)
        for record in range(2):
            origin = 140 + record * 112
            backup[origin + 8:origin + 16] = (7).to_bytes(8, "little")
            backup[origin + 68:origin + 70] = (2).to_bytes(2, "little")
        driver.write_bytes(backup)
        driver_file.update(capture_entry(driver))
        write_json(bundle, acquisition)
        events = passing()["events"]
        assert events[1]["matches_deployment"] and events[1]["link_id"] == 2
        assert events[4]["predecessor_latency_us"] is None

        topology = directory / "reports/topology.json"
        topology.write_bytes(topology.read_bytes() + b"\n")
        reject("topology.json digest differs")
        assert driver.read_bytes() == backup

    assert app.read_bytes() == app_data


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path, help="compiled C contract executable")
    parser.add_argument("--manifest", type=Path, help="compiler output for deployment_fabric.yaml")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="xlink-fabric-evidence-") as temporary:
        exercise(args.capture, Path(temporary), args.manifest)
    print("Fabric capture preserves operation identity, producer authority, causal order and uncertainty")


if __name__ == "__main__":
    main()
