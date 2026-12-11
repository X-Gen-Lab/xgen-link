#!/usr/bin/env python3
"""Rebuild the generated SDK assembly, exercise admission and verify Studio format."""
import argparse
from copy import deepcopy
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]
EXAMPLE = ROOT / "examples/generated"
CONFIG = ROOT / "tools/config/xlink_config.py"
SCHEMA = ROOT / "tools/schema/xlink_schema.py"
SYSTEM_PARTS = ("runtime/system.c", "runtime/executor.c", "runtime/system_runtime.c", "runtime/runtime.c",
                "runtime/kernel.c", "runtime/partition.c", "messaging/port.c", "messaging/delivery.c",
                "messaging/stream.c", "codec/canonical/record.c", "codec/compact/sample.c")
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


def invalid(source, scratch, label, expected, *options):
    src = scratch / f"{label}.json"
    output = scratch / f"{label}-products"
    src.write_text(json.dumps(source), encoding="utf-8")
    result = subprocess.run([sys.executable, CONFIG, src, "--output", output, *options],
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


def system_contract(scratch):
    source = EXAMPLE / "deployment_v4.yaml"
    out = scratch / "system"
    cc = shlex.join(compiler())
    command(sys.executable, CONFIG, source, "--output", out,
            "--target-cc", f"controller={cc}", "--target-cc", f"console={cc}")
    manifest = json.loads((out / "manifest.json").read_bytes())
    timing = json.loads((out / "timing_report.json").read_bytes())
    resource = json.loads((out / "resource_report.json").read_bytes())
    qualification = json.loads((out / "qualification_plan.json").read_bytes())
    topology = json.loads((out / "topology.json").read_bytes())
    assert (manifest["format"], manifest["source_format"], manifest["name"]) == (2, 2, "generated_system")
    assert manifest["studio"]["sha256"] == sha256((out / "studio.json").read_bytes()).hexdigest()
    for key in ("manifest", "resource_report", "timing_report", "topology"):
        assert qualification[key + "_sha256"] == sha256((out / (key + ".json")).read_bytes()).hexdigest()
    assert qualification["hil"]["required_kinds"] == ["control", "link", "ownership", "rpc", "security",
                                                     "bus-off", "reboot", "overload"]
    assert qualification["soak"]["required_seconds"] == 72 * 3600
    assert resource["runtimes"]["controller"]["class_records"]["realtime"] == {"rx_records": 1, "tx_records": 1}
    assert topology["paths"]["display_speed"] == [{"link": "drive_can", "from": "controller", "to": "console"}]
    bound = timing["flows"]["display_speed"]
    assert 5000 > bound["bound_us"] == (sum(s["bound_us"] for s in bound["executor"]) +
                                        sum(bound["links_us"]) + bound["clock_error_us"] + bound["dispatch_us"])
    assert timing["cpu"]["motion_board"]["reserved_fraction"][0] > 0
    abi = json.loads((out / "abi_report.json").read_bytes())
    assert abi["evidence"] == "compiled_abi_assertions" and set(abi["objects_sha256"]) == {"controller", "console"}

    executable = scratch / "generated-system"
    command(*compiler(), "-std=c11", "-Werror", "-Wall", "-Wextra", "-Wpedantic", "-Wshadow", "-Wconversion",
            "-I", ROOT / "include", "-I", out, EXAMPLE / "system.c", out / "xlink_config.c", out / "xlink_schema.c",
            *(ROOT / "src" / part for part in SYSTEM_PARTS), "-o", executable)
    assert command(executable) == "generated system: adopted=1 work=1 stopped"

    data = read_document(source)
    del data["schema_file"], data["board_file"]
    data["schemas"] = read_document(EXAMPLE / "schemas.yaml")["schemas"]
    data["boards"] = read_document(EXAMPLE / "boards.yaml")["boards"]
    for label, diagnostic, change, options in (
        ("device", "unknown reference 'unknown'", lambda d: d["devices"][1].update(board="unknown"), ()),
        ("fifo", "commit more frames", lambda d: d["boards"][0]["drivers"][0].update(max_committed=2), ()),
        ("driver-order", "driver queue order is unbounded",
         lambda d: d["boards"][0]["drivers"][0].update(ordering="unknown"), ()),
        ("driver-unit", "service is slower", lambda d: d["boards"][0]["drivers"][0].update(minimum_unit_us=200), ()),
        ("overload", "exhausts the processor", lambda d: d["runtimes"][0]["execution"]["tasks"][0].update(burst=255), ()),
        ("cpu-blocking", "production CPU admission refused",
         lambda d: d["boards"][0]["cpu"].update(external_blocking_us=2000), ()),
        ("priority-reserve", "control work has no independent poll reserve",
         lambda d: d["runtimes"][0]["execution"]["reserve"].update(cpu_us=0), ()),
        ("steady-rate", "mapped steady release rate exceeds executor token refill",
         lambda d: d["runtimes"][1]["execution"]["tasks"][1].update(period_us=20000, burst=3), ()),
        ("partition", "realtime needs 1 tx_records",
         lambda d: d["runtimes"][0]["execution"]["class_records"]["realtime"].update(tx_records=0), ()),
        ("board-ram", "RAM region is overcommitted",
         lambda d: d["runtimes"][0]["execution"]["storage"].update(stack_bytes=32768), ()),
        ("board-payload", "payload bytes exceed the board reservation",
         lambda d: d["runtimes"][0]["execution"]["storage"].update(payload_bytes=4), ()),
        ("target-abi", "target pointer ABI", lambda d: d["boards"][0]["abi"].update(pointer_bits=32),
         ("--target-cc", f"controller={cc}")),
        ("target-slots", "generated slots_bytes exceeds its reservation",
         lambda d: d["runtimes"][0]["execution"]["storage"].update(slots_bytes=1),
         ("--target-cc", f"controller={cc}")),
        ("wrong-unit", "cannot service this Flow stage",
         lambda d: d["runtimes"][1]["execution"]["tasks"][1]["job"].update(binding="local_speed"), ()),
    ):
        model = deepcopy(data)
        change(model)
        invalid(model, scratch, label, diagnostic, *options)
    system_media(data, scratch)


def mixed_contract(scratch, avr):
    source = EXAMPLE / "deployment_mixed.yaml"
    model = read_document(source)
    del model["schema_file"], model["board_file"]
    model["boards"] = read_document(EXAMPLE / "boards.yaml")["boards"]
    model["schemas"] = read_document(EXAMPLE / "schemas.yaml")["schemas"]
    out = scratch / "mixed"
    cc = shlex.join(compiler())
    target = ("--target-cc", "leaf=avr-gcc -mmcu=attiny85") if avr else ()
    command(sys.executable, CONFIG, source, "--target-cc", f"console={cc}", *target, "--output", out)
    manifest = json.loads((out / "manifest.json").read_bytes())
    timing = json.loads((out / "timing_report.json").read_bytes())
    resource = json.loads((out / "resource_report.json").read_bytes())
    assert manifest["runtimes"][1]["publisher"]["flow"] == "leaf_speed"
    assert manifest["runtimes"][1]["role"] == "compact_publisher" and "executor" not in manifest["runtimes"][1]
    assert timing["cpu"]["tiny_leaf"]["reserved_fraction"] == [3, 1000]
    assert timing["flows"]["leaf_speed"]["bound_us"] is None
    assert resource["devices"]["tiny_leaf"]["sram"] == {"capacity_bytes": 512, "reserved_bytes": 480}
    assert resource["runtimes"]["leaf"]["class_records"]["background"] == {"rx_records": 0, "tx_records": 1}

    # Keep a native owner/shape regression on builders without an AVR toolchain.
    native = deepcopy(model)
    native["boards"][1]["abi"] = native["boards"][0]["abi"]
    native["runtimes"][1]["execution"]["storage"].update(state_bytes=64)
    native_input, native_out = scratch / "mixed-native.json", scratch / "mixed-native"
    native_input.write_text(json.dumps(native), encoding="utf-8")
    command(sys.executable, CONFIG, native_input, "--target-cc", f"leaf={cc}", "--output", native_out)
    role = "-DXLINK_CONFIG_ROLE=XLINK_CONFIG_ROLE_leaf"
    publisher = ROOT / "src/bindings/can/publisher.c"
    dependencies = command(*compiler(), "-MM", "-I", ROOT / "include", "-I", out, role, out / "xlink_config.c")
    assert "runtime/" not in dependencies and "xlink/xlink.h" not in dependencies
    leaf = scratch / "mixed-leaf-native"
    command(*compiler(), "-std=c11", "-Werror", "-Wall", "-Wextra", "-Wpedantic", "-Wconversion", "-I",
            ROOT / "include", "-I", native_out, role, EXAMPLE / "micro.c", native_out / "xlink_config.c",
            publisher, "-o", leaf)
    command(leaf)

    expected = bytes.fromhex("0403020185ff2d00")
    capture = scratch / "mixed-leaf.bin"
    if avr:
        mixed_avr(out, scratch, role, publisher, capture, expected)
    else:
        capture.write_bytes(expected)
    receiver = scratch / "mixed-receiver"
    command(*compiler(), "-std=c11", "-Werror", "-Wall", "-Wextra", "-Wpedantic", "-Wconversion", "-I",
            ROOT / "include", "-I", out, Path(__file__).with_name("mixed_receive.c"), out / "xlink_config.c",
            out / "xlink_schema.c", *(ROOT / "src" / part for part in SYSTEM_PARTS), "-o", receiver)
    assert command(receiver, capture) == "generated mixed: Compact sample adopted"
    for label, message, change in (
        ("micro-generic", "one fixed CAN source", lambda d: d["runtimes"][1]["capabilities"].append("router")),
        ("micro-queue", "one driver COPY mailbox", lambda d: d["runtimes"][1]["capacity"].update(tx_records=2)),
        ("micro-noncompact", "untimed trusted Compact SAMPLE", lambda d: d["flows"][0]["path"][0].update(compact=False)),
        ("micro-geometry", "cannot carry the binding", lambda d: d["boards"][1]["drivers"][0].update(max_record=7)),
        ("micro-processor", "exhausts the processor", lambda d: d["runtimes"][1]["execution"].update(wcet_us=100000)),
    ):
        rejected = deepcopy(model)
        change(rejected)
        invalid(rejected, scratch, label, message)


def mixed_avr(out, scratch, role, publisher, capture, expected):
    leaf = scratch / "mixed-leaf.elf"
    support = ROOT / "tools/support/firmware"
    command("avr-gcc", "-mmcu=attiny85", "-std=c11", "-Os", "-ffunction-sections", "-fdata-sections",
            "-Werror", "-Wall", "-Wextra", "-pedantic-errors", "-I", ROOT / "include", "-I", out, role,
            EXAMPLE / "micro.c", out / "xlink_config.c", publisher, "-Wl,--gc-sections", "-o", leaf)
    names = {line.split()[-1] for line in command("avr-nm", "--defined-only", leaf).splitlines() if line}
    assert {name for name in names if name.startswith("xlink_")} == {
        "xlink_generated_publisher", "xlink_transport_compact_publish"}
    for stem in ("avr_capture", "avr_stack"):
        command(*compiler(), "-std=c11", "-O2", support / f"{stem}.c", "-lsimavr", "-o", scratch / stem)
    command(scratch / "avr_capture", leaf, "attiny85", "s_mailbox", "8", capture)
    assert capture.read_bytes() == expected
    observed = command(scratch / "avr_stack", leaf, "attiny85")
    stack = int(re.search(r"observed=(\d+) bytes", observed)[1])
    text, initialized, bss = (int(n) for n in command("avr-size", leaf).splitlines()[1].split()[:3])
    assert text + initialized <= 8192 and initialized + bss <= 56 and stack <= 128
    print(f"Generated ATtiny85: flash={text + initialized}, static={initialized + bss}, observed stack={stack} B")


def system_media(data, scratch):
    for kind, wire in (("spi", 102), ("rs485", 111), ("ipc", 51)):
        model = deepcopy(data)
        link = model["links"][0]
        link.update(kind=kind, drivers={"controller": "record_link", "console": "record_link"})
        caps = model["boards"][0]["drivers"][0]
        caps.update(name="record_link", kind=kind, minimum_unit_us=1,
                    max_committed=1)
        for owner in model["runtimes"]:
            owner["capabilities"].append(kind)
        if kind in ("spi", "rs485"):
            del link["unit_us"]
            link.update(baud=2000000, lower_unit_us=1100)
        if kind == "rs485":
            link["turnaround_us"] = 25
        if kind == "ipc":
            model["runtimes"][1]["device"] = "motion_board"
            model["devices"].pop()
        hop = model["flows"][1]["path"][0]
        del hop["can_id"], hop["compact"]
        path, out = scratch / f"strict-{kind}.json", scratch / f"strict-{kind}"
        path.write_text(json.dumps(model), encoding="utf-8")
        command(sys.executable, CONFIG, path, "--output", out)
        result = json.loads((out / "manifest.json").read_bytes())["flows"][1]
        assert result["path"][0]["wire_bytes"] == wire and result["bound_us"] < 5000
        if kind == "rs485":
            model["links"][0]["turnaround_us"] = 99
            invalid(model, scratch, "turnaround", "driver and turnaround overhead exceeds")
        if kind == "ipc":
            model["devices"].append({"name": "linux_console", "board": "host_contract"})
            model["runtimes"][1]["device"] = "linux_console"
            invalid(model, scratch, "cross-device-ipc", "shared-memory IPC endpoints must use one device ABI")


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
    assert document["format"] == 2 and document["source_format"] == 1
    assert json.loads((first / "manifest.schema.json").read_bytes())["properties"]["format"]["const"] == 2
    assert sorted(x.name for x in first.iterdir()) == [
        "manifest.json", "manifest.schema.json", "qualification_plan.json", "resource_report.json", "studio.json",
        "timing_report.json", "topology.json",
        "xlink_config.c", "xlink_config.h", "xlink_schema.c", "xlink_schema.h"]
    assert command(build_roles(first, EXAMPLE / "main.c", "generated_demo")) == (
        "generated runtime: local+remote samples=2; RPC writes=1; completions=1")
    bindings(data, work)
    two_hops(data, work)
    generated_stream(data, work)
    all_widths(work)
    system_contract(work)
    mixed_contract(work, options.avr)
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
    parser.add_argument("--avr", action="store_true", help="execute the mixed Micro image with avr-gcc and libsimavr")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="xlink-generator-test-") as temp:
        contract(args, Path(temp))
    print("Generated Canonical and Compact configuration, schema codecs, admission, and manifest passed.")


if __name__ == "__main__":
    main()
