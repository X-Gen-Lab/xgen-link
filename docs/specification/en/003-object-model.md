# 003 Object model and ownership

A velocity endpoint can move from a chassis MCU to a different board. The application still submits a sample to its logical address. The deployment qualifies the latency, resources and protection of the new path. This specification assigns keys, assembly boundaries and one owner for each kind of mutable state. Field descriptions are logical. Allocation sizes depend on the target ABI and enabled capabilities.

## Objects and instance keys

| Object | Key and scope | Owned state and boundary |
| --- | --- | --- |
| Device | Product-managed physical identity, optional 128-bit UID | Supplies processors, reset domains, storage and drivers. It can host zero or more Runtimes. The UID may exist only in the control plane. |
| Runtime | Local handle within its execution domain | Its owner advances bounded queues, the node registry, ports, scheduling and routing. Separate Runtimes own separate mutable state. |
| Node | Logical node unique within a domain, keyed by `(domain:u16, node:u16)` | One activation binds one generation. Each node owns endpoints, quotas, transactions and callback context. Nodes can share a Runtime and interface. |
| Endpoint | A node-local `endpoint:u16` | Declares the schema, accepted semantics and borrowing rules for a static service or subscription. A receiver checks each kind against the declared set. |
| Interface | Index unique within a Runtime | Borrows a binding and driver context and owns local transmit and receive resources. One platform owner controls a physical controller. |
| Link | Deployment-scoped one-hop adjacency or shared medium | Defines MTU, neighbors, representations and link capabilities. Station addresses have meaning on this link. |
| Channel | `(link, direction, binding_channel)` | Allocates service opportunities, receive progress or credit. A channel can occupy one static table entry. Concurrent transfers determine the number of instances. |
| Flow | Deployment-unique `flow_id:u32` | Binds source and destination endpoints, kind, schema, QoS, time and security requirements. Each flow owns its sample ordering and quota state. |

An Endpoint submits through a Flow to a local queue or an Interface. Several Flows may map to one Channel if the combined scheduling and quotas meet every contract. A Flow can cross multiple Links with a separate Channel per hop. Revalidate admission before a route change. Delivery across Runtimes uses an explicit local link or IPC interface. [Addressing and routing](004-addressing.md) · [Scheduling admission](010-qos.md)

## Messages and admission

| Logical field | Type, interpretation and lifetime |
| --- | --- |
| source, destination | A unicast endpoint address contains `domain:u16, node:u16, endpoint:u16`. Group destinations use a tagged reference under the addressing contract. |
| kind, flow | The kind selects one of seven message semantics. A local Flow reference resolves under a deployment revision and may be reconstructed from a bound link context. |
| payload | Immutable byte view `(data, length_in_bytes)`. Check the schema and path bounds first. A zero length permits a null pointer. |
| identity, time, protection | Typed metadata required by the selected semantics. Presence is explicit. A numeric zero cannot establish a missing generation, timestamp or authentication claim. |

Aliases and static Flows may eliminate storage for derivable fields. Each submission declares COPY, BORROW or TRANSFER. COPY acquires independent bytes at local admission. BORROW grants read access until explicit release. TRANSFER conveys ownership on acceptance. Rejection leaves the caller's rights intact. A read-only callback view expires on return. Further queued work must acquire its own storage or a bounded reference first. [Resource contract](011-resource-model.md)

A same-Runtime destination also checks capacity, generation, policy and freshness before queueing work. The single owner invokes an endpoint on a subsequent execution step. Submission cannot recursively enter another node's business handler before return. The local path can omit serialization and hop integrity fields. Both paths expose the same admission, completion, cancellation and ownership semantics. [Execution model](012-execution-model.md)

## Binding visibility

A node proceeds through UNBOUND, ACTIVE, QUIESCING and DRAINED before returning to UNBOUND. The table defines what other objects can observe as a binding enters or leaves the registry. The complete transition guards and driver drain order are in the [lifecycle contract](015-lifecycle.md).

| Resource or entry point | Observable contract |
| --- | --- |
| Address and static endpoint table | Publish ACTIVE only after this activation has its address, generation, configuration and required quotas. A conflict or reservation failure releases provisional resources and preserves the prior registry. |
| New business and in-flight feedback | QUIESCING closes this node's new business ingress. Accepted work retains a settlement path. Sibling nodes and their shared interface continue to serve. |
| Buffers, callbacks and driver references | Retain storage while last access is unproven. Detach the binding in DRAINED and release the workspace after return to UNBOUND. |

Each queued item carries its intended destination generation or a local activation token verified at delivery. A new object cannot receive work left by an earlier activation. The product supplies static descriptors or immutable snapshots until the last borrow ends. To migrate a node, drain the old domain and isolate its traffic before publishing the new binding. [Lifecycle](015-lifecycle.md) · [Identity and generation](006-identity.md)

## Verification scenarios

1. Register nodes 10 and 11 on one Runtime and interface. Queue a local request from 10 to 11. The interface write count and handler count are both zero when submission returns. After a step that admits delivery, node 11 handles it once.
2. Exhaust node 10's in-flight quota. Its next reliable submission receives backpressure, and node 11 can still use its reserved quota. Count the shared Runtime packet slots and interface storage once each.
3. Reject new work for quiescing node 10. Unbinding must remain incomplete while the driver reads an old buffer. After rebinding with a fresh generation, deliver stale work. Node 11's count remains continuous and node 10's new handler count remains zero.

[中文](../003-object-model.md)
