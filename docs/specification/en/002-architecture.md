# 002 · Module contracts and capability composition

Each instance has one executor. A static deployment supplies logical identities, capacity limits and eligible egresses. An application submits a flow and a business value. The executor chooses local delivery or an admitted network path. Moving an endpoint preserves the message type, endpoint result and expiry contract.

```text
Application / schema ──submit──► Messaging ──logical message──► Network
                                    ▲                           ├── Local bounded queue ─► endpoint
                                    │                           └── route and representation
                              endpoint feedback                          │
                                                              Codec ⇄ Transport ⇄ Link driver
                                                                                      │
Static tables or trusted control plane ──validate and install──► Runtime              next hop
```

Receive and transmit paths call the codec as needed. It consumes bytes, context or logical fields. Encoding cannot change a generation, reserve a transaction or call a driver. The platform and OS supply time, storage, completion events and transport capabilities to the instance. The core owns no system thread.

## What crosses each boundary

| Module | Input and exclusively owned state | Output and observable failure |
| --- | --- | --- |
| Application API and schema | Flow handle, named semantic operation and borrowed or transferred data. The schema owns field types, ranges, units, maximum length and version | Validated submission to Messaging. A field or length error returns before acceptance and leaves input ownership with the caller |
| Messaging | SAMPLE order cursor, event history, RPC pending and response state, stream credit. All state is scoped to node, generation and flow or transaction | Immutable logical message and stage-specific completion. Downstream backpressure preserves the identity and original deadline of accepted work |
| Network | Active domain, node and endpoint bindings, routes and eligible next hops | Local queue or egress, neighbor and hop lifetime. Missing route, policy refusal and expiry are distinguishable |
| Codec | Selected representation, immutable logical fields, sized output or read-only input | Exact length and recovered metadata on success. Missing required fields and unsupported guarantees are rejected |
| Transport and binding | Quotas, queues and TX/RX progress per Channel. The binding interprets physical frames, MTU, arbitration and schedulable boundaries | Admits a finite record and reports backpressure, next service time and last access. Only a complete reassembly reaches PDU input |
| Platform providers | Monotonic time and error bounds, drivers/IRQ/DMA, keys, persistent storage and executor wakeup have distinct provider owners | Explicit completion or error. The port satisfies device-specific revocation, drain, cache coherence and restart contracts |
| Runtime and control plane | Runtime owns the active deployment, shared capacities and work budget. The optional manager owns candidate configurations, discovery hints and policy | Installs a fully validated configuration as one change. Failure retains the last valid snapshot and may suspend an affected flow |

These are responsibilities. An 8-bit leaf can call a fixed schema and Compact codec directly using a constant flow table. Its image can omit a general router, transaction pool and task. A pure forwarder can hold only network and binding state. A deployment budgets RAM and execution time for each enabled capability.

## Capability composition and admission

| Capability | Preconditions | Mutable state or cost |
| --- | --- | --- |
| Local SAMPLE | Registered target, bounded delivery queue, generation and ordering evidence | Per-tracked-flow cursor and up to the contracted number of pending values |
| Trusted Compact SAMPLE | Matching static bindings, exclusion of old frames, suitable schema and record size | Per-flow sequence and binding generation, link record or driver mailbox |
| Reliable event and RPC | Bounded time, peer identities, retry and feedback paths, representation carrying all required identities | Initiator pending slots, peer history and response storage, reserved feedback capacity. Stop-and-wait can use one slot |
| Stream | Trusted session, offset range, window, credit and termination contract | Per-stream progress and bounded unacknowledged bytes. Resumption additionally needs durable progress and object identity |
| Routing | Eligible ingress/egress bindings, recoverable destination, remaining hops and admitted path capabilities | Route/neighbor state and per-hop queues. Group forwarding separately budgets bounded duplicate state |
| Timely delivery | Finite bounds for relevant CPUs, mailboxes, channels, reception and application adoption | Per-admitted-flow quota and scheduler state, time level sufficient for the age contract |
| End-to-end security | Representation carrying verification material, trusted and authorized peers, independent cryptographic counter and key storage | Security associations, replay state and authentication overhead. Providers perform encryption and decryption when required |
| Discovery, management, trace | Explicit control-plane capability, authorization and quota | Bounded work queues, leases or counters. Static deployments may use read-only tables alone |

Assembly resolves the deployment, checks schema and capability intersection, validates each hop's MTU, trust and time, reserves quotas, then installs and activates. A flow identifies endpoints, semantics, representation, maximum payload, ownership, time and security requirements, traffic envelope and overflow behavior. A missing mandatory property returns a refusal identifying the flow and failed condition. Rerouting requires fresh admission. The data plane reads an immutable validated table.

### From manifest to static configuration

A deployment manifest lists nodes, endpoints, interfaces, links and flows. Each flow names a versioned schema, resource quotas, traffic envelope, clock assumptions and trust requirements. An endpoint can select fixed layout, TLV, CBOR, Protobuf or raw bytes for its payload. A host generator may emit read-only C tables, schema codecs, Linux mappings and channel budgets. Address or CAN-channel conflicts, mismatched schemas, a missing reliable feedback path, a payload above path MTU without segmentation, or unadmitted resources or deadlines identify the offending entry and prevent generation of an activatable configuration. The integrator supplies target-ABI link results, observed stack and board parameters. A Micro Leaf needs only the compiled constants.

## Three paths and their delivery milestones

1. **Same-chip sample (shipped in M2).** The producer submits with COPY and may reuse its input after acceptance. A later executor step delivers it. The consumer checks its original age at adoption. Submitting never enters a sibling node on the same stack.
2. **Remote configuration RPC (M4).** Messaging reserves a pending slot and the original request identity. Codec produces the immutable PDU. M5 Network selects the next hop from its static manifest, and Transport schedules each hop's frames. The return path receives its own admission. Within retained history a lost response replays the original business result. Exhaustion distinguishes refusal from work already accepted.
3. **Cross-domain proxy (M5).** A gateway terminates the ingress contract, authorizes a new downstream request under the trusted deployment and stores its identity association. The requester observes the business result declared by the proxy. An ordinary router modifies only the hop envelope. Next-hop acceptance cannot establish endpoint execution.

## Source modules, dependencies and installed components

SDK 2.4 provides portable components, Linux SocketCAN and an optional Linux security port. M2–M5 cover local samples, bounded CAN, reliable delivery and streams, static routing, multicast and authorized cross-domain RPC. M6 supplies clock intervals, D1/D2 protection, policy snapshots and adoption checks. The package exposes the following components. [Package selection](../../../cmake/XLinkConfig.cmake.in)

| Operation | Responsibility and state owner | Source |
| --- | --- | --- |
| Submit a local flow or stop one node | `xlink::kernel` validates the static deployment, owns transitions for nodes, generations and local slots, and dispatches on a later step | [Local runtime](../../../src/runtime/kernel.c) · [Address partition](../../../src/runtime/partition.c) |
| Encode or validate one record independently | `xlink::codec` takes fields, lengths and caller-provided storage. Canonical A checks the hop envelope and PDU CRCs. Compact interprets a sequence and four payload bytes. The decoded payload borrows the input | [Canonical](../../../src/codec/canonical/record.c) · [Compact](../../../src/codec/compact/sample.c) |
| Admit an incoming record to a local flow | The runtime endpoint adapter in `xlink::endpoint` looks up the static binding, checks generations, trust and freshness, calls the codec and copies the admitted payload into the local slot | [Endpoint adapter](../../../src/runtime/endpoint.c) · [Public interface](../../../include/xlink/runtime/endpoint.h) |
| Schedule at a frame boundary, reassemble or calculate blocking | `xlink::transport` owns channel credit, TX cursors, RX slots and driver borrows. It accepts a bounded span of record bytes | [TX](../../../src/transport/tx.c) · [RX](../../../src/transport/rx.c) · [Admission](../../../src/transport/budget.c) |
| Hand off a CAN frame | The CAN binding in `xlink::transport` interprets the extended ID, DLC, segment header and last-frame padding. The fixed publisher in `xlink::endpoint` checks the trusted binding and offers a Compact sample to a synchronous copy port | [CAN frames](../../../src/bindings/can/frame.c) · [Fixed publisher](../../../src/bindings/can/publisher.c) |
| Deliver reliable events, RPC and bounded streams | `xlink::messaging` owns pending operations, retained histories, absolute credit and the local copying mailbox. | [Delivery SDK](m4-delivery.md) |
| Map a reliable operation to CAN | `xlink::messaging_can` binds delivery to a static CAN channel and submits Canonical records to the raw transport. | [CAN assembly](m4-delivery.md) |
| Route within one domain or admit a local destination | `xlink::network` owns route and group tables, duplicate history, hop allowance and forwarding slots | [Router](../../../src/network/router.c) |
| Bind router hops to CAN | `xlink::network_can` validates incoming lane mappings and admits copies on the next hop | [CAN routing adapter](../../../src/network/can.c) |
| Proxy RPC across domains | `xlink::gateway` validates both bindings and authorization and retains bounded transaction associations and reply budgets | [Gateway](../../../src/network/gateway.c) |
| Exchange CAN frames on Linux | `xlink::socketcan_transport` maps frames to nonblocking CAN_RAW operations. The product owns the descriptor and its shutdown sequence | [Linux port](../../../ports/linux/socketcan.c) |
| Convert source time and uncertainty | `xlink::time` stores a clock map and computes T1–T4 evidence | [Clock interface](../../../include/xlink/time/clock.h) |
| Seal a record and verify a protected direction | `xlink::security` owns leases and replay state and calls cryptographic and trusted recovery providers | [Association interface](../../../include/xlink/security/session.h) |
| Publish a validated snapshot | `xlink::management` validates versions and leases and keeps discovery candidates in a separate table | [Snapshot interface](../../../include/xlink/management/snapshot.h) |
| Adopt a protected record under current policy | `xlink::assurance` combines authenticated identity, age and authorization, with a single-slot queue and checks before the callback | [Admission and adoption](../../../include/xlink/security/assurance.h) |
| Seal and recover counters on Linux | Optional `xlink::security_linux` provides OpenSSL 3 and a durable file counter store | [Provider interface](../../../include/xlink/ports/linux/security.h) |

An installed application can import `kernel`, `codec` or `transport` independently. The `endpoint` component links all three. The Linux `socketcan_transport` component links only `transport`. A fresh build with `-DXLINK_BUILD_TRANSPORT=ON -DXLINK_BUILD_CODEC=OFF` packages the kernel, raw transport and any available system port. CI relocates the installation and requests each component in separate C and C++ applications. It checks the imported targets and runs each consumer. [Install acceptance](../../../tests/integration/install.cmake) · [Component isolation checks](../../../tests/integration/consumer/CMakeLists.txt)

All installed components use the result codes in `<xlink/base/status.h>`. Runtime endpoints and CAN publishers share the trust and clock requirements in `<xlink/base/requirements.h>`. [Status codes](../../../include/xlink/base/status.h) · [Endpoint requirements](../../../include/xlink/base/requirements.h)

Section 48 of the original design groups source by responsibility. Section 49 defines dependency direction. The current `runtime` owns local node lifecycles and dispatch. Single-hop state is organized by TX, RX and admission, while `ports/linux` owns the CAN_RAW system calls. FreeRTOS and Zephyr tasks assemble the kernel in `examples/multi_node`. Contract, integration and parser tests have separate entry points. [Multi-node deployments](../../../examples/multi_node) · [Realtime control example](../../../examples/realtime_control) · [Contract tests](../../../tests/contract) · [Integration tests](../../../tests/integration) · [Parser fuzzing](../../../tests/fuzz/codec_fuzz.c)

A same-chip producer can include `<xlink/runtime/kernel.h>` and link `xlink::kernel`. An offline tool reading a reassembled Canonical CAN record can link just `xlink::codec`. A runtime admitting traffic for a remote node also looks up the flow, checks generations and schedules the eventual callback. [Local example](../../../examples/multi_node/main.c) · [Standalone codec contracts](../../../tests/contract/test_codec.c) · [Endpoint integration](../../../tests/integration/test_transport_endpoint.py)

`messaging` links the codec. `messaging_can` links messaging and raw transport. `network` depends on Codec. `network_can` combines Network and raw Transport, and `gateway` depends on Messaging. M6 `management` depends on Time, `security` depends on Codec, and `assurance` combines Security and Management. The M7 reference application in `examples/robot/` composes these components. It identifies state owned by the fixed leaf, controller, configuration service and Linux relay and records the bytes exchanged between them. M8 qualifies hardware last access, control deadlines and nested interrupt margins on a product board. [M7 roles and paths](m7-deployment.md) · [Milestones and acceptance](README.md)
