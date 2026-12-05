# 002 · Module contracts and capability composition

Each instance has one executor. A static deployment supplies logical identities, capacity limits and eligible egresses. An application submits a flow and a business value. The executor chooses local delivery or an admitted network path. Moving an endpoint preserves the message type, endpoint result and expiry contract.

```text
Application · Schema
          │
          ▼
Static Runtime assembly ──► Kernel ── bounded local slot ──► endpoint
          │
          └──► Messaging ── logical record ──► Codec and selected link
                                                    │
                                         Network forwarding if configured
```

The transmit and receive paths call Codec for sized byte operations. Time, storage, IRQ/DMA and wakeup providers belong to the product. The optional assembly advances existing owners within a work budget.

## What crosses each boundary

| Module | Input and exclusively owned state | Output and observable failure |
| --- | --- | --- |
| Application API and schema | Flow handle, named semantic operation and borrowed or transferred data. The schema owns field types, ranges, units, maximum length and version | Validated submission to Kernel or Messaging according to type. A field or length error returns before acceptance and leaves input ownership with the caller |
| Kernel | Local node generations, SAMPLE order cursors and bounded slots | Copies accepted work into a slot and defers endpoint delivery to the executor |
| Messaging | Event history, RPC pending and response state, stream credit. All state is scoped to node, generation and flow or transaction | Immutable logical message and stage-specific completion. Downstream backpressure preserves the identity and original deadline of accepted work |
| Network | Active domain, node and endpoint bindings, routes and eligible next hops | Local queue or egress, neighbor and hop lifetime. Missing route, policy refusal and expiry are distinguishable |
| Codec | Selected representation, immutable logical fields, sized output or read-only input | Exact length and recovered metadata on success. Missing required fields and unsupported guarantees are rejected |
| Transport and binding | Transport defines record handoff and computes time bounds. Each binding owns quotas and TX/RX progress and interprets its wire boundary | Admits a finite record and reports backpressure, next service time and last access. Only a complete reassembly reaches PDU input |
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

## Source modules and SDK components

`xlink::kernel` owns local nodes and static flows. `xlink::runtime` assembles Kernel, Messaging and the ports selected by the caller. Applications can request individual components. Security associations, authorization snapshots, adoption checks and forwarding each have their own state owner. [System architecture](../../architecture/en/README.md) · [Components and profiles](../../reference/en/README.md)

CAN framing, scheduling, reassembly and channel adaptation live in `src/bindings/can/`. Independent budget calculations live in `src/transport/`. UART and UDP share the record handoff contract and implement their own stream or datagram boundaries. Linux providers use the binding for their device. [Link bindings](../../guide/en/links.md) · [CAN public headers](../../../include/xlink/bindings/can)

The build host validates the deployment and schemas and generates static C configuration. Keep the manifest and resource report with the release. Optional Management installs authorized operational snapshots. The product qualifies its driver, clocks and storage. [Configuration tools](../../guide/en/configuration.md) · [Qualification](../../qualification/en/README.md)
