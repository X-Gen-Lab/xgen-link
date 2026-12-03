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

## Three paths through the system

1. **Same-chip sample.** The producer submits with COPY and may reuse its input after acceptance. A later executor step delivers it. The consumer checks its original age at adoption. Submitting never enters a sibling node on the same stack.
2. **Cross-link configuration RPC.** Messaging reserves capacity and allocates a request identity, Network selects a route, Codec produces an immutable PDU and Transport selects the next frame. The return path receives its own admission. Within retained history a lost response replays the original business result. Exhaustion distinguishes refusal from work already accepted.
3. **Cross-domain proxy.** A gateway terminates the ingress contract, authorizes a new downstream request and stores its identity association. The requester observes the business result declared by the proxy. An ordinary router modifies only the hop envelope. Next-hop acceptance cannot establish endpoint execution.

## Implementation mapping and acceptance

Named operations separate latest values, confirmable events, requests/responses and stream I/O. The portable core exposes submit, input, bounded progress and next wakeup to its owner. Consumer experiments in M1/M2 determine C symbols, object sizes and directories. Host ABI never defines bytes on the wire. Nexus can provide static ops and context, as can other ports honoring the same contracts.

Exercise a single-interface bare-metal leaf, two sibling nodes and a pure two-interface forwarder independently. Refuse a configuration, saturate a queue and remove a node while observing the remaining instances. Check allocations, bounded callbacks, returns and dependencies in the linked image. See [object keys](003-object-model.md), [executor budgets](012-execution-model.md) and [last access on shutdown](015-lifecycle.md).
