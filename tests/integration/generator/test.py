#!/usr/bin/env python3
"""Rebuild the generated SDK assembly, exercise admission and verify Studio format."""
import argparse
from copy import deepcopy
import json
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]
EXAMPLE = ROOT / "examples/generated"
CONFIG = ROOT / "tools/config/xlink_config.py"
SCHEMA = ROOT / "tools/schema/xlink_schema.py"
sys.path.insert(0, str(ROOT / "tools/schema"))
from xlink_schema import read_document


def command(*args, **options):
    return subprocess.run(args, check=True, text=True, capture_output=True, timeout=50, **options).stdout.strip()


def compiler():
    return shlex.split(os.environ.get("CC", "cc"))


def build_roles(output, app, executable):
    cc = compiler()
    options = ["-std=c11", "-Wall", "-Wextra", "-Werror", "-Wpedantic", "-Wshadow", "-Wconversion",
               "-I", ROOT / "include", "-I", output]
    object_paths = []
    for role in ("controller", "console"):
        target = output.parent / f"{role}.o"
        definitions = [f"-DXLINK_CONFIG_ROLE=XLINK_CONFIG_ROLE_{role}"]
        if role == "console":
            definitions += ["-Dxlink_generated_config=console_config",
                            "-Dxlink_generated_flows=console_flows",
                            "-Dxlink_generated_flow_count=console_flow_count"]
        command(*cc, *options, *definitions, "-c", output / "xlink_config.c", "-o", target)
        object_paths.append(target)
    parts = ("runtime/runtime.c", "runtime/kernel.c", "messaging/port.c", "messaging/delivery.c",
             "messaging/stream.c", "codec/canonical/record.c", "codec/compact/sample.c")
    executable = output.parent / executable
    command(*cc, *options, app, output / "xlink_schema.c", *object_paths,
            *(ROOT / "src" / part for part in parts), "-o", executable)
    return executable


def invalid(source, scratch, label, expected):
    src = scratch / f"{label}.json"
    output = scratch / f"{label}-products"
    src.write_text(json.dumps(source), encoding="utf-8")
    result = subprocess.run([sys.executable, CONFIG, src, "--output", output],
                            text=True, capture_output=True, timeout=50)
    assert result.returncode != 0 and expected in result.stderr and not output.exists(), (label, result.stderr)


def bindings(model, scratch):
    """Admit the same flow over actual SDK geometry for both additional media."""
    for kind in ("udp", "uart"):
        plan = deepcopy(model)
        for owner in plan["runtimes"]:
            owner["capabilities"].append(kind)
        link = plan["links"][0]
        link["kind"] = kind
        hop = plan["flows"][1]["path"][0]
        del hop["can_id"], hop["compact"]
        if kind == "uart":
            del link["unit_us"]
            link["baud"] = 1_000_000
            link["lower_unit_us"] = 2010
            link["committed"] = 0
        source = scratch / f"{kind}.json"
        source.write_text(json.dumps(plan), encoding="utf-8")
        out = scratch / kind
        command(sys.executable, CONFIG, source, "--output", out)
        wire = json.loads((out / "manifest.json").read_bytes())["flows"][1]["path"][0]
        assert wire["units"] == 1 and wire["record_bytes"] == 51
        assert wire["wire_bytes"] == (111 if kind == "uart" else 51), wire


def all_widths(scratch):
    schema = {"format": 1, "schemas": [{"name": "numbers", "id": 6, "version": 1, "fields": [
        {"name": "tiny", "type": "i8"}, {"name": "signed32", "type": "i32"},
        {"name": "large", "type": "i64"}, {"name": "array16", "type": "u16", "count": 2},
        {"name": "wide", "type": "u64"}]}]}
    source = scratch / "widths.json"
    source.write_text(json.dumps(schema), encoding="utf-8")
    output = scratch / "width-codecs"
    command(sys.executable, SCHEMA, source, "--output", output)
    executable = scratch / "widths"
    command(*compiler(), "-std=c11", "-Wall", "-Werror", "-Wpedantic", "-Wconversion",
            "-I", ROOT / "include", "-I", output, Path(__file__).with_name("widths.c"),
            output / "xlink_schema.c", "-o", executable)
    command(executable)


def generated_stream(source, scratch):
    plan = deepcopy(source)
    plan["runtimes"] = [
        {**owner, "capabilities": ["udp"], "capacity": {**owner["capacity"], "streams": 1}}
        for owner in plan["runtimes"]]
    plan["nodes"] = [plan["nodes"][i] for i in (0, 2)]
    for node in plan["nodes"]:
        node["endpoints"] = [{"name": "stream", "id": 99, "publish": ["velocity"],
                              "receive": ["velocity"]}]
    plan["links"] = [{**plan["links"][0], "name": "stream_link", "kind": "udp"}]
    plan["flows"] = [
        {"name": "upload", "id": 1, "kind": "stream", "schema": "velocity",
         "source": "planner.stream", "target": "monitor.stream", "traffic": "background",
         "path": [{"link": "stream_link", "to": "console"}],
         "period_us": 100000, "deadline_us": 20000, "dispatch_us": 100,
         "feedback": "credit", "stream": {"id": 3, "total": 4, "window": 4, "initial_credit": 4,
                   "retry_us": 10000, "idle_us": 50000, "residence_us": 5000, "history_us": 55000,
                   "max_attempts": 2, "write": "example_write", "finish": "example_finish"}},
        {"name": "credit", "id": 2, "kind": "stream_feedback", "source": "monitor.stream",
         "target": "planner.stream", "traffic": "background",
         "path": [{"link": "stream_link", "to": "controller"}],
         "period_us": 100000, "deadline_us": 20000, "dispatch_us": 100},
    ]
    path, output = scratch / "stream.json", scratch / "stream"
    path.write_text(json.dumps(plan), encoding="utf-8")
    command(sys.executable, CONFIG, path, "--output", output)
    assert not (output / "studio.json").exists()
    command(build_roles(output, Path(__file__).with_name("stream.c"), "stream_demo"))


def two_hops(source, scratch):
    plan = deepcopy(source)
    relay = deepcopy(plan["runtimes"][0])
    relay.update(name="relay", device="relay_board", capabilities=["router", "udp"])
    plan["runtimes"].append(relay)
    for owner in plan["runtimes"][:2]:
        owner["capabilities"].append("udp")
    plan["nodes"].append({"name": "relay_status", "id": 259, "runtime": "relay",
                          "generation": 19, "endpoints": []})
    template = plan["links"][0]
    for i, role in enumerate(("controller", "console")):
        plan["links"].append({**template, "id": 3 + i, "name": f"relay_{role}", "kind": "udp",
                              "runtimes": ["relay", role]})
    flow = plan["flows"][1]
    flow["path"] = [{"link": "relay_controller", "to": "relay"},
                    {"link": "relay_console", "to": "console"}]
    path, output = scratch / "routes.json", scratch / "routes"
    path.write_text(json.dumps(plan), encoding="utf-8")
    command(sys.executable, CONFIG, path, "--output", output)
    hop = json.loads((output / "manifest.json").read_bytes())["flows"][1]
    assert [p["to"] for p in hop["path"]] == ["relay", "console"] and hop["bound_us"] == 1340
    command(*compiler(), "-std=c11", "-pedantic-errors", "-I", ROOT / "include", "-I", output,
            "-DXLINK_CONFIG_ROLE=XLINK_CONFIG_ROLE_relay", "-c", output / "xlink_config.c",
            "-o", scratch / "relay.o")
    plan["runtimes"][-1]["capabilities"].remove("router")
    invalid(plan, scratch, "nonrouter", "transit requires a router")


def contract(options, work):
    data = read_document(EXAMPLE / "deployment.yaml")
    del data["schema_file"]
    data["schemas"] = read_document(EXAMPLE / "schemas.yaml")["schemas"]
    first, second = work / "one", work / "two"
    command(sys.executable, CONFIG, EXAMPLE / "deployment.yaml", "--output", first)
    json_path = work / "deployment.json"
    json_path.write_text(json.dumps(data), encoding="utf-8")
    command(sys.executable, CONFIG, json_path, "--output", second)
    assert {x.name: x.read_bytes() for x in first.iterdir()} == {x.name: x.read_bytes() for x in second.iterdir()}
    schema_dest = work / "schema"
    command(sys.executable, SCHEMA, EXAMPLE / "schemas.yaml", "--output", schema_dest)
    assert (first / "xlink_schema.c").read_bytes() == (schema_dest / "xlink_schema.c").read_bytes()
    assert (first / "xlink_schema.h").read_bytes() == (schema_dest / "xlink_schema.h").read_bytes()
    document = json.loads((first / "manifest.json").read_bytes())
    assert document["studio"]["omitted_flows"] == ["local_speed"]
    assert document["flows"][1]["bound_us"] == 920
    assert document["flows"][2]["path"][0]["record_bytes"] == 71
    assert document["flows"][3]["path"][0]["record_bytes"] == 74
    assert json.loads((first / "resource_report.json").read_bytes())["evidence"] == "conditional_model"
    assert json.loads((first / "manifest.schema.json").read_bytes())["properties"]["format"]["const"] == 1
    assert sorted(x.name for x in first.iterdir()) == [
        "manifest.json", "manifest.schema.json", "resource_report.json", "studio.json",
        "xlink_config.c", "xlink_config.h", "xlink_schema.c", "xlink_schema.h"]
    assert command(build_roles(first, EXAMPLE / "main.c", "generated_demo")) == (
        "generated runtime: local+remote samples=2; RPC writes=1; completions=1")
    bindings(data, work)
    two_hops(data, work)
    generated_stream(data, work)
    all_widths(work)
    for label, expected, change in (
        ("address", "node address already owned", lambda d: d["nodes"][1].update(id=257)),
        ("can", "conflicting CAN ID", lambda d: d["flows"][3]["path"][0].update(can_id=0x10000201)),
        ("schema", "same Schema", lambda d: d["nodes"][2]["endpoints"][0].update(receive=["setting"])),
        ("mtu", "exceeds config_fd capacity", lambda d: d["links"][1].update(max_record=70)),
        ("trust", "preauthorized adjacency", lambda d: d["links"][0].update(trusted=False)),
        ("protection", "security providers", lambda d: d["flows"][1].update(requires="end-to-end")),
        ("backpressure", "pending reservation", lambda d: d["runtimes"][0]["capacity"].update(pending=0)),
        ("deadline", "reaches its deadline", lambda d: d["flows"][1].update(deadline_us=500)),
        ("feedback", "matching kind", lambda d: d["flows"][2].update(feedback="display_speed")),
        ("history", "history requires", lambda d: (
            d["flows"][2].update(burst=2), d["flows"][3].update(burst=2), d["flows"][2]["reliable"].update(history=1))),
        ("retry", "overlap", lambda d: d["flows"][2]["reliable"].update(retry_us=1)),
        ("arrival-jitter", "history requires", lambda d: (
            d["flows"][2].update(period_us=51000, deadline_us=50000),
            d["flows"][3].update(period_us=51000), d["flows"][2]["reliable"].update(history=1))),
        ("unknown-fifo", "unknown FIFO", lambda d: [d["links"][0].pop(k) for k in
                                                    ("other_us", "committed", "lower_unit_us", "carry_in_us")]),
    ):
        plan = deepcopy(data)
        change(plan)
        invalid(plan, work, label, expected)
    bad = work / "duplicate.yaml"
    bad.write_text("format: 1\nformat: 1\n", encoding="utf-8")
    result = subprocess.run([sys.executable, CONFIG, bad, "--output", work / "invalid"],
                            capture_output=True, text=True, timeout=20)
    assert result.returncode != 0 and "duplicate" in result.stderr and not (work / "invalid").exists()
    if options.studio:
        result = json.loads(command(options.studio, "validate", "--project", first / "studio.json"))
        assert result == {"flows": 1, "revision": "generated_robot", "services": 1}
        frame = json.loads(command(options.studio, "inspect", "--project", first / "studio.json",
                                   "--interface-id", "1", "--can-id", "0x08000123", "--data", "0403020185ff2d00"))
        assert frame["detail"]["flow"] == 70002
        assert [row["raw"] for row in frame["detail"]["fields"]] == [-123, 45]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--studio", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="xlink-generator-test-") as temp:
        contract(args, Path(temp))
    print("Generated Canonical and Compact configuration, schema codecs, admission, and manifest passed.")


if __name__ == "__main__":
    main()
