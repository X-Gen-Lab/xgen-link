"""Render the deployable roles and evidence bundle for one normalized Fabric IR."""

from hashlib import sha256
import json
from pathlib import Path

from render import json_text, render

ROLE_FILES = ("xlink_config.c", "xlink_config.h", "xlink_schema.c", "xlink_schema.h")
PLANNING_CONDITIONS = (
    "Timed bounds apply to the stated owner dispatch, WCET, wake, clock, traffic shaping "
    "and driver model. Only the consumer can attest application adoption.",
    "A role uses one scenario until affected traffic is closed and the old bindings drain, "
    "verify final access, and fence. Unproven retirement holds the affected Flows closed.",
    "Scenario storage is statically reserved, including the additional shared, control, "
    "diagnostic and recovery pools. Target placement, stack, ABI, and physical timing need "
    "separate evidence.",
    "Retries and replacement bindings retain the original operation identity and absolute expiry.",
)
REPORTS = ("resource", "timing", "admission", "topology", "fault-domains", "trust")
MODEL_TABLES = ("boards", "devices", "runtimes", "nodes", "schemas", "links", "flows")


def canonical_json(document):
    return json.dumps(document, ensure_ascii=False, allow_nan=False, sort_keys=True,
                      separators=(",", ":")) + "\n"


def digest(document):
    return sha256(document.encode("utf-8")).hexdigest()


def read_rendered(rendered, path):
    return json.loads(rendered[path])


def summarize(model, rendered, contract):
    flow_rows = {entry["name"]: entry
                 for entry in read_rendered(rendered, "manifest.json")["flows"]}
    admission = {}
    trust = {}
    for flow in model["flows"].values():
        key = flow["name"]
        timing = flow.get("timing", {})
        admission[key] = {
            "id": flow["id"], "kind": flow["kind"],
            "result": "conditional" if flow["deadline_us"] else "best_effort",
            "deadline_us": flow["deadline_us"], "lifetime_us": flow["lifetime_us"],
            "bound_us": flow["bound_us"], "feedback": flow.get("feedback"),
            "path": flow_rows[key]["path"], "executor": timing.get("executor", []),
        }
        trust[key] = {
            "requires": flow["requires"], "source_clock": flow["source_clock"],
            "links": [{"name": hop["link"], "trusted": model["links"][hop["link"]]["trusted"],
                       "generation": model["links"][hop["link"]]["generation"]}
                      for hop in flow["path"]],
        }
    resource = read_rendered(rendered, "resource_report.json")
    for device, regions in resource["devices"].items():
        for key, row in regions.items():
            row["fabric_reserved_bytes"] = contract["extra_ram_reservations"][device][key][
                "fabric_reserved_bytes"]
    qualifier = read_rendered(rendered, "qualification_plan.json")
    return {
        "resource": resource,
        "timing": read_rendered(rendered, "timing_report.json"),
        "admission": admission,
        "topology": read_rendered(rendered, "topology.json"),
        "trust": trust,
        "qualification": qualifier["hil"],
    }


def role_identity(identity, scenario):
    digest_bytes = ", ".join(f"0x{x:02x}U" for x in bytes.fromhex(identity["system_ir_sha256"]))
    return "\n".join([
        "/**", " * \\file            xlink_fabric_plan.h",
        " * \\brief           Generated deployment provenance of this role assembly",
        " * \\author          X-Gen Lab", " */",
        "#ifndef XLINK_GENERATED_FABRIC_PLAN_H", "#define XLINK_GENERATED_FABRIC_PLAN_H",
        "", "#include <stdint.h>", "",
        f"#define XLINK_FABRIC_DEPLOYMENT_REVISION UINT64_C({identity['revision']})",
        f'#define XLINK_FABRIC_SCENARIO "{scenario}"',
        f'#define XLINK_FABRIC_SYSTEM_IR_SHA256 "{identity["system_ir_sha256"]}"',
        "#define XLINK_FABRIC_SYSTEM_IR_DIGEST_BYTES { " + digest_bytes + " }",
        '#define XLINK_FABRIC_BOARD_OBSERVATION(commit, role) "XLinkHIL1:" commit ":" \\',
        '    XLINK_FABRIC_SYSTEM_IR_SHA256 ":" XLINK_FABRIC_SCENARIO ":" role',
        "", "#endif", "",
    ])


def role_artifacts(files, rendered, scenarios, identity):
    for key, scenario in scenarios.items():
        prefix = "" if key == "primary" else scenario["role_directory"] + "/"
        for filename in ROLE_FILES:
            files[prefix + filename] = rendered[key][filename]
        header = prefix + "xlink_config.h"
        files[header] = files[header].replace("#include <stdint.h>",
                                              '#include <stdint.h>\n#include "xlink_fabric_plan.h"', 1)
        files[prefix + "xlink_fabric_plan.h"] = role_identity(identity, key)
        if "abi_report.json" in rendered[key]:
            local = read_rendered(rendered[key], "abi_report.json")
            files[prefix + "abi_report.json"] = json_text({**local, **identity, "scenario": key})


def reports(files, scenarios, contract, identity):
    primary = scenarios["primary"]
    common = {"format": 3, **identity, "evidence": "conditional_model",
              "conditions": list(PLANNING_CONDITIONS)}
    report = {
        "resource": {**common, **{k: primary["resource"][k] for k in ("runtimes", "links", "devices", "bounds_us")},
                     "pools": contract["resource_pools"],
                     "scenarios": {key: row["resource"] for key, row in scenarios.items()}},
        "timing": {**common, "cpu": primary["timing"]["cpu"], "flows": primary["timing"]["flows"],
                   "scenarios": {key: row["timing"] for key, row in scenarios.items()}},
        "admission": {**common, "flows": primary["admission"],
                      "scenarios": {key: row["admission"] for key, row in scenarios.items()}},
        "topology": {**common, **{k: primary["topology"][k] for k in ("devices", "links", "paths")},
                     "scenarios": {key: {**row["topology"], "routes": row["routes"], "role_directory":
                                          row["role_directory"]} for key, row in scenarios.items()}},
        "fault-domains": {**common, "domains": contract["fault_domains"], "closure": contract["fault_closure"],
                          "primary": contract["primary_footprints"],
                          "scenarios": {key: {"flows": row.get("common_causes", {}),
                                              "shared_group_fault_domains": row.get("shared_group_fault_domains", []),
                                              "shared_group_resources": row.get("shared_group_resources", [])}
                                        for key, row in scenarios.items()}},
        "trust": {**common, "authority": contract["authority"], "flows": primary["trust"],
                  "scenarios": {key: row["trust"] for key, row in scenarios.items()}},
    }
    for key in REPORTS:
        files[f"reports/{key}.json"] = json_text(report[key])


def qualification(files, scenarios, identity):
    primary = scenarios["primary"]
    files["qualification/plan.json"] = json_text({
        "format": 3, **identity, "soak": {"required_seconds": 259200},
        "hil": primary["qualification"],
        "scenarios": {key: {"role_directory": row["role_directory"], "routes": row["routes"],
                            "flows": row["qualification"]["flows"]}
                      for key, row in scenarios.items()},
    })
    files["qualification/evidence-requirements.json"] = json_text({
        "format": 3, **identity, "gates": {
            "target_layout": {"required": True, "evidence": "linked_images_and_memory_map"},
            "software": {"required": True, "evidence": "candidate_bound_native_models_and_fault_tests"},
            "reproducible": {"required": True, "evidence": "independent_rebuild_with_artifact_digests"},
            "soak": {"required": True, "required_seconds": 259200, "same_process": True},
            "physical_hil": {"required": True, "evidence": "candidate_bound_acquisition_and_adoption"},
        },
    })


def render_fabric(models, scenario_specs, contract, check):
    rendered = {key: render(model) for key, model in models.items()}
    flash = {row["owner"]: row["capacity"] for row in contract["resource_pools"].values()
             if row["kind"] == "flash"}
    for key, products in rendered.items():
        check(key, products, models[key], flash)
    base = models["primary"]
    primary = read_rendered(rendered["primary"], "manifest.json")
    tables = {key: primary[key] for key in MODEL_TABLES}
    scenarios = {key: {**scenario, **summarize(models[key], rendered[key], contract)}
                 for key, scenario in scenario_specs.items()}
    ir = {
        "format": 3, "compiler_contract": 1, "name": base["name"], "revision": contract["revision"],
        "authority": contract["authority"], "conditions": list(PLANNING_CONDITIONS),
        "fabric": contract, "scenarios": scenarios, **tables,
    }
    files = {"system-ir.json": canonical_json(ir)}
    ir_digest = digest(files["system-ir.json"])
    identity = {"name": ir["name"], "revision": ir["revision"], "system_ir_sha256": ir_digest}
    role_artifacts(files, rendered, scenarios, identity)
    reports(files, scenarios, contract, identity)
    qualification(files, scenarios, identity)
    if "studio.json" in rendered["primary"]:
        files["studio-can.json"] = rendered["primary"]["studio.json"]
    files["studio.json"] = json_text({
        "format": 3, **identity, "manifest": "manifest.json",
        "reports": {f"reports/{key}.json": digest(files[f"reports/{key}.json"]) for key in REPORTS},
        "can_projection": None if "studio-can.json" not in files else {
            "path": "studio-can.json", "sha256": digest(files["studio-can.json"]),
            "omitted_flows": primary["studio"]["omitted_flows"],
        },
        "runtime_trace": {"schema": "xlink.fabric-trace-view", "format": 1,
                          "consumer": "tools/diagnostics/fabric_trace.py"},
    })
    files["manifest.schema.json"] = Path(__file__).with_name("manifest3.schema.json").read_text(encoding="utf-8")
    files["manifest.json"] = json_text({
        "format": 3, "source_format": 3, **identity, "authority": ir["authority"], **tables,
        "fabric": contract, "roles": sorted(base["runtimes"]),
        "scenarios": scenario_specs,
        "studio": {"path": "studio.json", "sha256": digest(files["studio.json"]),
                   "omitted_flows": primary["studio"]["omitted_flows"]},
        "artifacts": {path: digest(content) for path, content in files.items()},
    })
    files["deployment.lock"] = json_text({
        "format": 1, "deployment": identity["name"], "revision": identity["revision"],
        "system_ir_sha256": ir_digest, "files": {path: digest(content) for path, content in files.items()},
    })
    return files
