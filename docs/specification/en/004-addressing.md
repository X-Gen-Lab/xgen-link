# 004 Logical addressing and routing

An endpoint keeps its application address when its node moves to a different board. A Runtime resolves that address through an admitted deployment into a local queue, an interface and next hop, or an explicitly addressed gateway service. Instance ownership, generation and permission each have a separate check. [Object model](003-object-model.md) · [Identity](006-identity.md) · [中文](../004-addressing.md)

## Names and scope

| Object | Type and valid range | Owner and lookup |
| --- | --- | --- |
| Device identity | Optional 128-bit UUID or credential-bound hardware identifier | The management plane registers the physical device. One device may own several addresses. Ordinary traffic may omit this identifier. |
| Logical node | `(domain:u16, node:u16)`, both in 1 through 65535 | Deployment enforces uniqueness within the domain. A second claim on an active node is rejected. Deployment management or trusted enrollment resolves conflicts across devices. |
| Logical endpoint | `(domain, node, endpoint:u16)`, endpoint in 1 through 65535 | Registration binds an endpoint to its allowed messages, schema and flows on that node. Zero is reserved. Data-plane lookups use concrete fields. |
| Group destination | Explicit `GROUP(domain, group, endpoint)` with a nonzero u16 group number | The group directory has its own namespace. A source must be unicast. Group delivery and trusted membership require explicit configuration. |
| Flow | Deployment-scoped `flow_id:u32` | Binds the parties, endpoints, semantics, schema, resources and permitted paths. The representation determines whether the ID is carried or implied by a channel. |
| Adjacent station | `(runtime, interface, link_address)` | The binding interprets the link address. Another link can reuse the same station or channel number. |

For example, `1/0x0101/0x0040` addresses `1/0x0102/0x0041`. Deployment can place both nodes on one Runtime or reach the latter through a CAN neighbor. The application observes the same identity and business completion contract. Changing the path requires a fresh check of deadlines, MTU and trust boundaries. The M1 Canonical vectors encode same-domain unicast. M5 recovers the destination kind from distinct GROUP_SAMPLE and GROUP_EVENT types. [Canonical encoding](007-canonical-encoding.md)

## Unicast lookup and forwarding

A configured route specifies the domain, destination node interval, outbound interface, next hop, cost, unique stable entry number, eligible flows and path admission revision. An optional lease uses a local monotonic clock and expires at `now >= expiry`. A directly attached leaf can compile its only mapping as a constant. Static trees, stars and buses can use the same selection rule. Rings and mixed topologies also need a per-hop bound.

1. Check the representation, ingress interface, source and destination kind. A packet claiming a local source on an external link must match the deployed ingress binding. A cross-domain operation must address an authorized gateway endpoint in the ingress domain. Reject an ordinary packet carrying a foreign domain.
2. A node assigned to this Runtime terminates lookup even while its registration is withdrawn. Check the active generation, endpoint, flow and permissions before admitting work to the bounded local queue. An unknown endpoint, a withdrawn node or a mismatched expected generation ends processing there. Reliable and side-effecting operations establish the expected recipient generation from the protected message or an isolated trusted binding. [Message semantics](005-message-semantics.md) · [Lifecycle](015-lifecycle.md)
3. With forwarding enabled, select live, admitted, same-domain routes for the flow. Exclude an immediate return to the same ingress neighbor. Forwarding on a shared bus through the same interface to a different station requires deployment permission. Prefer an exact node, then the narrowest matching interval, then a default. Break ties by increasing cost and stable entry number. Report unreachable if none qualify. The data plane reads a complete immutable snapshot.
4. `hops` is the number of Router forwards still permitted. A final local destination accepts zero. A forward requires a positive input and emits `hops−1` to the next hop. Backpressure retains the same unit of work and its computed outbound value across retries. Each hop replaces link addresses and hop integrity fields and preserves the bytes of the end-to-end PDU. Expiry releases the resources held by the network layer.
5. When the primary link goes down, admit an alternate only after checking the flow's complete PDU or segmentation requirements, security level, time or residence bound, rate and worst-case blocking on that path. Drain or fail work already owned by the old path according to its final-access contract. Retransmission follows the message semantics. A change to the path's availability revision invalidates its prior admission result. [Transport](009-transport.md) · [Flow admission](010-qos.md)

A same-domain Router needs only bounded packet slots, neighbors and routes. A cross-domain Gateway terminates the upstream operation, checks permission, and creates a new downstream transaction with its own downstream identity and credentials. It reserves a bounded correlation entry until the upstream terminal outcome or contract deadline. Its downstream deadline must fit the remaining upstream budget. Deployment verifies an acyclic proxy mapping or consumes a finite, trusted proxy-depth budget at each gateway, so originating a new transaction cannot reset the forwarding bound. The gateway endpoint defines the business result, timeout and partial outcome visible upstream. A device that forwards immutable end-to-end ciphertext needs only hop-level trust. A device that decodes, translates or removes authenticated fields must be authorized as a gateway in both trust domains. [Security model](014-security-model.md)

## Group delivery and capacity

A group flow declares a distribution tree, permitted upstream, local members and bounded downstream set. It admits SAMPLE or best-effort EVENT as specified by the deployment. Each output acquires a distinct borrow or reference. A mandatory all-branch admission reserves all descriptors before publishing any work. A flow that permits dropped branches counts these separately. Later per-hop failures can still produce partial receipt. Products requiring an outcome per recipient use bounded unicast transactions.

Redundant ingress requires detection of the same logical message throughout the maximum old-packet residence interval. The key includes domain, source node and generation, message identity and group. A SAMPLE may use its flow-scoped sample sequence under the comparison-window contract. Reserve a record before first fanout. A duplicate produces no new output. Refuse new work when the duplicate table is full. A representation without recoverable identity qualifies only on a verified acyclic tree with one ingress parent per node. Deployment caps route count `R`, group count, fanout `F`, duplicate records and transit slots separately. A linear lookup checks at most `R` entries. One fanout enqueues at most `F` branches. Charge both to the execution budget. [Resource model](011-resource-model.md)

## Acceptance cases

| Input and fault | Required observation |
| --- | --- |
| Local node 0x0102 lacks endpoint 0x0041 and a default route exists | One business failure, zero default-link transmissions. |
| Ingress `hops=1`, next hop busy once and accepting on retry | Both attempts carry zero. A terminal receiver may deliver. An intermediate station makes zero further forwards. |
| An exact route and a containing interval match. Remove the exact route. The interval path only supports trusted cleartext Compact | A flow requiring end-to-end authentication reports unreachable or unadmitted. No cleartext submission occurs. |
| The same group message arrives on two branches and a unicast route is misconfigured in a ring | The recognized group duplicate produces no new branches. Conforming Routers bound unicast forwarding by the initial hop count. |
| A logical node moves to a new board and receives a command for its old recipient generation | The new endpoint observes no side effect. A request admitted for its new generation may be delivered. |

Run `python3 docs/specification/vectors/check_contracts.py` to reproduce ROUTE-ADMISSION. The M5 production exercises record the per-hop allowance and selected egress, suppress group duplicates and check delivery counts on a lossy multi-hop path. [Deployment and acceptance](m5-network.md) [Contract vectors](../vectors/contracts.json)
