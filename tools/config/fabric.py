"""Resolve format-3 topology and re-admit every declared routing scenario."""

from copy import deepcopy
from hashlib import sha256

from model import LIMIT, catalog_rows, load, names, ref
from xlink_schema import fields, flag, integer, items, name, require, unique

FAULT_KINDS = (
    "node", "execution", "device", "reset", "power", "link", "driver", "memory", "trust",
)
BYTE_POOLS = ("flash", "ram", "workspace", "stack", "payload", "journal", "diagnostic")
COUNT_POOLS = ("queue", "transaction", "history", "driver", "dma", "irq", "bus")
PURPOSES = ("control", "transaction", "background", "diagnostics", "recovery")
IR_DIGEST_BYTES = sha256().digest_size


def rows_by_name(rows, label):
    checked = {}
    for row in items(rows, label):
        require(isinstance(row, dict) and "name" in row, label, "expected a named object")
        key = name(row["name"], label)
        unique(checked, key, row, label)
    return {key: checked[key] for key in sorted(checked)}


def canonical_source(source, directory):
    source = deepcopy(source)
    source["format"] = 2
    for key in ("schemas", "boards"):
        source[key] = catalog_rows(source, directory, key, (1, 2) if key == "schemas" else (1,))
        source.pop(key[:-1] + "_file", None)
    for key in ("boards", "devices", "runtimes", "nodes", "schemas", "links", "flows"):
        source[key] = list(rows_by_name(source.get(key, []), key).values())
    for board in source["boards"]:
        for key in ("regions", "drivers"):
            if key in board:
                board[key] = list(rows_by_name(board[key], key).values())
    for node in source["nodes"]:
        if "endpoints" in node:
            node["endpoints"] = list(rows_by_name(node["endpoints"], "endpoints").values())
        for endpoint in node.get("endpoints", []):
            for direction in ("publish", "receive"):
                if direction in endpoint:
                    endpoint[direction] = sorted(names(endpoint[direction], direction))
    for link in source["links"]:
        if "runtimes" in link:
            link["runtimes"] = sorted(names(link["runtimes"], "link.runtimes"))
    for owner in source["runtimes"]:
        if "capabilities" in owner:
            owner["capabilities"] = sorted(names(owner["capabilities"], "runtime.capabilities"))
        execution = owner.get("execution")
        # Stage order expresses dependencies. Task order is a scheduling
        # tiebreaker. Schema field order specifies wire layout.
        if isinstance(execution, dict) and "tasks" in execution:
            for task in items(execution["tasks"], "runtime.tasks"):
                if isinstance(task, dict) and "flags" in task:
                    task["flags"] = sorted(names(task["flags"], "task.flags"))
    return source


def fault_catalog(rows):
    domains = rows_by_name(rows, "fault domains")
    closure = {}
    pending = set()
    for key, row in domains.items():
        label = f"fault domain {key}"
        fields(row, ("name", "kind", "depends_on"), (), label)
        require(row["kind"] in FAULT_KINDS, label, "unsupported fault kind")
        row["depends_on"] = sorted(names(row["depends_on"], label))
        for dependency in row["depends_on"]:
            ref(domains, dependency, label)

    def resolve(key):
        require(key not in pending, f"fault domain {key}", "dependency cycle")
        if key not in closure:
            pending.add(key)
            closure[key] = {key} | set().union(*(resolve(x) for x in domains[key]["depends_on"]))
            pending.remove(key)
        return closure[key]

    for key in domains:
        resolve(key)
    return domains, closure


def faults(values, closure, where, *, required=True):
    selected = names(values, where)
    require(not required or selected, where, "at least one fault domain is required")
    for key in selected:
        ref(closure, key, where)
    return sorted(selected)


def deployment_domains(extra, model, closure):
    devices = fields(extra["devices"], model["devices"], (), "fabric.devices")
    devices = {key: faults(values, closure, f"device {key}") for key, values in devices.items()}
    mapping = fields(extra["execution_domains"], model["runtimes"], (), "fabric.execution_domains")
    domains, declared = {}, set()
    for key, row in mapping.items():
        label = f"execution domain of {key}"
        fields(row, ("id", "fault_domains"), (), label)
        ident = integer(row["id"], 1, 65535, label)
        device = model["runtimes"][key]["device"]
        require((device, ident) not in declared, label, "duplicate domain ID on this device")
        declared.add((device, ident))
        domains[key] = {"id": ident, "device": device,
                        "fault_domains": faults(row["fault_domains"], closure, label, required=False)}
    return devices, domains


def resource_pools(rows, model):
    pools = {}
    runtime_devices = {key: r["device"] for key, r in model["runtimes"].items()}
    require(not (runtime_devices.keys() & model["devices"].keys()), "fabric resources",
            "device and runtime resource owner names must be distinct")
    owners = {**{key: key for key in model["devices"]}, **runtime_devices}
    flash_devices = set()
    # Every product image carries at least the binary SHA-256 of its System IR.
    for device, facts in model["devices"].items():
        board = model["boards"][facts["board"]]
        require(board["flash_bytes"] >= IR_DIGEST_BYTES, f"device {device}",
                f"Flash cannot hold the {IR_DIGEST_BYTES}-byte deployment identity")
    regions = deepcopy(model["regions"])
    for ledger in regions.values():
        for row in ledger.values():
            row["fabric_reserved_bytes"] = 0
    for key, row in rows_by_name(rows, "resource pools").items():
        label = f"resource pool {key}"
        fields(row, ("name", "kind", "owner", "capacity", "reserve", "claims"), ("region",), label)
        kind = row["kind"]
        require(kind in (*BYTE_POOLS, *COUNT_POOLS, "bandwidth"), label, "unsupported resource kind")
        capacity = integer(row["capacity"], 1, LIMIT, f"{label}.capacity")
        reserve = integer(row["reserve"], 0, capacity, f"{label}.reserve")
        device = ref(owners, row["owner"], label)
        totals = dict.fromkeys(PURPOSES, 0)
        claims, seen = [], set()
        for claim in items(row["claims"], f"{label}.claims"):
            fields(claim, ("owner", "purpose", "amount"), (), label)
            owner, purpose = claim["owner"], claim["purpose"]
            ref(owners, owner, label)
            require(purpose in PURPOSES, label, "unsupported claim purpose")
            require((owner, purpose) not in seen, label, "duplicate owner/purpose claim")
            seen.add((owner, purpose))
            require(kind not in ("driver", "dma", "irq") or owner == row["owner"], label,
                    "a physical driver, DMA or IRQ resource has one owner")
            require(kind != "diagnostic" or purpose == "diagnostics", label,
                    "diagnostic pool is reserved for evidence traffic")
            totals[purpose] += integer(claim["amount"], 1, capacity, label)
            claims.append(claim)
        used = sum(totals.values())
        require(not totals["diagnostics"] or (totals["diagnostics"] == used and reserve == 0), label,
                "diagnostic reservations require an isolated pool")
        require(used <= capacity, label, f"total reservations {used} exceed capacity {capacity}")
        require(used - totals["control"] <= capacity - reserve, label,
                f"non-control reservations {used - totals['control']} exceed unprotected capacity "
                f"{capacity - reserve}")
        if kind == "flash":
            require(row["owner"] == device and device not in flash_devices, label,
                    "Flash pool must have a unique device owner")
            flash_devices.add(device)
            board = model["boards"][model["devices"][device]["board"]]
            require(capacity >= IR_DIGEST_BYTES, label,
                    f"Flash cannot hold the {IR_DIGEST_BYTES}-byte deployment identity")
            require(capacity <= board["flash_bytes"], label,
                    f"Flash reservation {capacity} exceeds board capacity {board['flash_bytes']}")
        if kind in BYTE_POOLS and kind != "flash":
            region = ref(regions[device], row.get("region"), label)
            region["fabric_reserved_bytes"] += capacity
            used_region = region["reserved_bytes"] + region["fabric_reserved_bytes"]
            require(used_region <= region["capacity_bytes"], label,
                    f"shared RAM reservations {used_region} exceed region capacity {region['capacity_bytes']}")
        else:
            require("region" not in row, label, "only separately allocated RAM pools have a region")
        unit = "bytes" if kind in BYTE_POOLS else "bits_per_second" if kind == "bandwidth" else "entries"
        pools[key] = {**row, "claims": sorted(claims, key=lambda c: (c["owner"], c["purpose"])),
                      "usage": totals, "total": used, "unit": unit}
    return pools, regions


def link_resources(rows, model, closure, pools):
    fields(rows, model["links"], (), "fabric.links")
    links, occupied = {}, {}
    for key, row in rows.items():
        label = f"link {key} resource ownership"
        fields(row, ("fault_domains", "medium", "drivers"), (), label)
        link = model["links"][key]
        ipc = link["kind"] == "ipc"
        drivers = fields(row["drivers"], () if ipc else link["runtimes"], (), label)
        medium = ref(pools, row["medium"], label)
        require(medium["kind"] == ("queue" if ipc else "bus"), label,
                "link requires a dedicated IPC queue or physical bus")
        attached = set(link["runtimes"]) | {model["runtimes"][owner]["device"] for owner in link["runtimes"]}
        require(medium["total"] and medium["owner"] in attached, label,
                "link medium needs a reservation and an attached owner")
        for owner, pool_id in drivers.items():
            driver = ref(pools, pool_id, label)
            require(driver["kind"] == "driver" and driver["owner"] == owner and driver["total"], label,
                    f"driver {pool_id!r} needs a reservation and exclusive runtime owner {owner}")
            physical = model["runtimes"][owner]["device"], link["drivers"][owner]
            commitments = link["driver_contracts"][owner]["max_committed"]
            require(driver["total"] >= max(1, commitments), label,
                    f"driver {pool_id!r} reserves fewer entries than its committed frame/record bound")
            require(physical not in occupied, label, "the same device driver is bound to multiple interfaces")
            occupied[physical] = pool_id
        for pool_id in (row["medium"], *drivers.values()):
            require(pool_id not in occupied, label,
                    f"physical pool {pool_id!r} is already bound to link {occupied.get(pool_id)}")
            occupied[pool_id] = key
        links[key] = {**row, "fault_domains": faults(row["fault_domains"], closure, label)}
    return links


def service_catalog(rows, model):
    services, assigned = {}, set()
    for key, row in rows_by_name(rows, "services").items():
        label = f"service {key}"
        fields(row, ("name", "node", "endpoints"), (), label)
        node = ref(model["nodes"], row["node"], label)
        endpoints = names(row["endpoints"], label)
        registered = {entry["name"] for entry in node["endpoints"]}
        require(endpoints and set(endpoints) <= registered, label, "unknown or empty service endpoints")
        owner = {(row["node"], endpoint) for endpoint in endpoints}
        require(not assigned & owner, label, "an endpoint belongs to more than one service")
        assigned |= owner
        contracts = {entry["name"]: {"address": entry["address"],
                                     "publish": entry["publish"], "receive": entry["receive"]}
                     for entry in node["endpoints"] if entry["name"] in endpoints}
        services[key] = {**row, "endpoints": sorted(endpoints), "endpoint_contracts": contracts}
    return services


def compatible_schemas(rows, model):
    ledger = {}
    for row in items(rows, "schema compatibility"):
        fields(row, ("producer", "consumer"), (), "schema compatibility")
        producer = ref(model["types"], row["producer"], "schema compatibility producer")
        consumer = ref(model["types"], row["consumer"], "schema compatibility consumer")
        label = f"schema {producer['name']} to {consumer['name']}"
        require(producer["id"] == consumer["id"] and producer["version"] != consumer["version"], label,
                "compatibility needs distinct versions of the same schema ID")
        require(producer["size"] == consumer["size"] and len(producer["fields"]) == len(consumer["fields"]),
                label, "encoded layout differs")
        layout = ("name", "type", "count", "offset", "unit", "scale")
        for old, new in zip(producer["fields"], consumer["fields"]):
            require(all(old[key] == new[key] for key in layout), label,
                    f"field {old['name']} changes its layout, unit or scale")
            require(new["min"] <= old["min"] <= old["max"] <= new["max"], label,
                    f"producer range for field {old['name']} exceeds consumer range")
        unique(ledger, (producer["name"], consumer["name"]), {**row, "compatible_bytes": True}, label)
    return [ledger[key] for key in sorted(ledger)]


def footprint(flow, devices, owners, links, closure):
    def expand(ids):
        return set().union(*(closure[key] for key in ids))

    def owner_faults(owner):
        domain = owners[owner]
        return expand(devices[domain["device"]] + domain["fault_domains"])

    source = flow["source"]["runtime"]
    target = flow["target"]["runtime"]
    endpoints = owner_faults(source) | owner_faults(target)
    path = flow["path"]
    network = set().union(*(expand(links[hop["link"]]["fault_domains"]) for hop in path))
    network |= set().union(*(owner_faults(hop["to"]) for hop in path[:-1]))
    requirements = {links[hop["link"]]["medium"] for hop in path}
    requirements |= {pool for hop in path for pool in links[hop["link"]]["drivers"].values()}
    return {"endpoint_fault_domains": sorted(endpoints),
            "network_fault_domains": sorted(network),
            "resources": sorted(requirements)}


def route_edges(path):
    return [tuple(hop[field] for field in ("link", "from", "to")) for hop in path]


def failover(row, source, base, directory, probe, footprints, devices, owners, links, closure):
    key = row["name"]
    label = f"failover {key}"
    require(key != "primary", label, "primary is reserved for the normal plan")
    fields(row, ("name", "independent", "routes"), (), label)
    independent = flag(row["independent"], label)
    alt_source = deepcopy(source)
    entries = {flow["name"]: flow for flow in alt_source["flows"]}
    routes = {}
    for route in items(row["routes"], label, minimum=1):
        fields(route, ("flow", "path"), ("execution",), label)
        flow = ref(entries, route["flow"], label)
        require(flow["path"] and route["path"] != flow["path"], label,
                f"{flow['name']} must select a different remote path")
        flow["path"] = route["path"]
        if "execution" in route:
            flow["execution"] = route["execution"]
        unique(routes, flow["name"], route, label)
    for flow_name, flow in base["flows"].items():
        if "feedback" in flow:
            require((flow_name in routes) == (flow["feedback"] in routes), label,
                    f"{flow_name} and feedback {flow['feedback']} must fail over together")

    alternate = load(alt_source, directory, probe, fabric=True)
    comparisons = {}
    for candidate in routes:
        primary = footprints[candidate]
        alternate_path = alternate["flows"][candidate]["path"]
        primary_path = base["flows"][candidate]["path"]
        require(route_edges(alternate_path) != route_edges(primary_path), label,
                f"{candidate} requires a different route topology")
        replacement = footprint(alternate["flows"][candidate], devices, owners, links, closure)
        shared = set(primary["network_fault_domains"]) & set(replacement["network_fault_domains"])
        common_resources = set(primary["resources"]) & set(replacement["resources"])
        require(not independent or not (shared or common_resources), label,
                f"{candidate} shares mandatory path faults/resources {sorted(shared | common_resources)}")
        comparisons[candidate] = {"primary": primary, "replacement": replacement,
                                  "shared_path_fault_domains": sorted(shared),
                                  "shared_path_resources": sorted(common_resources),
                                  "shared_endpoint_fault_domains": replacement["endpoint_fault_domains"]}

    def footprint_union(path, field):
        return {token for comparison in comparisons.values() for token in comparison[path][field]}

    shared_domains = footprint_union("primary", "network_fault_domains") & footprint_union(
        "replacement", "network_fault_domains")
    shared_resources = footprint_union("primary", "resources") & footprint_union("replacement", "resources")
    require(not independent or not (shared_domains or shared_resources), label,
            f"group including reverse paths shares mandatory faults/resources {sorted(shared_domains | shared_resources)}")
    return alternate, {"routes": sorted(routes), "independent": independent,
                       "common_causes": comparisons, "role_directory": f"roles/{key}",
                       "shared_group_fault_domains": sorted(shared_domains),
                       "shared_group_resources": sorted(shared_resources)}


def load_fabric(source, directory, probe):
    require(type(source["format"]) is int and source["format"] == 3, "deployment", "unsupported format")
    extra = deepcopy(source.get("fabric"))
    fields(extra, ("revision", "authority", "fault_domains", "devices", "execution_domains",
                   "links", "resource_pools", "failovers"), ("services", "schema_compatibility"), "fabric")
    legacy = canonical_source({key: value for key, value in source.items() if key != "fabric"}, directory)
    base = load(legacy, directory, probe, fabric=True)
    revision = integer(extra["revision"], 1, 2**64 - 1, "fabric.revision")
    authority = name(extra["authority"], "fabric.authority")
    fault_domains, closure = fault_catalog(extra["fault_domains"])
    devices, domains = deployment_domains(extra, base, closure)
    pools, regions = resource_pools(extra["resource_pools"], base)
    links = link_resources(extra["links"], base, closure, pools)
    services = service_catalog(extra.get("services", []), base)
    compatibility = compatible_schemas(extra.get("schema_compatibility", []), base)
    footprints = {key: footprint(flow, devices, domains, links, closure)
                  for key, flow in base["flows"].items()}
    models = {"primary": base}
    scenarios = {"primary": {"routes": [], "role_directory": "."}}
    for key, row in rows_by_name(extra["failovers"], "failovers").items():
        try:
            models[key], scenarios[key] = failover(row, legacy, base, directory, probe, footprints,
                                                   devices, domains, links, closure)
        except ValueError as error:
            require(False, f"failover {key}", str(error))
    return models, scenarios, {
        "revision": revision, "authority": authority,
        "devices": devices, "execution_domains": domains, "links": links, "services": services,
        "schema_compatibility": compatibility,
        "resource_pools": pools, "extra_ram_reservations": regions,
        "fault_domains": fault_domains, "fault_closure": {key: sorted(ids) for key, ids in closure.items()},
        "primary_footprints": footprints,
    }
