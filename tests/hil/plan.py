"""Bind physical acquisition to the exact compiler-generated qualification plan."""

from hashlib import sha256
from itertools import product
import json
from pathlib import Path
import re
import subprocess
import sys

ARTIFACTS = ("manifest.json", "resource_report.json", "timing_report.json", "topology.json")
PLAN = "qualification_plan.json"
FABRIC_PLAN = "qualification/plan.json"
ROOT = Path(__file__).resolve().parents[2]
MCU_MACHINES = {40, 83, 105, 243}  # ARM, AVR, MSP430, RISC-V
FLOW_TYPES = {"control": "sample", "overload": "sample", "rpc": "request"}
ELF_ARCHITECTURES = {"x86_64": 62, "aarch64": 183, "avr": 83, "msp430": 105, "riscv32": 243, "riscv64": 243}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def checksum(path):
    fingerprint = sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(65536), b""):
            fingerprint.update(chunk)
    return fingerprint.hexdigest()


def plan_path(manifest):
    version = manifest["format"]
    require(type(version) is int and version in (2, 3), "unsupported compiled deployment format")
    return FABRIC_PLAN if version == 3 else PLAN


def machine_for(architecture):
    if architecture.startswith("arm_cortex_"):
        return 40
    if architecture.startswith(("attiny", "atmega")):
        return 83
    return ELF_ARCHITECTURES.get(architecture)


def load_fabric(directory, manifest, read, verify):
    verifier = ROOT / "tools/config/verify_deployment.py"
    try:
        subprocess.run([sys.executable, verifier, directory], capture_output=True, text=True,
                       check=True, timeout=60)
    except subprocess.CalledProcessError as error:
        raise ValueError(f"Fabric compiled bundle verification failed: {error.stderr.strip()}") from error
    except subprocess.TimeoutExpired as error:
        raise ValueError("Fabric compiled bundle verification timed out") from error
    config = read(directory / FABRIC_PLAN)
    lock = read(directory / "deployment.lock")
    require(type(config["format"]) is int and config["format"] == 3 and
            config["name"] == manifest["name"] == lock["deployment"] and
            config["revision"] == manifest["revision"] == lock["revision"] and
            config["system_ir_sha256"] == manifest["system_ir_sha256"] == lock["system_ir_sha256"],
            "Fabric plan belongs to a different deployment")
    topology = read(directory / "reports/topology.json")
    files = {**lock["files"], "deployment.lock": checksum(directory / "deployment.lock")}
    if verify:
        for name, expected in files.items():
            verify(directory / name, expected)
    return {**config, "deployment": config["name"], "paths": topology["scenarios"]}, files


def load(directory, read=None, verify=None):
    directory = directory.resolve(strict=True)
    if read is None:
        read = lambda path: json.loads(path.read_text(encoding="utf-8"))
    manifest = read(directory / "manifest.json")
    if plan_path(manifest) == FABRIC_PLAN:
        config, files = load_fabric(directory, manifest, read, verify)
    else:
        config = read(directory / PLAN)
        require(type(config["format"]) is int and config["format"] == 1,
                "unsupported qualification plan format")
        files = {}
        for name in ARTIFACTS:
            path = directory / name
            expected = config[f"{Path(name).stem}_sha256"]
            if verify:
                verify(path, expected)
            require(re.fullmatch(r"[0-9a-f]{64}", expected) and checksum(path) == expected,
                    f"changed compiled artifact {name}")
            report_name = manifest["name"] if name == "manifest.json" else read(path)["deployment"]
            require(report_name == config["deployment"], "compiler reports belong to different deployments")
            files[name] = expected
    expected_devices = config["hil"]["devices"]
    require(isinstance(expected_devices, list) and len(expected_devices) == len(set(expected_devices)) and
            set(expected_devices) == manifest["devices"].keys(), "qualification device inventory differs")
    require(type(config["soak"]["required_seconds"]) is int and config["soak"]["required_seconds"] >= 259200,
            "qualification plan requires at least 72 hours")
    return config, manifest, files


def fabric_switches(config):
    primary = config["paths"]["primary"]["paths"]
    eligible = set()
    for alternative in config["paths"].values():
        for flow in alternative["routes"]:
            before = {hop["link"] for hop in primary[flow]}
            after = {hop["link"] for hop in alternative["paths"][flow]}
            eligible.update(product(before - after, after - before))
    return eligible


def physical_acquisition(config, manifest, capture, boards, available_kinds):
    hil = config["hil"]
    required = hil["required_kinds"]
    require(isinstance(required, list) and required and len(required) == len(set(required)) and
            set(required) <= available_kinds, "qualification plan has unknown or duplicate scenario kinds")
    require(capture["deployment"] == config["deployment"], "capture deployment differs from the compiled plan")
    require(hil["devices"] and set(hil["devices"]) == boards.keys(),
            "acquisition must cover every compiled device")

    required_families = hil["min_physical_mcu_families"]
    require(type(required_families) is int and required_families >= 2,
            "qualification requires at least two physical MCU families")
    families = set()
    for name, board in boards.items():
        selection = manifest["devices"][name]["board"]
        require(board["compiled_board"] == selection, f"{name}: board does not match the compiled deployment")
        model = manifest["boards"][selection]
        if manifest["format"] == 3:
            require(board["elf_machine"] == machine_for(model["architecture"]),
                    f"{name}: ELF machine differs from the compiled target architecture")
        require(board["clock_hz"] == model["cpu"]["clock_hz"] and
                board["flash_capacity_bytes"] <= model["flash_bytes"],
                f"{name}: measured clock or flash budget differs from the compiled board")
        installed = {region["name"]: region for region in board["regions"]}
        require(installed.keys() == model["regions"].keys() and
                all(installed[k]["capacity_bytes"] <= region["capacity_bytes"]
                    for k, region in model["regions"].items()),
                f"{name}: region inventory or capacity differs from the compiled board")
        for region_name, region in installed.items():
            domains = [runtime.get("executor", runtime.get("publisher_budget"))
                       for runtime in manifest.get("runtimes", []) if runtime["device"] == name]
            owners = [domain["storage"] for domain in domains if domain and domain["region"] == region_name]
            reserve = {"application_bytes": region["application_reserved_bytes"], "margin_bytes": region["margin_bytes"],
                       "stack_bytes": sum(stack["reserved_bytes"] for stack in region["stacks"])}
            require(all(value >= sum(owner[key] for owner in owners) for key, value in reserve.items()),
                    f"{name}/{region_name}: physical reservations are smaller than the admitted model")
        if board["elf_machine"] in MCU_MACHINES and board.get("mcu_family"):
            families.add(board["mcu_family"].lower())
    require(len(families) >= required_families, "missing physical MCU families")

    observed = {scenario["kind"] for scenario in capture["scenarios"]}
    require(set(required) <= observed, f"missing required scenario kinds {sorted(set(required) - observed)}")
    if "control" in required:
        require({scenario["result"] for scenario in capture["scenarios"] if scenario["kind"] == "control"}
                == {"adopt", "expire"}, "control qualification requires both adoption and expiry")
    manifest_flows = {flow["name"]: flow for flow in manifest["flows"]}
    manifest_links = {link["name"]: link["kind"] for link in manifest["links"]}
    fabric = manifest["format"] == 3
    switches = fabric_switches(config) if fabric else set()
    for scenario in capture["scenarios"]:
        kind = scenario["kind"]
        if kind == "bus-off":
            require(manifest_links.get(scenario["link"]) in {"can_classic", "can_fd"},
                    f"{scenario['id']}: bus-off needs a compiled CAN link")
        elif kind == "link":
            require({scenario["primary"], scenario["backup"]} <= manifest_links.keys(),
                    f"{scenario['id']}: test must use compiled primary and backup links")
            if fabric:
                pair = (scenario["primary"], scenario["backup"])
                require(pair in switches, f"{scenario['id']}: links are not a planned Fabric path switch")
        elif kind == "overload":
            require(scenario["link"] in manifest_links, f"{scenario['id']}: unknown overload link")
        if kind in FLOW_TYPES:
            name = scenario["flow"]
            require(name in hil["flows"] and name in manifest_flows and
                    manifest_flows[name]["kind"] == FLOW_TYPES[kind],
                    f"{scenario['id']}: unknown or incompatible Flow {name!r}")
            flow = hil["flows"][name]
            require(flow["deadline_us"] and scenario["deadline_us"] <= flow["deadline_us"],
                    f"{scenario['id']}: deadline is looser than the compiled Flow")
            if kind != "rpc":
                require(flow["lifetime_us"] and scenario["lifespan_us"] <= flow["lifetime_us"],
                        f"{scenario['id']}: lifespan is looser than the compiled Flow")
    return sorted(families)
