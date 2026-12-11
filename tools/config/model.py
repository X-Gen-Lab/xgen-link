"""Parse product topology and admit bounded static directed flows."""
from fractions import Fraction
from pathlib import Path

from xlink_schema import (fields, flag, full_range, integer, items, name, read_document, require, schemas, unique,
                          unit_scale)

LIMIT = 2**32 - 1
CAN = ("can_classic", "can_fd")
SERIAL = ("uart", "rs485")
CLOCKED = (*SERIAL, "spi")
MEDIA = (*CAN, *CLOCKED, "udp", "ipc")
CLASS = ("critical", "realtime", "transactional", "background")
ENCODING = {name: "XLINK_CANONICAL_" + name.upper()
            for name in ("sample", "event", "request", "response", "ack", "stream")}
ENCODING["stream_feedback"] = ENCODING["stream"]
RESOURCE = ("copy_bytes", "tx_records", "rx_records", "pending", "history", "streams")


def ref(table, key, where):
    require(isinstance(key, str) and key in table, where, f"unknown reference {key!r}")
    return table[key]


def names(values, where):
    result = [name(value, where) for value in items(values, where)]
    require(len(set(result)) == len(result), where, "repeated name")
    return result


def bounded_fields(row, limits, where):
    return {key: integer(row[key], low, high, f"{where}.{key}") for key, low, high in limits}


def catalog_rows(source, directory, key, formats=(1,)):
    file_key = key[:-1] + "_file"
    require((key in source) != (file_key in source), "deployment",
            f"supply either inline {key} or {file_key}")
    if key in source:
        return source[key]
    value = source[file_key]
    require(isinstance(value, str) and bool(value), file_key, "expected a relative path")
    path = Path(value)
    require(not path.is_absolute() and ".." not in path.parts and
            (directory / path).resolve().is_relative_to(directory.resolve()), file_key,
            "expected a path within the deployment directory")
    loaded = fields(read_document(directory / path), ("format", key), (), path)
    require(type(loaded["format"]) is int and loaded["format"] in formats, path, "unsupported catalogue format")
    return loaded[key]


def parse_runtimes(rows, strict=False):
    result = {}
    for row in items(rows, "runtimes", minimum=1):
        required = ("name", "domain", "capacity", "execution") if strict else ("name", "domain", "capacity")
        optional = ("device", "clock", "send", "capabilities")
        fields(row, required, (*optional, "role") if strict else optional,
               "runtimes")
        key = name(row["name"], "runtime.name")
        where = f"runtime {key}"
        capacities = fields(row["capacity"], RESOURCE, (), f"{where}.capacity")
        capacity = {part: integer(capacities[part], 0, LIMIT if part == "copy_bytes" else 255,
                                  f"{where}.capacity.{part}")
                    for part in RESOURCE}
        capabilities = names(row.get("capabilities", []), f"{where}.capabilities")
        require(set(capabilities) <= {"can", *CLOCKED, "udp", "ipc", "router", "security"}, where,
                "unknown runtime capability")
        cfg = {"name": key, "domain": integer(row["domain"], 1, 65535, f"{where}.domain"),
               "device": name(row.get("device", key), f"{where}.device"),
               "capacity": capacity, "capabilities": capabilities,
               "nodes": [], "used": dict.fromkeys(RESOURCE, 0)}
        for prop in ("clock", "send"):
            if prop in row:
                cfg[prop] = name(row[prop], f"{where}.{prop}")
        if strict:
            cfg["execution"] = row["execution"]
            cfg["role"] = row.get("role", "system")
            require(cfg["role"] in ("system", "compact_publisher"), where, "unknown deployment role")
        unique(result, key, cfg, where)
    return result


def parse_nodes(rows, runtimes, types):
    result, endpoints, addresses = {}, {}, set()
    for row in items(rows, "nodes", minimum=1):
        fields(row, ("name", "id", "runtime", "generation", "endpoints"), (), "nodes")
        key = name(row["name"], "node.name")
        where = f"node {key}"
        owner = ref(runtimes, row["runtime"], f"{where}.runtime")
        id = integer(row["id"], 1, 65535, f"{where}.id")
        generation = integer(row["generation"], 1, 2**64 - 1, f"{where}.generation")
        address = owner["domain"], id
        require(address not in addresses, where, "node address already owned in this domain")
        addresses.add(address)
        node = {"name": key, "id": id, "domain": owner["domain"], "runtime": owner["name"],
                "generation": generation, "endpoints": []}
        unique(result, key, node, where)
        owner["nodes"].append(node)
        seen = set()
        for item in items(row["endpoints"], f"{where}.endpoints"):
            fields(item, ("name", "id", "publish", "receive"), (), f"{where}.endpoint")
            ename = name(item["name"], f"{where}.endpoint.name")
            enumber = integer(item["id"], 1, 65535, f"{where}.endpoint.id")
            require(enumber not in seen, where, "duplicate endpoint address")
            seen.add(enumber)
            ep = {"name": ename, "node": key, "runtime": owner["name"], "id": enumber,
                  "address": [*address, enumber, generation]}
            for direction in ("publish", "receive"):
                ep[direction] = names(item[direction], f"{where}.{ename}.{direction}")
                for schema in ep[direction]:
                    ref(types, schema, where)
            unique(endpoints, f"{key}.{ename}", ep, where)
            node["endpoints"].append(ep)
    for runtime in runtimes.values():
        require(runtime["nodes"], f"runtime {runtime['name']}", "needs a local node")
    return result, endpoints


def parse_links(rows, runtimes, probe, strict=False):
    result, ids = {}, set()
    for row in items(rows, "links"):
        required = ("name", "id", "generation", "kind", "runtimes", "max_record", "trusted")
        fields(row, (*required, "drivers") if strict else required,
               ("unit_us", "baud", "other_us", "committed", "lower_unit_us", "carry_in_us", "turnaround_us"),
               "links")
        key = name(row["name"], "link.name")
        where = f"link {key}"
        id = integer(row["id"], 1, 65535, f"{where}.id")
        require(id not in ids, where, "duplicate link ID")
        ids.add(id)
        kind = row["kind"]
        require(kind in MEDIA, where, f"expected a supported binding {MEDIA}")
        members = names(row["runtimes"], f"{where}.runtimes")
        require(len(members) >= 2 and (kind in CAN or len(members) == 2), where,
                "point-to-point bindings require two owners; a CAN bus needs at least two")
        capability = "can" if kind in CAN else kind
        for member in members:
            owner = ref(runtimes, member, where)
            require(capability in owner["capabilities"], where,
                    f"{member!r} does not provide {capability}")
        cap = integer(row["max_record"], 1, 65535, f"{where}.max_record")
        if kind == "udp":
            maximum = probe("media", kind, cap)[0]
            require(cap == maximum, where, "record cap exceeds portable datagram limit")
        proof_fields = ("other_us", "committed", "lower_unit_us", "carry_in_us")
        proof = all(prop in row for prop in proof_fields)
        require(proof or not any(prop in row for prop in proof_fields), where,
                "provide all FIFO and service bounds, or omit all for best effort")
        link = {**row, "id": id, "name": key, "runtimes": members, "max_record": cap,
                "proved": proof, "work": []}
        link["generation"] = integer(row["generation"], 1, 2**64 - 1, f"{where}.generation")
        link["trusted"] = flag(row["trusted"], f"{where}.trusted")
        if kind in CLOCKED:
            require("baud" in row and "unit_us" not in row, where, "clocked binding requires a bit rate")
            link["baud"] = integer(row["baud"], 1, LIMIT, f"{where}.baud")
            link["max_wire_bytes"] = probe("media", kind, cap)[0]
            largest = clocked_service(link, link["max_wire_bytes"])
        else:
            require("unit_us" in row and "baud" not in row, where, "state the proven frame/datagram service")
            largest = link["unit_us"] = integer(row["unit_us"], 1, LIMIT, f"{where}.unit_us")
        if proof:
            link.update(bounded_fields(row, ((k, 0, 65535 if k == "committed" else LIMIT)
                                             for k in proof_fields), where))
            require(link["committed"] == 0 or link["lower_unit_us"] >= largest, where,
                    "declared blocking unit is shorter than a configured record/frame")
        require("turnaround_us" not in row or kind == "rs485", where, "turnaround applies only to RS485")
        if kind == "rs485" and proof:
            link["turnaround_us"] = integer(row.get("turnaround_us"), 1, LIMIT, f"{where}.turnaround_us")
            require(link["turnaround_us"] <= link["other_us"], where,
                    "RS485 turnaround exceeds link overhead")
        unique(result, key, link, where)
    return result


def clocked_service(link, wire_bytes):
    bits = 10 if link["kind"] in SERIAL else 8
    return (wire_bytes * bits * 1_000_000 + link["baud"] - 1) // link["baud"]


def retry_policy(value, where):
    limits = (("retry_us", 1, LIMIT), ("retry_span_us", 0, LIMIT),
              ("residence_us", 1, LIMIT), ("result_hold_us", 1, LIMIT),
              ("max_attempts", 1, 255), ("history", 1, 255), ("service_us", 0, LIMIT))
    fields(value, tuple(k for k, _, _ in limits), ("ack",), where)
    policy = bounded_fields(value, limits, where)
    require((policy["max_attempts"] - 1) * policy["retry_us"] <= policy["retry_span_us"] and
            policy["residence_us"] <= policy["result_hold_us"], where,
            "retry attempts exceed their span or result hold is shorter than residence")
    require(policy["max_attempts"] == 1 or policy["retry_us"] >= policy["residence_us"], where,
            "retry may overlap the previous copy's residence")
    if "ack" in value:
        require(value["ack"] in ("received", "delivered"), where, "unknown EVENT ACK stage")
        policy["ack"] = value["ack"]
    return policy


def stream_policy(value, where):
    limits = (("id", 1, 2**64 - 1), ("total", 1, LIMIT), ("window", 1, LIMIT),
              ("initial_credit", 1, LIMIT), ("retry_us", 1, LIMIT), ("idle_us", 1, LIMIT),
              ("residence_us", 1, LIMIT), ("history_us", 1, LIMIT), ("max_attempts", 1, 255))
    fields(value, tuple(k for k, _, _ in limits), ("write", "finish"), where)
    policy = bounded_fields(value, limits, where)
    require(policy["initial_credit"] <= min(policy["window"], policy["total"]) and
            policy["idle_us"] + policy["residence_us"] <= policy["history_us"] and
            policy["retry_us"] * policy["max_attempts"] < policy["idle_us"], where,
            "invalid stream credit, idle or history interval")
    require(policy["max_attempts"] == 1 or policy["retry_us"] >= policy["residence_us"], where,
            "stream retry may overlap the previous copy's residence")
    for callback in ("write", "finish"):
        require(callback in value, where, f"missing stream {callback} callback")
        policy[callback] = name(value[callback], where)
    return policy


def on_wire(flow, links, runtimes, row, probe):
    where = f"flow {flow['name']}"
    previous = flow["source"]["runtime"]
    visited = {previous}
    for i, hop in enumerate(items(row["path"], f"{where}.path", limit=255)):
        fields(hop, ("link", "to"), ("can_id", "compact"), f"{where}.path[{i}]")
        path = ref(links, hop["link"], where)
        next_runtime = ref(runtimes, hop["to"], where)
        other = next_runtime["name"]
        require(previous in path["runtimes"] and other in path["runtimes"] and other not in visited and
                next_runtime["domain"] == flow["source"]["address"][0],
                where, "path skips a link member, crosses domains or loops")
        if i:
            require("router" in runtimes[previous]["capabilities"], where, "transit requires a router")
        require(path["trusted"], where, "current bindings require preauthorized adjacency")
        protected = flow["requires"] == "end-to-end"
        compact = flag(hop.get("compact", False), where)
        payload = flow["payload_bytes"]
        record = (probe("media", "compact", payload)[0] if compact else
                  probe("size", flow["kind"], payload, 2 if flow["source_clock"] else int(protected))[0])
        require(record <= path["max_record"] and record <= 65535, where,
                f"{record}-byte record exceeds {path['name']} capacity {path['max_record']}")
        entry = {"link": path["name"], "from": previous, "to": other, "record_bytes": record,
                 "compact": compact, "bound_us": None}
        kind = path["kind"]
        if kind in CAN:
            entry["can_id"] = integer(hop.get("can_id"), 0, 0x1fffffff, f"{where}.can_id")
            if compact:
                schema = flow["schema"]
                require(kind == "can_classic" and len(row["path"]) == 1 and
                        flow["kind"] == "sample" and not protected and not flow["source_clock"] and
                        schema["id"] == schema["version"] == 1 and
                        [(f["type"], f["count"]) for f in schema["fields"]] == [("i16", 1)] * 2,
                        where, "Compact requires one trusted Classic CAN velocity-i16-v1 hop")
                if "byte_order" in schema:
                    require([(f["name"], f["unit"]) for f in schema["fields"]] ==
                            [("linear", "mm/s"), ("angular", "mrad/s")] and
                            all(full_range(f) and unit_scale(f) for f in schema["fields"]), where,
                            "Compact requires the original raw velocity field units, range and scale")
            entry["units"] = 1 if compact else probe("media", kind, record)[0]
            entry["unit_us"] = path["unit_us"]
        else:
            require("can_id" not in hop and not compact, where, "CAN flags on non-CAN binding")
            entry["units"] = 1
            wire_size = probe("media", kind, path["max_record"] if kind == "spi" else record)[0]
            entry["wire_bytes"] = wire_size
            entry["unit_us"] = clocked_service(path, wire_size) if kind in CLOCKED else path["unit_us"]
        require(0 < entry["unit_us"] <= LIMIT, where, "binding service time is unrepresentable")
        flow["path"].append(entry)
        path["work"].append((flow, entry, i))
        visited.add(other)
        previous = other
    require(previous == flow["target"]["runtime"], where, "path does not reach target owner")


def parse_flows(rows, runtimes, endpoints, types, links, probe, strict=False):
    flows, ids, bindings, folded_names = {}, set(), set(), set()
    for row in items(rows, "flows", minimum=1):
        required = ("name", "id", "kind", "source", "target", "path", "period_us", "traffic")
        fields(row, (*required, "execution") if strict else required,
               ("schema", "deadline_us", "lifetime_us", "dispatch_us", "jitter_us", "burst", "handler",
                "complete", "feedback", "reliable", "stream", "requires", "source_clock", "window"), "flows")
        key = name(row["name"], "flow.name")
        where = f"flow {key}"
        require(key.upper() not in folded_names, where, "C Flow identifier collides")
        folded_names.add(key.upper())
        kind = row["kind"]
        require(isinstance(kind, str) and kind in ENCODING, where, "unsupported Flow kind")
        id = integer(row["id"], 1, LIMIT, f"{where}.id")
        require(id not in ids, where, "duplicate Flow ID")
        ids.add(id)
        source = ref(endpoints, row["source"], where)
        target = ref(endpoints, row["target"], where)
        require(source["address"][0] == target["address"][0], where,
                "cross-domain Gateway must terminate and originate separate flows")
        binding = (tuple(source["address"]), tuple(target["address"]), kind)
        require(binding not in bindings, where, "ambiguous directed endpoint operation")
        bindings.add(binding)
        if kind in ("ack", "stream_feedback"):
            require("schema" not in row, where, "feedback kind carries no payload")
            schema, payload = None, 0
        else:
            schema = ref(types, row.get("schema"), where)
            require(schema["name"] in source["publish"] and schema["name"] in target["receive"], where,
                    "endpoints do not authorize the same Schema in this direction")
            payload = schema["size"]
        flow = {"name": key, "id": id, "kind": kind, "source": source, "target": target,
                "schema": schema, "payload_bytes": payload, "path": []}
        require(row["traffic"] in CLASS, where, "unknown traffic class")
        flow["traffic"] = CLASS.index(row["traffic"])
        for prop, default, lo, hi in (
            ("period_us", 0, 1, LIMIT), ("deadline_us", 0, 0, LIMIT),
            ("lifetime_us", 0, 0, LIMIT), ("dispatch_us", 0, 0, LIMIT),
            ("jitter_us", 0, 0, LIMIT), ("burst", 1, 1, 255),
            ("window", 1, 1, 2**31 - 1),
        ):
            flow[prop] = integer(row.get(prop, default), lo, hi, f"{where}.{prop}")
        require(not flow["lifetime_us"] or (kind == "sample" and flow["deadline_us"]), where,
                "only a timed SAMPLE can declare a source lifespan")
        if kind == "sample" and not flow["lifetime_us"]:
            flow["lifetime_us"] = flow["deadline_us"]
        require(not flow["deadline_us"] or ("dispatch_us" in row and
                flow["deadline_us"] <= flow["period_us"]), where,
                "timed Flow needs a dispatch bound and deadline <= period")
        flow["requires"] = row.get("requires", "trusted-link" if row["path"] else "local")
        require(flow["requires"] in (("trusted-link", "end-to-end") if row["path"] else ("local",)),
                where, "incompatible protection requirement")
        flow["source_clock"] = flag(row.get("source_clock", False), where)
        require(not flow["source_clock"] or (flow["requires"] == "end-to-end" and kind == "sample" and
                flow["lifetime_us"]), where, "a timed sample's source clock requires end-to-end protection")
        for prop in ("handler", "complete", "feedback"):
            if prop in row:
                flow[prop] = name(row[prop], f"{where}.{prop}")
        if strict:
            flow["execution"] = row["execution"]
        if kind == "sample":
            require("handler" in flow, where, "SAMPLE requires an application receive handler")
        if kind in ("event", "request"):
            require(all(k in flow for k in ("handler", "complete", "feedback")) and
                    "reliable" in row and flow["deadline_us"], where,
                    "reliable Flow needs receive/complete callbacks, feedback and a deadline")
            flow["reliable"] = retry_policy(row["reliable"], f"{where}.reliable")
            require(("ack" in flow["reliable"]) == (kind == "event"), where, "wrong ACK contract")
        else:
            require("reliable" not in row, where, "retry policy belongs to EVENT or REQUEST")
        if kind == "stream":
            require("stream" in row and "feedback" in flow and flow["deadline_us"], where,
                    "stream requires storage callbacks, feedback and a deadline")
            flow["stream"] = stream_policy(row["stream"], f"{where}.stream")
        else:
            require("stream" not in row, where, "stream policy belongs to STREAM")
        if flow["requires"] == "end-to-end":
            for ep in (source, target):
                require("security" in runtimes[ep["runtime"]]["capabilities"], where,
                        "secure endpoints need product security providers")
        for ep in (source, target):
            owner = runtimes[ep["runtime"]]
            if flow["deadline_us"]:
                require("clock" in owner, where, f"{owner['name']} needs a monotonic clock")
        if row["path"] or kind != "sample":
            owners = [runtimes[source["runtime"]]]
            if kind != "sample":
                owners.append(runtimes[target["runtime"]])
            require(all("send" in owner or owner.get("role") == "compact_publisher" for owner in owners),
                    where, "outbound flow needs a COPY adapter")
        on_wire(flow, links, runtimes, row, probe)
        unique(flows, key, flow, where)
    return flows


def pair_feedback(flows):
    kinds = {"request": "response", "event": "ack", "stream": "stream_feedback"}
    inbound = {}
    for flow in flows.values():
        where = f"flow {flow['name']}"
        if flow["kind"] in kinds:
            feedback = ref(flows, flow.get("feedback"), where)
            require(feedback["kind"] == kinds[flow["kind"]] and feedback["source"] == flow["target"] and
                    feedback["target"] == flow["source"] and feedback["requires"] == flow["requires"] and
                    feedback["deadline_us"], where, "feedback must be a timed reverse path of the matching kind and protection")
            unique(inbound, feedback["name"], flow["name"], where)
            policy = flow.get("reliable", flow.get("stream"))
            multiplier = policy["max_attempts"]
            flow["attempts"] = feedback["attempts"] = multiplier
            require(feedback["period_us"] <= flow["period_us"] and feedback["burst"] >= flow["burst"],
                    where, "feedback admission must cover the request rate and burst")
        else:
            require("feedback" not in flow, where, "only origin can name feedback")
    for flow in flows.values():
        if flow["kind"] in kinds.values():
            require(flow["name"] in inbound, f"flow {flow['name']}", "feedback has no origin")
        flow.setdefault("attempts", 1)


def admit_links(links, probe, origin_deadlines=None):
    for link in links.values():
        where = f"link {link['name']}"
        can_ids = {}
        utilization = Fraction()
        for flow, hop, _ in link["work"]:
            if "can_id" in hop:
                identifier = hop["can_id"]
                require(identifier not in can_ids, where, f"conflicting CAN ID {identifier:#x}")
                for prior in can_ids.values():
                    require(not (prior["compact"] or hop["compact"]) or
                            ((identifier ^ prior["can_id"]) & 0x03ffffff) != 0,
                            where, "Compact key reused at another priority")
                can_ids[identifier] = hop
            utilization += Fraction(hop["units"] * hop["unit_us"] * flow["attempts"] * flow["burst"],
                                    flow["period_us"])
        require(utilization < 1, where, f"reserved service fraction {utilization} exhausts the link")
        link["reserved_fraction"] = [utilization.numerator, utilization.denominator]
        for flow, hop, _ in link["work"]:
            if not flow["deadline_us"]:
                continue
            label = f"flow {flow['name']} on {link['name']}"
            require(link["proved"], label, "unknown FIFO or service bounds")
            # A multihop competitor may be released anywhere within its accepted
            # end-to-end deadline. Use that interval as additional arrival jitter.
            interference = []
            for peer, candidate, upstream in link["work"]:
                if peer is flow:
                    continue
                if "can_id" in hop and candidate["can_id"] > hop["can_id"]:
                    continue
                cost = candidate["unit_us"] * candidate["units"]
                if origin_deadlines is None:
                    require(not upstream or peer["deadline_us"], label,
                            f"unknown upstream jitter for {peer['name']}")
                    jitter = peer["jitter_us"] + (peer["deadline_us"] if upstream else 0)
                    burst = peer["burst"] * peer["attempts"]
                else:
                    # One token represents the entire originating operation,
                    # including all retry emissions. Charge the complete
                    # upstream release window, including a response source.
                    require(peer["deadline_us"], label, f"unknown upstream jitter for {peer['name']}")
                    cost *= peer["attempts"]
                    jitter = peer["jitter_us"] + peer["deadline_us"] + origin_deadlines.get(peer["name"], 0)
                    burst = peer["burst"]
                require(cost <= LIMIT and jitter <= LIMIT, label, "interference exceeds model representation")
                interference.extend((cost, peer["period_us"], jitter, burst))
            carry = link["carry_in_us"] + hop["units"] * hop["unit_us"] * (flow["burst"] - 1)
            limit = min(flow["deadline_us"], flow["lifetime_us"] or LIMIT)
            status, channel, bound = probe("admit", flow["period_us"], limit, hop["unit_us"], hop["units"],
                                           link["committed"], link["lower_unit_us"], carry,
                                           link["other_us"], *interference)
            require(status == 0, label, f"production admission refused (status {status})")
            hop["channel_us"] = channel
            hop["bound_us"] = bound


def spend(owner, **cost):
    for resource, amount in cost.items():
        owner["used"][resource] += amount


def admit_flows(runtimes, flows):
    streams = set()
    for flow in flows.values():
        where = f"flow {flow['name']}"
        source = runtimes[flow["source"]["runtime"]]
        target = runtimes[flow["target"]["runtime"]]
        size = flow["payload_bytes"]
        bound = None
        if flow["deadline_us"]:
            if "timing" in flow:
                bound = flow["timing"]["bound_us"]
            else:
                bound = flow["dispatch_us"] + sum(hop["bound_us"] for hop in flow["path"])
            require(bound < min(flow["deadline_us"], flow["lifetime_us"] or LIMIT), where,
                    "complete path reaches its deadline or maximum source age")
        flow["bound_us"] = bound
        for i, hop in enumerate(flow["path"]):
            record = hop["record_bytes"]
            spend(runtimes[hop["from"]], tx_records=1, copy_bytes=record * (1 if i == 0 else 2))
            spend(runtimes[hop["to"]], rx_records=1, copy_bytes=record)
        if flow["kind"] == "sample":
            spend(target, copy_bytes=size)
    for flow in flows.values():
        where = f"flow {flow['name']}"
        source = runtimes[flow["source"]["runtime"]]
        target = runtimes[flow["target"]["runtime"]]
        size = flow["payload_bytes"]
        if "reliable" in flow:
            policy = flow["reliable"]
            feedback = flows[flow["feedback"]]
            take = flow["bound_us"] + feedback["bound_us"] + policy["service_us"]
            require(max(flow["bound_us"], feedback["bound_us"]) < policy["residence_us"], where,
                    "request or feedback exceeds the exclusive handoff residence")
            span = policy["retry_span_us"] if policy["max_attempts"] > 1 else 0
            require(span + take < flow["deadline_us"], where,
                    "retry span and feedback cannot complete before the operation deadline")
            horizon = max(policy["retry_span_us"] + policy["residence_us"],
                          policy["service_us"] + policy["result_hold_us"])
            # A late first request and an early next release compress the
            # time between arrivals seen by the retained-history window.
            arrival_horizon = horizon + flow["jitter_us"] + flow["bound_us"]
            need = (1 + arrival_horizon // flow["period_us"]) * flow["burst"]
            require(policy["history"] >= need, where, f"history requires at least {need} slots")
            require(flow["source"]["node"] != flow["target"]["node"], where,
                    "reliable endpoints need distinct logical nodes")
        if "stream" in flow:
            stream = flow["stream"]
            key = (tuple(flow["source"]["address"]), tuple(flow["target"]["address"]), stream["id"])
            require(key not in streams, where, "stream ID is already bound")
            streams.add(key)
            feedback = flows[flow["feedback"]]
            require(flow["source"]["node"] != flow["target"]["node"] and
                    flow["traffic"] == feedback["traffic"], where,
                    "stream uses distinct logical nodes and one traffic class in both directions")
            require(max(flow["bound_us"], feedback["bound_us"]) < stream["residence_us"] and
                    size <= min(stream["window"], stream["total"]), where,
                    "stream block or feedback exceeds the accepted window/residence")
            for owner in (source, target):
                spend(owner, streams=1, copy_bytes=size)
    for owner in runtimes.values():
        owner["delivery"] = delivery_groups(owner, flows)
        for group in owner["delivery"]:
            plan = group["storage"]
            spend(owner, pending=plan["pending"], history=plan["history"],
                  copy_bytes=plan["pending"] * plan["request_capacity"] +
                  plan["history"] * (plan["request_capacity"] + plan["reply_capacity"]))
        for resource, used in owner["used"].items():
            have = owner["capacity"][resource]
            require(used <= have, f"runtime {owner['name']}", f"{resource} reservation {used} exceeds {have}")


def delivery_groups(owner, flows):
    groups = []
    common = ("retry_us", "retry_span_us", "residence_us", "result_hold_us", "max_attempts")
    for node in owner["nodes"]:
        bindings = []
        policy = None
        counts = {"pending": 0, "history": 0, "request_capacity": 0, "reply_capacity": 0}
        for flow in flows.values():
            if "reliable" not in flow:
                continue
            settings = {key: flow["reliable"][key] for key in common}
            feedback = flows[flow["feedback"]]
            forward = flow["source"]["node"] == node["name"]
            receive = flow["target"]["node"] == node["name"]
            if not (forward or receive):
                continue
            require(policy is None or policy == settings, f"node {node['name']}",
                    "one M4 delivery owner requires a common retry and residence contract")
            policy = settings
            bindings.append((flow, feedback, receive))
            counts["pending"] += flow["burst"] if forward else 0
            counts["history"] += flow["reliable"]["history"] if receive else 0
            counts["request_capacity"] = max(counts["request_capacity"], flow["payload_bytes"])
            counts["reply_capacity"] = max(counts["reply_capacity"], feedback["payload_bytes"])
        if bindings:
            require(max(counts["pending"], counts["history"]) <= 255, f"node {node['name']}",
                    "too many pending or retained operations")
            if "executor" in owner:
                require(len({flow["traffic"] for flow, _, _ in bindings}) == 1, f"node {node['name']}",
                        "mixed operation classes require distinct Delivery owners")
            groups.append({"node": node, "bindings": bindings, "storage": counts, "policy": policy})
    combined = sum(len(g["bindings"]) for g in groups)
    require(combined <= 255, f"runtime {owner['name']}", "too many M4 bindings")
    return groups


def load(source, directory, probe, *, fabric=False):
    from platforms import (budget_class_records, configure_platform, flow_timing, qualification)

    fields(source, ("format", "name", "runtimes", "nodes", "flows"),
           ("links", "schemas", "schema_file", "boards", "board_file", "devices", "qualification"), "deployment")
    require(type(source["format"]) is int and source["format"] in (1, 2), "deployment", "unsupported format")
    strict = source["format"] == 2
    require(strict or not (source.keys() & {"boards", "board_file", "devices"}), "deployment",
            "board and device declarations require input format 2")
    deployment = name(source["name"], "deployment.name")
    types = schemas(catalog_rows(source, directory, "schemas"), contract=fabric)
    runtimes = parse_runtimes(source["runtimes"], strict)
    nodes, endpoints = parse_nodes(source["nodes"], runtimes, types)
    links = parse_links(source.get("links", []), runtimes, probe, strict)
    flows = parse_flows(source["flows"], runtimes, endpoints, types, links, probe, strict)
    pair_feedback(flows)
    boards, devices, cpu = configure_platform(source, directory, runtimes, links, flows, probe,
                                               fabric=fabric) if strict else ({}, {}, {})
    origin_deadlines = {f["feedback"]: f["deadline_us"] + f["jitter_us"] for f in flows.values()
                        if "feedback" in f} if fabric else None
    admit_links(links, probe, origin_deadlines)
    if strict:
        for flow in flows.values():
            flow["timing"] = flow_timing(flow, runtimes, boards, devices, fabric=fabric)
    admit_flows(runtimes, flows)
    regions, partitions = budget_class_records(runtimes, flows, boards, devices) if strict else ({}, {})
    plan = qualification(source.get("qualification", {}), links, flows)
    return {"name": deployment, "source_format": source["format"], "types": types, "runtimes": runtimes,
            "nodes": nodes, "links": links, "flows": flows, "boards": boards, "devices": devices,
            "cpu": cpu, "regions": regions, "partitions": partitions, "qualification": plan}
