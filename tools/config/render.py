"""Render admitted tables for the SDK and XLink Studio."""
import json

from model import CAN, ENCODING
from xlink_schema import require, render as render_schemas


def json_text(value):
    return json.dumps(value, sort_keys=True, indent=2, ensure_ascii=False) + "\n"


def simple_schema(schema):
    return all(f["type"] in ("u8", "i16", "u16", "i32", "u32") and f["count"] == 1
               for f in schema["fields"])


def studio(deployment, types, owners, links, flows):
    """Project SDK-supported single-hop Classic/FD capabilities into Studio v2."""
    can = [link for link in links.values() if link["kind"] in CAN]
    result = {"format": 2, "revision": deployment, "links": [], "interfaces": [],
              "schemas": [], "flows": [], "bindings": [], "services": [], "devices": []}
    for link in can:
        result["links"].append({k: link[k] for k in ("name", "generation", "id")})
        result["interfaces"].append({"id": link["id"], "link": link["id"]})
    for schema in types.values():
        if simple_schema(schema):
            result["schemas"].append({**schema, "fields": [
                {k: f[k] for k in ("name", "type", "offset", "unit")} for f in schema["fields"]]})
    supported = set()
    for flow in flows.values():
        if (flow["requires"] != "trusted-link" or len(flow["path"]) != 1 or not flow["schema"] or
                not simple_schema(flow["schema"])):
            continue
        hop = flow["path"][0]
        link = links[hop["link"]]
        if link["kind"] not in CAN:
            continue
        mode = "compact" if hop["compact"] else "classic" if link["kind"] == "can_classic" else "fd"
        schema = flow["schema"]
        if flow["kind"] == "sample":
            result["flows"].append({"id": flow["id"], "kind": "SAMPLE", "schema": schema["id"],
                                    "version": schema["version"], "source": flow["source"]["address"],
                                    "destination": flow["target"]["address"], "requires": ["trusted-link"]})
            result["bindings"].append({"interface": link["id"], "flow": flow["id"], "mode": mode,
                                       "can_id": hop["can_id"], "generation": link["generation"]})
            supported.add(flow["name"])
        if "reliable" in flow and flow["traffic"] == 2:
            feedback = flows[flow["feedback"]]
            if (len(feedback["path"]) != 1 or feedback["path"][0]["link"] != link["name"] or
                    feedback["traffic"] != 1 or (feedback["schema"] and not simple_schema(feedback["schema"]))):
                continue
            policy = flow["reliable"]
            # Studio's current owner sizes its transfer-ID hold with a bound
            # in records/second and reserves up to 32 slots per service.
            slots = max(policy["history"], flow["burst"])
            rate = (999999 + flow["period_us"]) // flow["period_us"]
            if slots > 32 or 2 * policy["residence_us"] * rate > 126000000:
                continue
            service = {"id": flow["id"], "name": flow["name"], "kind": "RPC" if
                       flow["kind"] == "request" else "EVENT", "requires": ["trusted-link"],
                       "source": flow["source"]["address"], "target": flow["target"]["address"],
                       "request_schema": [schema["id"], schema["version"]], "interface": link["id"],
                       "mode": mode, "mapping_generation": link["generation"],
                       "forward_can": hop["can_id"], "feedback_can": feedback["path"][0]["can_id"],
                       "period_us": flow["period_us"], "slots": slots,
                       "silence_us": policy["residence_us"]}
            service.update({k: policy[k] for k in ("retry_us", "retry_span_us", "residence_us",
                                                  "result_hold_us", "max_attempts")})
            if feedback["schema"]:
                service["response_schema"] = [feedback["schema"]["id"], feedback["schema"]["version"]]
            else:
                service["ack"] = policy["ack"]
            if len(result["services"]) < 32:
                result["services"].append(service)
                supported.update((flow["name"], feedback["name"]))
    grouped = {}
    for owner in owners.values():
        interfaces = [link["id"] for link in can if owner["name"] in link["runtimes"]]
        members = [{"id": n["id"], "domain": n["domain"], "generation": n["generation"],
                    "endpoints": [e["id"] for e in n["endpoints"]]} for n in owner["nodes"]]
        grouped.setdefault(owner["device"], []).append({"name": owner["name"],
                                                        "interfaces": interfaces, "nodes": members})
    for device, runtimes in grouped.items():
        result["devices"].append({"name": device, "uid": device, "runtimes": runtimes})
    return (result if can else None), sorted(set(flows) - supported)


def encode_address(value):
    dom, node, endpoint, generation = value
    return f"{{ .domain = {dom}U, .node = {node}U, .endpoint = {endpoint}U, .generation = UINT64_C({generation}) }}"


def role_header(owners, flows):
    lines = [
        "/**", " * \\file            xlink_config.h", " * \\brief           Generated static deployment",
        " * \\author          X-Gen Lab", " */",
        "#ifndef XLINK_GENERATED_CONFIG_H", "#define XLINK_GENERATED_CONFIG_H", "",
        "#include <xlink/xlink.h>", "",
    ]
    for i, owner in enumerate(owners, 1):
        lines.append(f"#define XLINK_CONFIG_ROLE_{owner} {i}")
    lines.extend(("", "#ifndef XLINK_CONFIG_ROLE",
                  f"#define XLINK_CONFIG_ROLE XLINK_CONFIG_ROLE_{next(iter(owners))}",
                  "#endif", ""))
    lines += [f"#define XLINK_FLOW_{flow['name'].upper()} UINT32_C({flow['id']})" for flow in flows.values()]
    lines.extend(("", "#ifdef __cplusplus", 'extern "C" {', "#endif", "", "typedef struct {",
                  "    uint64_t generation;", "    uint16_t domain;", "    uint16_t node;",
                  "    uint16_t endpoint;", "} xlink_generated_address_t;", "",
                  "typedef struct {", "    uint64_t generation;", "    uint32_t can_id;",
                  "    uint32_t bound_us;", "    uint16_t link;", "    uint16_t from_role;",
                  "    uint16_t to_role;", "    uint16_t record_bytes;", "    uint8_t mode;",
                  "} xlink_generated_hop_t;", "",
                  "/* Modes in the static handoff table match this deployment's bindings. */",
                  "enum { XLINK_HOP_CLASSIC, XLINK_HOP_FD, XLINK_HOP_COMPACT, XLINK_HOP_UART, XLINK_HOP_UDP };",
                  "enum { XLINK_PROTECT_LOCAL, XLINK_PROTECT_TRUSTED, XLINK_PROTECT_END, XLINK_PROTECT_SOURCE_CLOCK };",
                  "",
                  "typedef struct {", "    xlink_generated_address_t source;",
                  "    xlink_generated_address_t target;", "    const xlink_generated_hop_t* hops;",
                  "    uint32_t id;", "    uint32_t period_us;", "    uint32_t deadline_us;",
                  "    uint32_t lifetime_us;", "    uint16_t schema;", "    uint16_t schema_version;",
                  "    uint16_t payload_bytes;", "    uint8_t kind;", "    uint8_t traffic;",
                  "    uint8_t protection;", "    uint8_t hop_count;", "} xlink_generated_flow_t;", "",
                  "extern const xlink_config_t xlink_generated_config;",
                  "extern const xlink_generated_flow_t xlink_generated_flows[];",
                  "extern const size_t xlink_generated_flow_count;", "",
                  "#ifdef __cplusplus", "}", "#endif", "",
                  "#endif /* XLINK_GENERATED_CONFIG_H */", ""))
    return "\n".join(lines)


def flow_tables(links, flows):
    if not flows:
        return ["const xlink_generated_flow_t xlink_generated_flows[1] = { { 0 } };",
                "const size_t xlink_generated_flow_count = 0;", ""]
    table = []
    pre = []
    modes = {"can_classic": "XLINK_HOP_CLASSIC", "can_fd": "XLINK_HOP_FD",
             "udp": "XLINK_HOP_UDP", "uart": "XLINK_HOP_UART"}
    for f in flows:
        fields = []
        if f["path"]:
            array = f"route_{f['name']}"
            pre.append(f"static const xlink_generated_hop_t {array}[] = {{")
            for hop in f["path"]:
                link = links[hop["link"]]
                a, b = hop["from"], hop["to"]
                mode = "XLINK_HOP_COMPACT" if hop["compact"] else modes[link["kind"]]
                pre.append(f"    {{ .generation = UINT64_C({link['generation']}), "
                           f".can_id = UINT32_C({hop.get('can_id', 0)}), "
                           f".bound_us = UINT32_C({hop['bound_us'] or 0}), .link = {link['id']}U, "
                           f".from_role = XLINK_CONFIG_ROLE_{a}, .to_role = XLINK_CONFIG_ROLE_{b}, "
                           f".record_bytes = {hop['record_bytes']}U, .mode = {mode} }},")
            pre.extend(("};", ""))
            fields.append(f".hops = {array}, .hop_count = {len(f['path'])}U, ")
        schema = f["schema"]
        if schema:
            fields.append(f".schema = {schema['id']}U, .schema_version = {schema['version']}U, ")
        protection = {"local": "XLINK_PROTECT_LOCAL", "trusted-link": "XLINK_PROTECT_TRUSTED",
                      "end-to-end": "XLINK_PROTECT_END"}[f["requires"]]
        if f["source_clock"]:
            protection = "XLINK_PROTECT_SOURCE_CLOCK"
        table.extend((f"    {{ .source = {encode_address(f['source']['address'])},",
                      f"      .target = {encode_address(f['target']['address'])},",
                      f"      .id = UINT32_C({f['id']}), .kind = {ENCODING[f['kind']]}, "
                      f".traffic = {f['traffic']}U, .protection = {protection},",
                      f"      .period_us = UINT32_C({f['period_us']}), .deadline_us = UINT32_C({f['deadline_us']}),",
                      f"      .lifetime_us = UINT32_C({f['lifetime_us']}), "
                      + "".join(fields) + f".payload_bytes = {f['payload_bytes']}U }},"))
    return pre + ["const xlink_generated_flow_t xlink_generated_flows[] = {", *table, "};",
                  "const size_t xlink_generated_flow_count = "
                  "sizeof(xlink_generated_flows) / sizeof(xlink_generated_flows[0]);", ""]


def kernel_tables(owner, samples, nodes):
    roles = [node for node in owner["nodes"]]
    owned = {n["name"] for n in roles}
    peers = {}
    for f in samples:
        for ep in (f["source"], f["target"]):
            if ep["node"] not in owned:
                peers[ep["node"]] = nodes[ep["node"]]
    roles.extend(peers.values())
    out = ["static xlink_kernel_node_t nodes[] = {"]
    out.extend(f"    {{ .id = {n['id']}U }}," for n in roles)
    out += ["};", "static const uint64_t generations[] = {",
            "    " + ", ".join(f"UINT64_C({n['generation']})" for n in roles), "};", ""]
    flow_ptr = ""
    if samples:
        fs, ss = ["static const xlink_kernel_flow_t samples[] = {"], ["static xlink_kernel_slot_t slots[] = {"]
        for f in samples:
            source, target = f["source"], f["target"]
            schema = f["schema"]
            timed = bool(f["deadline_us"])
            fs += [f"    {{ .id = UINT32_C({f['id']}), .source = {source['address'][1]}U, "
                   f".source_endpoint = {source['id']}U,",
                   f"      .destination = {target['address'][1]}U, .destination_endpoint = {target['id']}U,",
                   f"      .schema = {schema['id']}U, .size = {schema['size']}U, .window = UINT32_C({f['window']}),",
                   f"      .kind = XLINK_KERNEL_SAMPLE, .traffic_class = {f['traffic']}U, "
                   f".timed = {'true' if timed else 'false'},"]
            if target["node"] in owned:
                buffer = f"sample_{f['name']}"
                out += [f"static uint8_t {buffer}[{schema['size']}];"]
                ss.append(f"    {{ .data = {buffer}, .capacity = sizeof({buffer}),")
                if timed:
                    out += [f"static uint64_t expiry_{buffer};"]
                    ss.append(f"      .expires_us = &expiry_{buffer},")
                ss.append("    },")
                fs.append(f"      .receive = {f['handler']} }},")
            else:
                fs.append("    },")
                ss.append("    { 0 },")
        out += ["", *fs, "};", "", *ss, "};",
                f"static uint32_t sequences[{len(samples)}];", ""]
        flow_ptr = f"    .flows = samples, .slots = slots, .flow_count = {len(samples)}U,"
    out += ["static const xlink_kernel_config_t kernel = {", f"    .domain = {owner['domain']}U,",
            f"    .nodes = nodes, .node_count = {len(roles)}U, .peer_count = {len(peers)}U,"]
    if flow_ptr:
        out.append(flow_ptr)
    if "clock" in owner:
        out.append(f"    .now = {owner['clock']},")
    return out + ["};", ""]


def reliable_tables(owner):
    groups = owner["delivery"]
    pre, deliver, mapping = [], [], []
    for index, group in enumerate(groups):
        node = group["node"]
        label = node["name"]
        peers = []
        rows = []
        storage = group["storage"]
        pending, history = storage["pending"], storage["history"]
        for i, (f, feedback, incoming) in enumerate(group["bindings"]):
            local, remote = (f["target"], f["source"]) if incoming else (f["source"], f["target"])
            key = (remote["address"][1], remote["address"][3])
            if key not in peers:
                peers.append(key)
            reply = feedback["payload_bytes"]
            operation = "REQUEST" if f["kind"] == "request" else "EVENT"
            mode = (f".receive = {f['handler']}, .incoming = true" if incoming else
                    f".complete = {f['complete']}, .incoming = false")
            ack = f", .ack_stage = XLINK_CANONICAL_{f['reliable']['ack'].upper()}" if operation == "EVENT" else ""
            rows.extend((f"    {{ .peer = {peers.index(key)}U, .local_endpoint = {local['id']}U,",
                         f"      .peer_endpoint = {remote['id']}U, .kind = XLINK_CANONICAL_{operation},",
                         f"      .max_request = {f['payload_bytes']}U, .max_response = {reply}U,",
                         f"      .traffic_class = {f['traffic']}U, .feedback_class = {feedback['traffic']}U,",
                         f"      {mode}{ack} }},"))
            if not incoming:
                mapping.append(f"    {{ .id = UINT32_C({f['id']}), .delivery = {index}U, .binding = {i}U }},")
        pre += [f"static xlink_delivery_peer_t peers_{label}[] = {{"]
        pre += [f"    {{ .node = {id}U, .generation = UINT64_C({gen}) }}," for id, gen in peers]
        pre += ["};", f"static const xlink_delivery_binding_t binds_{label}[] = {{", *rows, "};",
                f"static xlink_delivery_t delivery_{label};"]
        req, reply = storage["request_capacity"], storage["reply_capacity"]
        if pending:
            pre += [f"static uint8_t pending_{label}[{pending}][{req}];",
                    f"static xlink_delivery_pending_t sends_{label}[] = {{"]
            pre += [f"    {{ .bytes = pending_{label}[{i}], .capacity = {req}U }}," for i in range(pending)]
            pre.append("};")
        if history:
            pre += [f"static uint8_t requested_{label}[{history}][{req}];"]
            if reply:
                pre += [f"static uint8_t replies_{label}[{history}][{reply}];"]
            pre += [f"static xlink_delivery_history_t retained_{label}[] = {{"]
            for i in range(history):
                response = f" .response = replies_{label}[{i}], .response_capacity = {reply}U," if reply else ""
                pre += [f"    {{ .request = requested_{label}[{i}], .request_capacity = {req}U,{response} }},"]
            pre.append("};")
        pre.extend((f"static const xlink_delivery_config_t delivery_cfg_{label} = {{",
                    f"    .generation = UINT64_C({node['generation']}), .node = {node['id']}U, "
                    f".domain = {owner['domain']}U, .identity = &identity_{label},",
                    f"    .peers = peers_{label}, .peer_count = {len(peers)}U, "
                    f".bindings = binds_{label}, .binding_count = {len(group['bindings'])}U,",
                    f"    .send = {owner['send']}," ))
        pre.extend(f"    .{k} = UINT32_C({v})," for k, v in group["policy"].items())
        if pending:
            pre.append(f"    .pending = sends_{label}, .pending_count = {pending}U,")
        if history:
            pre.append(f"    .history = retained_{label}, .history_count = {history}U,")
        pre += ["};", ""]
        deliver.append(f"    {{ .state = &delivery_{label}, .config = &delivery_cfg_{label} }},")
    pointers = []
    if deliver:
        pre.extend(("static const xlink_runtime_delivery_t deliveries[] = {", *deliver, "};", ""))
        pointers.append(f"    .deliveries = deliveries, .delivery_count = {len(deliver)}U,")
    if mapping:
        pre.extend(("static const xlink_runtime_reliable_t reliable[] = {", *mapping, "};", ""))
        pointers.append(f"    .reliable = reliable, .reliable_count = {len(mapping)}U,")
    return pre, pointers


def stream_tables(owner, streams):
    pre, rows = [], []
    for f, feedback in streams:
        policy = f["stream"]
        for incoming, local, remote in ((False, f["source"], f["target"]), (True, f["target"], f["source"])):
            if local["runtime"] != owner["name"]:
                continue
            label = f"{f['name']}_{'rx' if incoming else 'tx'}"
            pre.append(f"static uint8_t stream_bytes_{label}[{f['payload_bytes']}];")
            pre.append(f"static xlink_stream_t stream_{label};")
            if incoming:
                pre.extend((f"static const xlink_stream_receive_t receive_{label} = {{",
                            f"    .write = {policy['write']}, .finish = {policy['finish']},", "};"))
            pre.extend((f"static const xlink_stream_config_t stream_cfg_{label} = {{",
                        f"    .identity = &identity_{local['node']}, .send = {owner['send']}, "
                        f".buffer = stream_bytes_{label},"))
            if incoming:
                pre.append(f"    .receive = &receive_{label},")
            for side, addr in (("local", local), ("remote", remote)):
                _, node, endpoint, gen = addr["address"]
                pre.append(f"    .{side} = {{ .node = {node}U, .endpoint = {endpoint}U, .generation = UINT64_C({gen}) }},")
            pre.extend((f"    .domain = {owner['domain']}U, .stream_id = UINT64_C({policy['id']}), "
                        f".max_block = {f['payload_bytes']}U, .traffic_class = {f['traffic']}U,",))
            pre.extend(f"    .{k} = UINT32_C({v})," for k, v in policy.items() if k not in ("id", "write", "finish"))
            pre += ["};", ""]
            fid = feedback["id"] if incoming else f["id"]
            rows.append(f"    {{ .id = UINT32_C({fid}), .state = &stream_{label}, .config = &stream_cfg_{label} }},")
    if not rows:
        return pre, []
    return pre + ["static const xlink_runtime_stream_t streams[] = {", *rows, "};", ""], [
        f"    .streams = streams, .stream_count = {len(rows)}U,"]


def owner_code(owner, flows, nodes, links):
    own = owner["name"]
    relevant = [f for f in flows.values() if own in (f["source"]["runtime"], f["target"]["runtime"])]
    samples = [f for f in relevant if f["kind"] == "sample"]
    streams = [(f, flows[f["feedback"]]) for f in relevant if f["kind"] == "stream"]
    callbacks = {}
    receive_sample = "void {0}(void*, const xlink_kernel_flow_t*, const xlink_kernel_message_t*);"
    receive_reliable = "xlink_status_t {0}(void*, xlink_delivery_token_t, const uint8_t*, uint16_t);"
    complete = "void {0}(void*, xlink_delivery_token_t, xlink_status_t, uint8_t, const uint8_t*, uint16_t);"

    def callback(name, signature):
        require(name not in {"nodes", "generations", "samples", "slots", "kernel", "deliveries",
                             "reliable", "sequences", "streams"} and
                not name.startswith(("xlink_", "sample_", "expiry_", "route_", "peers_", "binds_",
                                     "delivery_", "identity_", "pending_", "sends_", "requested_",
                                     "replies_", "retained_", "stream_", "receive_")),
                f"runtime {own}", f"{name} conflicts with generated names")
        require(name not in callbacks or callbacks[name] == signature, f"runtime {own}",
                f"{name} has incompatible callback roles")
        callbacks[name] = signature

    uses = set()
    for f in relevant:
        if f["target"]["runtime"] == own:
            if f["kind"] == "sample":
                callback(f["handler"], receive_sample)
            if "reliable" in f:
                callback(f["handler"], receive_reliable)
                uses.add(f["target"]["node"])
            if "stream" in f:
                callback(f["stream"]["write"], "xlink_status_t {0}(void*, uint32_t, const uint8_t*, uint16_t);")
                callback(f["stream"]["finish"], "xlink_status_t {0}(void*, uint32_t);")
                uses.add(f["target"]["node"])
        if f["source"]["runtime"] == own:
            if "reliable" in f:
                callback(f["complete"], complete)
                uses.add(f["source"]["node"])
            if "stream" in f:
                uses.add(f["source"]["node"])
    if "clock" in owner:
        callback(owner["clock"], "uint64_t {0}(void*);")
    if "send" in owner:
        callback(owner["send"], "xlink_status_t {0}(void*, const xlink_canonical_record_t*, uint64_t);")
    out = [decl.format(fname) for fname, decl in callbacks.items()] + [""]
    out += [f"static xlink_messaging_identity_t identity_{node};" for node in sorted(uses)]
    out += kernel_tables(owner, samples, nodes)
    defs, m4 = reliable_tables(owner)
    stream_defs, ss = stream_tables(owner, streams)
    out += defs + stream_defs
    out += flow_tables(links, [f for f in flows.values()
                                     if f in relevant or any(own in (h["from"], h["to"]) for h in f["path"])])
    out += ["const xlink_config_t xlink_generated_config = {",
            "    .kernel = &kernel, .node_generations = generations,", *m4, *ss]
    if samples:
        out.append("    .sample_sequences = sequences,")
    if "send" in owner:
        out.append(f"    .send_sample = {owner['send']},")
    return out + ["};", ""]


def render(deployment, types, runtimes, nodes, links, flows):
    manifest = {
        "format": 1, "name": deployment, "schemas": list(types.values()), "nodes": list(nodes.values()),
        "runtimes": [{k: v for k, v in runtime.items() if k not in ("nodes", "used", "delivery")}
                     for runtime in runtimes.values()],
        "links": [{k: v for k, v in link.items() if k != "work"} for link in links.values()],
        "flows": [{**f, "schema": f["schema"]["name"] if f["schema"] else None,
                   "source": f["source"]["address"], "target": f["target"]["address"]}
                  for f in flows.values()],
    }
    studio_view, omitted = studio(deployment, types, runtimes, links, flows)
    manifest["studio"] = {"path": "studio.json" if studio_view is not None else None, "omitted_flows": omitted}
    budget = {"format": 1, "deployment": deployment, "evidence": "conditional_model",
              "storage": "Payload bytes and slot counts; verify ABI metadata, driver, stack and placement in the product ELF",
              "runtimes": {key: {"used": x["used"], "capacity": x["capacity"]} for key, x in runtimes.items()},
              "links": {key: x["reserved_fraction"] for key, x in links.items()},
              "bounds_us": {key: x["bound_us"] for key, x in flows.items()}}
    config = [
        "/**", " * \\file            xlink_config.c", " * \\brief           Generated static configuration",
        " * \\author          X-Gen Lab", " */", '#include "xlink_config.h"', "",
    ]
    for index, owner in enumerate(runtimes.values()):
        config.append(f"#{'elif' if index else 'if'} XLINK_CONFIG_ROLE == XLINK_CONFIG_ROLE_{owner['name']}")
        config.extend(owner_code(owner, flows, nodes, links))
    config += ["#else", '#error "Unknown XLINK_CONFIG_ROLE"', "#endif", ""]
    files = {"xlink_config.c": "\n".join(config), "xlink_config.h": role_header(runtimes, flows),
             "manifest.json": json_text(manifest), "resource_report.json": json_text(budget),
             **render_schemas(types)}
    if studio_view is not None:
        files["studio.json"] = json_text(studio_view)
    return files
