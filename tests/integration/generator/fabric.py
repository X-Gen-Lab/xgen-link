#!/usr/bin/env python3
"""Exercise compiled Fabric roles, admission failures and independent bundle checks."""

from copy import deepcopy
from hashlib import sha256
import json
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

from test import CONFIG, EXAMPLE, ROOT, SCHEMA, command, compiler, invalid, read_document

VERIFY = ROOT / "tools/config/verify_deployment.py"


def products(directory):
    return {path.relative_to(directory).as_posix(): path.read_bytes()
            for path in directory.rglob("*") if path.is_file()}


def document(path):
    return json.loads(path.read_bytes())


def derive_can_bounds(directory):
    timing = document(directory / "reports/timing.json")["scenarios"]
    # Independent fixture arithmetic counts wire occupancy. Unfragmented
    # speed and segmented RPC use separate contention domains. In one RPC
    # arbitration the fixture permits two phase-shifted response operations
    # with two attempts each. Each response takes two frames.
    protected_sample = 160 + 160 + 100
    for scenario, unit_us in (("primary", 220), ("backup", 240)):
        no_higher_priority = 2 * (unit_us + unit_us) + 100
        higher_priority_response = 2 * 2 * 2 * unit_us
        request = 2 * (unit_us + unit_us + higher_priority_response) + 100
        flows = timing[scenario]["flows"]
        assert flows["display_speed"]["links_us"] == [protected_sample]
        assert flows["set_limit"]["links_us"] == [request]
        assert flows["set_limit_reply"]["links_us"] == [no_higher_priority]
        assert flows["display_speed"]["bound_us"] < 5000


def manifest_contract(directory):
    manifest = document(directory / "manifest.json")
    lock = document(directory / "deployment.lock")
    ir = directory / "system-ir.json"
    assert lock["system_ir_sha256"] == manifest["system_ir_sha256"] == sha256(ir.read_bytes()).hexdigest()
    assert manifest["format"] == manifest["source_format"] == 3
    assert manifest["roles"] == ["console", "controller"]
    assert manifest["scenarios"]["backup"]["routes"] == ["set_limit", "set_limit_reply"]
    assert manifest["scenarios"]["backup"]["shared_group_fault_domains"] == []
    assert manifest["scenarios"]["backup"]["common_causes"]["set_limit"]["shared_endpoint_fault_domains"]
    assert manifest["fabric"]["extra_ram_reservations"]["linux_console"]["sram"]["fabric_reserved_bytes"] == 2048
    assert manifest["fabric"]["resource_pools"]["controller_classic"]["owner"] == "controller"
    topology = document(directory / "reports/topology.json")
    assert topology["paths"]["set_limit"][0]["link"] == "config_fd"
    assert topology["scenarios"]["backup"]["paths"]["set_limit_reply"][0]["link"] == "config_backup_fd"
    for role in (directory, directory / "roles/backup"):
        abi = document(role / "abi_report.json")
        assert abi["evidence"] == "compiled_abi_assertions"
        assert set(abi["objects_sha256"]) == {"controller", "console"}
        assert all(row["linked_image"] == "pending" for row in abi["flash"].values())
    assert json.loads(command(sys.executable, VERIFY, directory))["result"] == "verified"


def rejection(model, directory, cc):
    def pool(plan, key):
        return next(row for row in plan["fabric"]["resource_pools"] if row["name"] == key)

    def co_locate(plan):
        plan["runtimes"][1]["device"] = "motion_board"
        plan["devices"].pop()
        del plan["fabric"]["devices"]["linux_console"]

    def exchange_links(plan):
        plan["flows"][-1]["path"][0]["link"] = "config_backup_fd"
        plan["fabric"]["failovers"][0]["routes"][-1]["path"][0]["link"] = "config_fd"

    def overlap_diagnostics(plan):
        medium = pool(plan, "drive_medium")
        medium["capacity"] = 2
        medium["claims"].append({"owner": "console", "purpose": "diagnostics", "amount": 1})

    def undercount_driver(plan):
        plan["links"][1]["committed"] = 2
        next(row for row in plan["boards"][0]["drivers"] if row["name"] == "fd")["max_committed"] = 2

    for label, error, edit in (
        ("unknown-fault", "unknown reference 'unmodeled'",
         lambda p: p["fabric"]["links"]["config_backup_fd"].update(fault_domains=["unmodeled"])),
        ("fault-cycle", "dependency cycle", lambda p: p["fabric"]["fault_domains"][0].update(depends_on=["motion_device"])),
        ("half-rpc", "must fail over together", lambda p: p["fabric"]["failovers"][0]["routes"].pop()),
        ("same-fault", "shares mandatory path faults/resources",
         lambda p: p["fabric"]["links"]["config_backup_fd"].update(fault_domains=["config_bus"])),
        ("feedback-common-fault", "group including reverse paths shares mandatory", exchange_links),
        ("shared-driver", "same device driver is bound",
         lambda p: p["links"][2]["drivers"].update(controller="fd")),
        ("driver-reserve", "reserves fewer entries", undercount_driver),
        ("untimed-backup", "unknown FIFO", lambda p: [p["links"][2].pop(k) for k in
                                                     ("committed", "lower_unit_us", "carry_in_us", "other_us")]),
        ("missed-backup", "production admission refused",
         lambda p: p["links"][2].update(unit_us=6000, lower_unit_us=6000)),
        ("source-jitter", "complete path reaches its deadline",
         lambda p: p["flows"][1].update(jitter_us=4000)),
        ("control-reserve", "exceed unprotected capacity",
         lambda p: pool(p, "drive_medium")["claims"][0].update(purpose="background")),
        ("diagnostic-isolation", "diagnostic reservations require an isolated pool", overlap_diagnostics),
        ("region-overdraw", "shared RAM reservations",
         lambda p: pool(p, "diagnostic_ring").update(capacity=25000)),
        ("flash-overdraw", "exceeds board capacity",
         lambda p: pool(p, "controller_flash").update(capacity=524288)),
        ("flash-no-identity", "Flash cannot hold the 32-byte deployment identity",
         lambda p: pool(p, "controller_flash").update(capacity=31)),
        ("duplicate-domain", "duplicate domain ID", co_locate),
        ("weak-admission-clock", "mapped arrival envelope requires",
         lambda p: p["runtimes"][1]["execution"]["tasks"][2].update(burst=4)),
    ):
        candidate = deepcopy(model)
        edit(candidate)
        invalid(candidate, directory, label, error)
    candidate = deepcopy(model)
    pool(candidate, "controller_flash")["capacity"] = 32
    invalid(candidate, directory, "flash-no-role", "Flash cannot hold the required role root",
            "--target-cc", f"controller={cc}")


def determinism(model, directory, expected, cc):
    other = deepcopy(model)
    for key in ("boards", "devices", "runtimes", "nodes", "schemas", "links", "flows"):
        other[key].reverse()
    for row in other["boards"]:
        row["drivers"].reverse()
    for row in other["nodes"]:
        row["endpoints"].reverse()
    for row in other["links"]:
        row["runtimes"].reverse()
    for key in ("resource_pools", "services", "fault_domains"):
        other["fabric"][key].reverse()
    other["fabric"]["failovers"][0]["routes"].reverse()
    path = directory / "unordered.json"
    path.write_text(json.dumps(other), encoding="utf-8")
    output = directory / "unordered"
    command(sys.executable, CONFIG, path, "--output", output, "--target-cc", f"controller={cc}",
            "--target-cc", f"console={cc}")
    assert products(expected) == products(output)


def independent_rejection(directory):
    path = directory / "reports/timing.json"
    manifest_path = directory / "manifest.json"
    lock_path = directory / "deployment.lock"
    before = document(path)
    before["scenarios"]["primary"]["flows"]["display_speed"]["links_us"][0] -= 10
    path.write_text(json.dumps(before), encoding="utf-8")
    rejected = subprocess.run([sys.executable, VERIFY, directory], capture_output=True, text=True, timeout=30)
    assert rejected.returncode and "digest mismatch" in rejected.stderr
    # Rebind an altered report to the file inventories, while leaving the
    # canonical IR intact, to verify that hashing alone is insufficient.
    manifest = document(manifest_path)
    lock = document(lock_path)
    manifest["artifacts"]["reports/timing.json"] = sha256(path.read_bytes()).hexdigest()
    manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
    lock["files"]["reports/timing.json"] = sha256(path.read_bytes()).hexdigest()
    lock["files"]["manifest.json"] = sha256(manifest_path.read_bytes()).hexdigest()
    studio_path = directory / "studio.json"
    studio = document(studio_path)
    studio["reports"]["reports/timing.json"] = sha256(path.read_bytes()).hexdigest()
    studio_path.write_text(json.dumps(studio), encoding="utf-8")
    studio_digest = sha256(studio_path.read_bytes()).hexdigest()
    manifest["artifacts"]["studio.json"] = manifest["studio"]["sha256"] = lock["files"]["studio.json"] = studio_digest
    manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
    lock["files"]["manifest.json"] = sha256(manifest_path.read_bytes()).hexdigest()
    lock_path.write_text(json.dumps(lock), encoding="utf-8")
    rejected = subprocess.run([sys.executable, VERIFY, directory], capture_output=True, text=True, timeout=30)
    assert rejected.returncode and "timing differs from IR" in rejected.stderr


def mixed_tiers(directory, cc):
    model = read_document(EXAMPLE / "deployment_mixed.yaml")
    model["schemas"] = read_document(EXAMPLE / model.pop("schema_file"))["schemas"]
    model["boards"] = read_document(EXAMPLE / model.pop("board_file"))["boards"]
    model["format"] = 3
    model["fabric"] = {
        "revision": 1, "authority": "fleet_operator",
        "fault_domains": [{"name": "leaf_fault", "kind": "device", "depends_on": []},
                          {"name": "console_fault", "kind": "device", "depends_on": []},
                          {"name": "can_fault", "kind": "link", "depends_on": []}],
        "devices": {"linux_console": ["console_fault"], "tiny_leaf": ["leaf_fault"]},
        "execution_domains": {role: {"id": 1, "fault_domains": []} for role in ("console", "leaf")},
        "links": {"leaf_can": {"fault_domains": ["can_fault"], "medium": "wire",
                               "drivers": {"console": "console_can", "leaf": "leaf_can"}}},
        "resource_pools": [
            {"name": key, "kind": kind, "owner": role, "capacity": 1, "reserve": 0,
             "claims": [{"owner": role, "purpose": "background", "amount": 1}]}
            for key, kind, role in (("wire", "bus", "console"), ("console_can", "driver", "console"),
                                    ("leaf_can", "driver", "leaf"))],
        "failovers": [],
    }
    path, compiled = directory / "micro-plan.json", directory / "micro-roles"
    path.write_text(json.dumps(model), encoding="utf-8")
    command(sys.executable, CONFIG, path, "--output", compiled, "--target-cc", f"console={cc}")
    command(sys.executable, VERIFY, compiled)
    manifest = document(compiled / "manifest.json")
    assert manifest["runtimes"][1]["role"] == "compact_publisher"
    assert manifest["flows"][0]["path"][0]["record_bytes"] == 8
    assert set(document(compiled / "abi_report.json")["objects_sha256"]) == {"console"}
    model["schemas"][0]["fields"][0]["max"] = 1000
    invalid(model, directory, "narrow-compact", "Compact requires the original raw velocity")


def schema_contract(model, directory, cc):
    source = deepcopy(model)
    types = source["schemas"]
    setting = next(item for item in types if item["name"] == "setting")
    setting["fields"][0].update(min=8, max=1024, unit="A", scale={"numerator": 2, "denominator": 8})
    upgraded = deepcopy(setting)
    upgraded.update(name="setting_v2", version=2)
    upgraded["fields"][0].update(max=4096, scale={"numerator": 1, "denominator": 4})
    types.extend([upgraded, {"name": "limits", "id": 10, "version": 1, "fields": [
        {"name": "exact", "type": "i64", "min": -(1 << 63), "max": -(1 << 63)},
        {"name": "pair", "type": "u16", "count": 2, "min": 5, "max": 10},
    ]}])
    source["fabric"]["schema_compatibility"] = [{"producer": "setting", "consumer": "setting_v2"}]
    source["flows"][1]["jitter_us"] = 600
    catalogue = directory / "schema-contract.json"
    catalogue.write_text(json.dumps({"format": 2, "schemas": sorted(types, key=lambda row: row["name"])}),
                         encoding="utf-8")
    input_path = directory / "service-schema-source.json"
    input_path.write_text(json.dumps({**{k: v for k, v in source.items() if k != "schemas"},
                                      "schema_file": catalogue.name}), encoding="utf-8")
    output = directory / "service-schema-output"
    command(sys.executable, CONFIG, input_path, "--output", output, "--target-cc", f"controller={cc}")
    command(sys.executable, VERIFY, output)
    contract = document(output / "manifest.json")["fabric"]
    assert contract["schema_compatibility"] == [{"producer": "setting", "consumer": "setting_v2",
                                                  "compatible_bytes": True}]
    assert contract["services"]["console_settings"]["endpoint_contracts"]["config"]["publish"] == ["setting"]
    assert "set_limit" in document(output / "studio.json")["can_projection"]["omitted_flows"]
    assert not document(output / "studio-can.json")["services"]
    timing = document(output / "reports/timing.json")["flows"]["display_speed"]
    assert timing["source_jitter_us"] == 600
    amounts = [timing["dispatch_us"], timing["clock_error_us"], *timing["links_us"],
               *(task["bound_us"] for task in timing["executor"])]
    assert timing["bound_us"] == 600 + sum(amounts)

    standalone = directory / "standalone-schema-output"
    command(sys.executable, SCHEMA, catalogue, "--output", standalone)
    for filename in ("xlink_schema.c", "xlink_schema.h"):
        assert (standalone / filename).read_bytes() == (output / filename).read_bytes()
    executable = directory / "schema-contract"
    command(*compiler(), "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wpedantic", "-Wshadow", "-Wconversion",
            "-I", ROOT / "include", "-I", output, Path(__file__).with_name("fabric_schema.c"),
            output / "xlink_schema.c", "-o", executable)
    command(executable)

    incompatible = deepcopy(source)
    incompatible["fabric"]["schema_compatibility"][0] = {"producer": "setting_v2", "consumer": "setting"}
    invalid(incompatible, directory, "schema-unsafe-narrowing", "exceeds consumer range")
    upgraded["fields"][0]["scale"]["denominator"] = 5
    invalid(source, directory, "schema-scale-change", "changes its layout, unit or scale")
    setting["fields"][0]["min"] = -1
    invalid(source, directory, "schema-raw-overflow", ".min: expected integer")


def main():
    source = EXAMPLE / "deployment_fabric.yaml"
    cc = shlex.join(compiler())
    model = read_document(source)
    model["schemas"] = read_document(EXAMPLE / model.pop("schema_file"))["schemas"]
    with tempfile.TemporaryDirectory(prefix="xlink-fabric-test-") as temporary:
        work = Path(temporary)
        compiled = work / "compiler"
        command(sys.executable, CONFIG, source, "--output", compiled, "--target-cc", f"console={cc}",
                "--target-cc", f"controller={cc}")
        manifest_contract(compiled)
        derive_can_bounds(compiled)
        determinism(model, work, compiled, cc)
        rejection(model, work, cc)
        independent_rejection(compiled)
        mixed_tiers(work, cc)
        schema_contract(model, work, cc)
    print("Fabric format 3: independent primary/backup budgets, published bundle, fault and resource rejections verified.")


if __name__ == "__main__":
    main()
