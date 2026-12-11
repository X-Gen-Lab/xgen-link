"""Normalize declared board facts and admit the distributed executor workload."""
from fractions import Fraction
from math import ceil
from model import CAN, CLASS, LIMIT, MEDIA, bounded_fields, catalog_rows, names, ref
from xlink_schema import fields, integer, items, name, require, unique

PROFILES = ("micro", "local", "embedded", "router", "full")
STORAGE = ("state_bytes", "slots_bytes", "payload_bytes", "driver_bytes", "stack_bytes",
           "application_bytes", "margin_bytes")
COUNTS = ("rx_records", "tx_records")
BUDGET = ("work_items", "cpu_us", *COUNTS)
QUALIFICATION = ("control", "link", "ownership", "rpc", "security", "bus-off", "reboot", "overload")


def bounded(row, keys, where, minimum=0, maximum=LIMIT):
    fields(row, keys, (), where)
    return bounded_fields(row, ((key, minimum, maximum) for key in keys), where)


def named_catalog(rows, label, parse):
    result = {}
    for row in items(rows, label, minimum=1):
        require(isinstance(row, dict) and "name" in row, label, "expected a named table entry")
        key = name(row["name"], label)
        unique(result, key, parse(row, f"{label} {key}"), label)
    return result


def board_catalog(source, directory):
    return named_catalog(catalog_rows(source, directory, "boards"), "board", parse_board)


def parse_board(row, where):
    keys = ("name", "architecture", "profile", "abi", "cpu", "flash_bytes", "regions", "drivers")
    fields(row, keys, (), where)
    name(row["architecture"], f"{where}.architecture")
    require(row["profile"] in PROFILES, where, "unknown board profile")
    abi = fields(row["abi"], ("pointer_bits", "size_bits", "endian", "object_alignment_bytes"), (),
                 f"{where}.abi")
    require(all(type(abi[key]) is int and abi[key] in (16, 32, 64) for key in ("pointer_bits", "size_bits"))
            and abi["endian"] in ("little", "big"), where, "unsupported target ABI")
    align = integer(abi["object_alignment_bytes"], 1, 256, f"{where}.abi.object_alignment_bytes")
    require(align & (align - 1) == 0, where, "object alignment must be a power of two")
    cpu = bounded(row["cpu"], ("clock_hz", "wake_us", "external_blocking_us", "clock_error_us"),
                  f"{where}.cpu")
    require(cpu["clock_hz"] > 0, where, "CPU clock is unknown")
    regions = named_catalog(row["regions"], f"{where}.region", parse_region)
    drivers = {}
    for value in items(row["drivers"], f"{where}.drivers"):
        fields(value, ("name", "kind", "ordering", "max_record", "max_committed", "overhead_us",
                       "minimum_unit_us"), (), f"{where}.drivers")
        key = name(value["name"], f"{where}.driver.name")
        require(value["kind"] in MEDIA and value["ordering"] in ("priority", "bounded_fifo", "unknown"),
                where, "unsupported driver kind or queue order")
        require(value["ordering"] != "priority" or value["kind"] in CAN,
                where, "priority arbitration belongs to the CAN frame contract")
        numeric = (("max_record", 1, 65535), ("max_committed", 0, 65535),
                   ("overhead_us", 0, LIMIT), ("minimum_unit_us", 1, LIMIT))
        unique(drivers, key, {**value, **bounded_fields(value, numeric, where)}, where)
    return {**row, "regions": regions, "drivers": drivers, "cpu": cpu,
            "flash_bytes": integer(row["flash_bytes"], 1, LIMIT, f"{where}.flash_bytes")}


def parse_region(row, where):
    fields(row, ("name", "capacity_bytes"), (), where)
    return {"capacity_bytes": integer(row["capacity_bytes"], 1, LIMIT, f"{where}.capacity_bytes")}


def parse_device(row, where):
    fields(row, ("name", "board"), (), where)
    return {"board": name(row["board"], f"{where}.board"), "runtimes": []}


def assembly_symbols(row, where):
    return {key: name(row[key], f"{where}.{key}") for key in ("ops", "context") if key in row}


def assembly_header(row, where):
    if "assembly_header" not in row:
        return None
    header = row["assembly_header"]
    require(isinstance(header, str) and header.endswith(".h"), where, "assembly_header must be a C header name")
    name(header[:-2], f"{where}.assembly_header")
    return header


def parse_executor(row, board, where):
    keys = ("region", "storage", "class_records", "generation", "scan_us", "budget", "reserve", "stages", "tasks")
    fields(row, keys, ("assembly_header", "cpu_clock"), where)
    region = ref(board["regions"], row["region"], f"{where}.region")
    storage = bounded(row["storage"], STORAGE, f"{where}.storage")
    require(storage["state_bytes"] and storage["stack_bytes"], where, "executor needs state and stack reservations")
    require(sum(storage.values()) <= region["capacity_bytes"], where, "RAM region is overcommitted")
    counts = fields(row["class_records"], CLASS, (), f"{where}.class_records")
    records = {key: bounded(counts[key], COUNTS, f"{where}.class_records.{key}", maximum=255) for key in CLASS}
    budget = bounded(row["budget"], BUDGET, f"{where}.budget")
    reserve = bounded(row["reserve"], BUDGET, f"{where}.reserve")
    require(budget["work_items"] and budget["cpu_us"], where, "poll needs nonzero time and work budget")
    require(all(reserve[k] <= budget[k] for k in BUDGET) and
            max(budget[k] for k in COUNTS) <= 65535, where, "reserved quota exceeds poll budget")
    scan = integer(row["scan_us"], 1, LIMIT, f"{where}.scan_us")
    stages = {}
    for stage in items(row["stages"], f"{where}.stages", minimum=1):
        fields(stage, ("name",), ("ops", "component", "context"), f"{where}.stages")
        key = name(stage["name"], f"{where}.stage.name")
        require(("ops" in stage) != ("component" in stage), where, "stage needs one provider or component")
        stage_row = {"index": len(stages), **assembly_symbols(stage, where)}
        if "component" in stage:
            require(stage["component"] == "application" and "context" not in stage and
                    not any("component" in value for value in stages.values()), where,
                    "one SDK application stage may own the generated application")
            stage_row["component"] = stage["component"]
        unique(stages, key, stage_row, where)
    tasks = {}
    for value in items(row["tasks"], f"{where}.tasks", minimum=1):
        fields(value, ("name", "service", "stage", "wcet_us", "period_us", "burst", "flags"),
               ("ready", "run", "context", "job"), f"{where}.tasks")
        key = name(value["name"], f"{where}.task.name")
        loc = f"{where}.task.{key}"
        stage = ref(stages, value["stage"], f"{loc}.stage")
        if "job" in value:
            job = fields(value["job"], ("kind", "binding"), (), f"{loc}.job")
            require(not (value.keys() & {"ready", "run", "context"}) and stage.get("component") == "application"
                    and job["kind"] in ("sample", "delivery", "stream"), loc,
                    "SDK job needs an application stage and cannot override callbacks")
            task = {"job": {"kind": job["kind"], "binding": name(job["binding"], f"{loc}.job.binding")}}
        else:
            task = {"ready": name(value.get("ready"), f"{loc}.ready"), "run": name(value.get("run"), f"{loc}.run"),
                    **assembly_symbols(value, loc)}
        service = value["service"]
        require(service in CLASS, loc, "unknown executor service class")
        flags = names(value["flags"], f"{loc}.flags")
        require(set(flags) <= {"rx", "tx", "drain"}, loc, "unknown executor direction or drain flag")
        timing = (("wcet_us", 1, LIMIT), ("period_us", 1, LIMIT), ("burst", 1, 255))
        task.update(bounded_fields(value, timing, loc))
        charge = task["wcet_us"] + scan
        require(charge <= budget["cpu_us"], loc, "WCET and scan exceed the executor poll budget")
        require(all(budget[flag + "_records"] > 0 for flag in flags if flag in ("rx", "tx")), loc,
                "direction has no poll quota")
        if service in ("critical", "realtime"):
            require(reserve["work_items"] and charge <= reserve["cpu_us"] and
                    all(reserve[flag + "_records"] > 0 for flag in flags if flag in ("rx", "tx")), loc,
                    "control work has no independent poll reserve")
        else:
            require(budget["work_items"] > reserve["work_items"] and
                    charge <= budget["cpu_us"] - reserve["cpu_us"] and
                    all(budget[flag + "_records"] > reserve[flag + "_records"]
                        for flag in flags if flag in ("rx", "tx")), loc,
                    "no non-control credit remains after the reserved poll quota")
        task.update(service=service, stage=stage["index"], index=len(tasks),
                    flags=flags, charge_us=charge, arrivals=[])
        unique(tasks, key, task, loc)
    header = assembly_header(row, where)
    require(header or not any("context" in value for value in (*stages.values(), *tasks.values())),
            where, "callback context requires a product assembly_header declaration")
    return {"region": row["region"], "storage": storage, "class_records": records,
            "generation": integer(row["generation"], 1, 2**64 - 1, f"{where}.generation"), "scan_us": scan,
            "budget": budget, "reserve": reserve, "stages": stages, "tasks": tasks,
            "assembly_header": header,
            "cpu_clock": name(row["cpu_clock"], f"{where}.cpu_clock") if "cpu_clock" in row else None}


def parse_micro(runtime, board, links, flows):
    owner = runtime["name"]
    where = f"runtime {owner} Compact publisher"
    row = fields(runtime.pop("execution"), ("region", "storage", "wcet_us", "copy_frame"),
                 ("assembly_header", "context"), where)
    region = ref(board["regions"], row["region"], f"{where}.region")
    storage = bounded(row["storage"], STORAGE, f"{where}.storage")
    require(storage["state_bytes"] > 0 and storage["stack_bytes"] > 0 and not storage["slots_bytes"], where,
            "the direct COPY publisher needs state and stack with zero SDK queue slots")
    require(sum(storage.values()) <= region["capacity_bytes"], where, "RAM region is overcommitted")
    require(len(runtime["nodes"]) == 1 and runtime["capabilities"] == ["can"] and
            "clock" not in runtime and "send" not in runtime, where, "only one fixed CAN source is allowed")
    caps = runtime["capacity"]
    require(caps["tx_records"] == 1 and not any(caps[k] for k in ("rx_records", "pending", "history", "streams")),
            where, "the direct publisher reserves exactly one driver COPY mailbox")
    owned_links = [link for link in links.values() if owner in link["runtimes"]]
    lane = [flow for flow in flows.values() if owner in (flow["source"]["runtime"], flow["target"]["runtime"]) or
            any(owner in (hop["from"], hop["to"]) for hop in flow["path"])]
    require(len(lane) == len(owned_links) == 1, where, "expected exactly one Compact transmit lane")
    flow = lane[0]
    require(flow["source"]["runtime"] == owner and flow["target"]["runtime"] != owner and
            flow["kind"] == "sample" and len(flow["path"]) == 1 and flow["path"][0]["compact"] and
            flow["requires"] == "trusted-link" and not flow["deadline_us"] and not flow["lifetime_us"] and
            flow["traffic"] == CLASS.index("background") and flow["burst"] == 1 and not flow["jitter_us"],
            where, "expected one periodic untimed trusted Compact SAMPLE over Classic CAN")
    link = owned_links[0]
    require(link["proved"], where, "the driver COPY mailbox needs a finite service declaration")
    work = integer(row["wcet_us"], 1, LIMIT, f"{where}.wcet_us")
    header = assembly_header(row, where)
    require(header or "context" not in row, where, "COPY context requires a product assembly_header declaration")
    runtime["publisher"] = {"flow": flow["name"], "copy_frame": name(row["copy_frame"], f"{where}.copy_frame"),
                            "assembly_header": header, **assembly_symbols(row, where)}
    records = {key: dict.fromkeys(COUNTS, 0) for key in CLASS}
    records["background"]["tx_records"] = 1
    return {"region": row["region"], "storage": storage, "class_records": records,
            "tasks": {"publish": {"index": 0, "service": "background", "charge_us": work, "wcet_us": work,
                                  "period_us": flow["period_us"], "burst": 1, "flags": ["tx"], "arrivals": []}}}


def configure_links(runtimes, links, boards, devices):
    for link in links.values():
        where = f"link {link['name']}"
        declared = fields(link.get("drivers"), link["runtimes"], (), f"{where}.drivers")
        require(link["kind"] != "ipc" or len({runtimes[r]["device"] for r in link["runtimes"]}) == 1,
                where, "shared-memory IPC endpoints must use one device ABI")
        drivers = []
        for owner in link["runtimes"]:
            board = boards[devices[runtimes[owner]["device"]]["board"]]
            caps = ref(board["drivers"], declared[owner], f"{where}.drivers.{owner}")
            micro = "publisher" in runtimes[owner]
            hops = [hop for _, hop, _ in link["work"] if owner in (hop["from"], hop["to"])]
            envelope = max(hop["record_bytes"] for hop in hops) if micro else link["max_record"]
            require(caps["kind"] == link["kind"] and envelope <= caps["max_record"], where,
                    f"{owner} driver cannot carry the binding's kind or record envelope")
            require(link.get("max_wire_bytes", envelope) < 1 << board["abi"]["size_bits"], where,
                    f"{owner} driver buffer is unrepresentable on its target ABI")
            require(not micro or caps["max_committed"] == 1, where, "the direct publisher has one driver mailbox")
            if link["proved"]:
                require(caps["ordering"] != "unknown", where, f"{owner} driver queue order is unbounded")
                require(caps["max_committed"] <= link["committed"], where,
                        f"{owner} driver can commit more frames/records than the link admits")
                require(all(hop["unit_us"] >= caps["minimum_unit_us"] for _, hop, _ in link["work"]), where,
                        f"{owner} driver service is slower than the analyzed binding unit")
            drivers.append(caps)
        if link["proved"]:
            overhead = sum(sorted((driver["overhead_us"] for driver in drivers), reverse=True)[:2])
            require(overhead + link.get("turnaround_us", 0) <= link["other_us"], where,
                    "driver and turnaround overhead exceeds the link allowance")
        link["driver_contracts"] = dict(zip(link["runtimes"], drivers))


def flow_tasks(flow, runtimes):
    label = f"flow {flow['name']}.execution"
    forwards = [path["to"] for path in flow["path"][:-1]]
    configured = fields(flow["execution"], ("source", "receive", "adopt"), ("forward",), label)
    relay = fields(configured.get("forward", {}), forwards, (), f"{label}.forward")
    target, remote = flow["target"]["runtime"], bool(flow["path"])
    order = [("source", flow["source"]["runtime"], ("tx",) if remote else (), configured["source"])]
    order += [("forward", owner, ("rx", "tx"), relay[owner]) for owner in forwards]
    order += [("receive", target, ("rx",) if remote else (), configured["receive"]),
              ("adopt", target, (), configured["adopt"])]
    out = []
    for stage, owner, directions, key in order:
        tasks = runtimes[owner]["executor"]["tasks"]
        task = ref(tasks, key, label)
        require(task["service"] == CLASS[flow["traffic"]], label, f"{owner}.{key} has the wrong service class")
        require(set(directions) <= set(task["flags"]), label, f"{owner}.{key} lacks {'/'.join(directions)} budget")
        if "job" in task:
            job = task["job"]
            require(job_matches(job, flow, stage), label, f"{owner}.{key} cannot service this Flow stage")
        jitter = flow["jitter_us"]
        if stage != "source":
            require(flow["deadline_us"] > 0 or flow["traffic"] == CLASS.index("background"), label,
                    "unbounded upstream jitter is limited to background work")
            jitter += flow["deadline_us"]
        # Once aggregated to a task, all the mapped flows and roles consume the
        # same per-period allowance. Jitter can shift different releases into
        # one task interval. No credit is taken for correlated releases.
        arrivals = (1 + (task["period_us"] - 1 + jitter) // flow["period_us"]) * flow["burst"] * flow["attempts"]
        task["arrivals"].append(arrivals)
        out.append({"stage": stage, "runtime": owner, "task": key})
    return out


def job_matches(job, flow, stage):
    binding = job["binding"]
    if job["kind"] == "sample":
        return flow["kind"] == "sample" and binding == flow["name"] and stage == "adopt"
    if job["kind"] == "delivery":
        endpoint = flow["source" if stage == "source" else "target"]
        return flow["kind"] in ("request", "response", "event", "ack") and endpoint["node"] == binding \
            and stage in ("source", "adopt")
    return flow["kind"] in ("stream", "stream_feedback") and binding == flow["name"] and stage in ("source", "adopt")


def analyze_cpu(runtimes, boards, devices, flows, probe, *, fabric=False):
    rates = {owner: dict.fromkeys(runtime["executor"]["tasks"], Fraction())
             for owner, runtime in runtimes.items()}
    bursts = {owner: dict.fromkeys(runtime["executor"]["tasks"], Fraction())
              for owner, runtime in runtimes.items()}
    feedback = {row["feedback"]: row for row in flows.values() if "feedback" in row}
    for flow in flows.values():
        for mapping in flow["work"]:
            owner, key = mapping["runtime"], mapping["task"]
            rate = Fraction(flow["attempts"], flow["period_us"])
            rates[owner][key] += rate
            if fabric:
                source = feedback.get(flow["name"])
                jitter = flow["jitter_us"]
                if source:
                    jitter += source["deadline_us"] + source["jitter_us"]
                if mapping["stage"] != "source" or flow["attempts"] > 1:
                    jitter += flow["deadline_us"]
                # A(w) <= floor(burst + rate * (w-1)). Charging ceil(burst)
                # plus a bounded refill rate covers every positive window.
                bursts[owner][key] += flow["attempts"] * flow["burst"] + rate * jitter
    reports = {}
    for device, spec in devices.items():
        board = boards[spec["board"]]
        cpu = board["cpu"]
        work = [(owner, key, task) for owner in spec["runtimes"]
                for key, task in runtimes[owner]["executor"]["tasks"].items()]
        use = sum((Fraction(task["charge_us"] * task["burst"], task["period_us"]) for _, _, task in work),
                  Fraction())
        require(use < 1, f"device {device}", f"reserved CPU fraction {use} exhausts the processor")
        for owner, key, task in work:
            loc = f"runtime {owner} task {key}"
            require(sum(task["arrivals"]) <= task["burst"], loc, "mapped releases exceed task burst capacity")
            # Initial burst credits cannot compensate for insufficient steady
            # service. The runtime adds at most one token per task period.
            require(rates[owner][key] * task["period_us"] <= 1, loc,
                    "mapped steady release rate exceeds executor token refill")
            if fabric:
                burst = ceil(bursts[owner][key])
                require(burst <= task["burst"], loc, f"mapped arrival envelope requires {burst} initial tokens")
            priority = CLASS.index(task["service"])
            interferers = []
            lower = max((peer["charge_us"] for alt, _, peer in work if alt == owner and
                         CLASS.index(peer["service"]) > priority), default=0)
            for alt, _, peer in work:
                if peer is task or (alt == owner and CLASS.index(peer["service"]) > priority):
                    continue
                # Different owners share one processor. The compiler assumes no
                # favorable preemption order between OS contexts.
                interferers.extend((peer["charge_us"], peer["period_us"], peer["period_us"] - 1, peer["burst"]))
            carry = task["charge_us"] * (task["burst"] - 1)
            status, _, bound = probe("admit", task["period_us"], task["period_us"], task["charge_us"], 1,
                                     int(lower > 0), lower, carry, cpu["wake_us"] + cpu["external_blocking_us"],
                                     *interferers)
            require(status == 0, loc, f"production CPU admission refused (status {status})")
            task["bound_us"] = bound
        reports[device] = {"reserved_fraction": [use.numerator, use.denominator], "cpu": cpu}
    return reports


def configure_platform(source, directory, runtimes, links, flows, probe, *, fabric=False):
    boards = board_catalog(source, directory)
    devices = named_catalog(source.get("devices"), "device", parse_device)
    for key, device in devices.items():
        ref(boards, device["board"], f"device {key}.board")
    for owner, runtime in runtimes.items():
        where = f"runtime {owner}"
        device = ref(devices, runtime["device"], f"{where}.device")
        board = boards[device["board"]]
        device["runtimes"].append(owner)
        if runtime["role"] == "compact_publisher":
            require(board["profile"] == "micro" and len(device["runtimes"]) == 1, where,
                    "the Compact publisher requires an exclusive Micro device")
            runtime["executor"] = parse_micro(runtime, board, links, flows)
        else:
            require(board["profile"] in ("embedded", "full"), where,
                    "generated system executor requires an embedded or full board profile")
            require("clock" in runtime, where, "system executor needs a monotonic clock")
            runtime["executor"] = parse_executor(runtime.pop("execution"), board, f"{where}.execution")
    for device, spec in devices.items():
        require(spec["runtimes"], f"device {device}", "device has no runtime")
    configure_links(runtimes, links, boards, devices)
    for flow in flows.values():
        flow["work"] = flow_tasks(flow, runtimes)
    execution = analyze_cpu(runtimes, boards, devices, flows, probe, fabric=fabric)
    return boards, devices, execution


def budget_class_records(runtimes, flows, boards, devices):
    demand = {key: {s: dict.fromkeys(COUNTS, 0) for s in CLASS} for key in runtimes}
    copies = {key: runtime["used"]["copy_bytes"] for key, runtime in runtimes.items()}
    for flow in flows.values():
        service = CLASS[flow["traffic"]]
        for i, hop in enumerate(flow["path"]):
            # A Flow's producer/consumer can be backpressured for at most one
            # certified deadline. Its release jitter may compress arrivals in
            # that interval. Retry attempts cannot overlap this copy's lease.
            horizon = flow["deadline_us"] + flow["jitter_us"]
            records = (1 + horizon // flow["period_us"]) * flow["burst"]
            demand[hop["from"]][service]["tx_records"] += records
            demand[hop["to"]][service]["rx_records"] += records
            extra = (records - 1) * hop["record_bytes"]
            copies[hop["from"]] += extra if i == 0 else 2 * extra
            copies[hop["to"]] += extra
    planned = {}
    for device, spec in devices.items():
        board = boards[spec["board"]]
        regions = {key: {"capacity_bytes": region["capacity_bytes"], "reserved_bytes": 0}
                   for key, region in board["regions"].items()}
        for owner in spec["runtimes"]:
            runtime = runtimes[owner]
            where = f"runtime {owner}"
            config = runtime["executor"]
            storage, reserves = config["storage"], config["class_records"]
            require(copies[owner] <= min(storage["payload_bytes"], runtime["capacity"]["copy_bytes"]), where,
                    "payload bytes exceed the board reservation")
            runtime["used"]["copy_bytes"] = copies[owner]
            for resource in COUNTS:
                require(sum(reserves[s][resource] for s in CLASS) <= runtime["capacity"][resource], where,
                        f"partitioned {resource} reservations exceed available slots")
                for service in CLASS:
                    require(demand[owner][service][resource] <= reserves[service][resource], where,
                            f"{service} needs {demand[owner][service][resource]} {resource} in its own partition")
            region = regions[config["region"]]
            region["reserved_bytes"] += sum(storage.values())
            require(region["reserved_bytes"] <= region["capacity_bytes"], f"device {device}",
                    f"multiple owners overcommit region {config['region']}")
        planned[device] = regions
    return planned, demand


def flow_timing(flow, runtimes, boards, devices, *, fabric=False):
    result = {"dispatch_us": flow["dispatch_us"], "links_us": [hop["bound_us"] for hop in flow["path"]],
              "executor": []}
    owners = set()
    for step in flow.get("work", []):
        owner = step["runtime"]
        owners.add(runtimes[owner]["device"])
        task = runtimes[owner]["executor"]["tasks"][step["task"]]
        result["executor"].append({**step, "bound_us": task.get("bound_us")})
    # Each clock domain contributes its conservative uncertainty twice (start
    # and finish). Nominal model TTL cannot absorb an unmeasured clock error.
    result["clock_error_us"] = 2 * sum(boards[devices[d]["board"]]["cpu"]["clock_error_us"] for d in owners)
    values = [flow["dispatch_us"], result["clock_error_us"], *result["links_us"],
              *(stage["bound_us"] for stage in result["executor"])]
    if fabric:
        # Charge source sampling/release jitter once in the subject's path
        # bound, apart from the jitter terms used for competing arrivals.
        result["source_jitter_us"] = flow["jitter_us"]
        values.append(result["source_jitter_us"])
    if flow["deadline_us"]:
        require(None not in values, f"flow {flow['name']}", "executor or link has unknown timed service")
        result["bound_us"] = sum(values)
    else:
        result["bound_us"] = None
    return result


def qualification(row, links, flows):
    fields(row, (), ("required_kinds", "min_physical_mcu_families"), "qualification")
    need = {"reboot", "overload"} if links else {"reboot"}
    if links:
        need.update(("link", "ownership"))
    if any(link["kind"] in CAN for link in links.values()):
        need.add("bus-off")
    if any(f["kind"] == "sample" and f["deadline_us"] for f in flows.values()):
        need.add("control")
    if any(f["kind"] == "request" for f in flows.values()):
        need.add("rpc")
    if any(f["requires"] == "end-to-end" for f in flows.values()):
        need.add("security")
    requested = items(row.get("required_kinds", []), "qualification.required_kinds", limit=len(QUALIFICATION))
    require(all(k in QUALIFICATION for k in requested), "qualification.required_kinds", "unknown HIL scenario")
    need.update(requested)
    return {"required_kinds": [k for k in QUALIFICATION if k in need],
            "min_physical_mcu_families": integer(row.get("min_physical_mcu_families", 2), 2, 32,
                                                "qualification.min_physical_mcu_families")}
