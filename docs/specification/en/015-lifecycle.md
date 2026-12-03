# 015 Node generation, shutdown and recovery

A node can stop, rotate its generation and rebind independently within a Runtime. The product supplies a trusted new generation and its recovery policy. The Runtime accounts for each accepted transaction, payload, driver access, callback and release notification until its respective completion boundary.

## Node state machine

```text
UNBOUND ──publish binding──► ACTIVE ──close admission──► QUIESCING
   ▲                                                        │
   └────release binding──── DRAINED ◄────prove drain complete┘
```

| Current state | Permitted operations | Transition and failure |
| --- | --- | --- |
| UNBOUND | Prepare address, generation, endpoints, policy and resources. Validate Compact mappings and security associations | Publish ACTIVE atomically after validation and reservations succeed. Duplicate address, stale generation, missing capability or exhausted resource rolls back without exposing a partial binding |
| ACTIVE | Accept local submissions, route to local endpoints, deliver and run callbacks | The owner establishes a cutover point, closes new submissions and new application dispatch for this node, and enters QUIESCING |
| QUIESCING | Process already registered completions, cancellations, releases and bounded drain work | New work reports unavailability or is dropped under its binding contract. On drain timeout report unfinished shutdown, retain isolation and storage. Repeated stop advances the existing drain |
| DRAINED | Inspect the successful drain and release binding resources | Unregister and clear resources to enter UNBOUND. Rebinding the same address requires a validated new generation |

Each asynchronous ticket has a stable slot number and a local lease identifying that issue of the slot. Cross-node records also identify the node generation. The local lease width and reuse policy prevent issuing the same ticket while an old event can still arrive. The owner validates the identifier in a live ticket table before obtaining an object reference. A raw pointer to previously freed storage cannot establish this property. Check remote message identities, node generations and local tickets in their respective scopes. [Identity and sequencing](006-identity.md)

## From closed admission to final access

1. The owner gates submissions and dispatch for the node, marks it QUIESCING and withdraws its advertised availability. Complete or cancel accepted but undelivered work according to each Flow's drain policy. Preserve a settlement path for accepted work. Sibling nodes continue using their queues and interface quotas.
2. Disable device requests and interrupts that originate new work. Synchronize in-flight ISRs, other cores, worker queues and timer producers across the withdrawal barrier. If drain depends on completion interrupts, preserve a controlled completion lane or poll. On a shared bus, withdraw only the node's tickets and receive mapping. Other users of the physical interface can still run.
3. For each outstanding driver reference, obtain proof of final read/write completion or a provider-confirmed abort. Drain published completion events, callbacks and payload-release notifications. An operation may report cancellation or protocol timeout while a driver or another consumer still holds its buffer. A frame the controller could not abort can still reach the peer, which must recheck freshness and identity. [Execution and driver handoff](012-execution-model.md) · [Payload ownership](011-resource-model.md)
4. The security provider finishes cryptographic operations, authenticated feedback and asynchronous callbacks on the old key association and releases their last references. Preserve durable counters, receive replay state and generation allocation according to the security policy. Failure of a required durable update prevents rebinding that association. Erase retired temporary key material after its final user is gone. [Security model](014-security-model.md)
5. Enter DRAINED only after every applicable driver and asynchronous provider barrier has passed and all pending transactions, buffer references, callbacks and releases for this node are settled. Unregister readiness, timers and endpoints, then reclaim storage. Any old event still capable of arriving after UNBOUND carries only an identifier that can be checked safely. It cannot dispatch new work or release a new slot.

When a DMA engine, crypto operation or other provider cannot prove it has stopped accessing storage, quarantine its resources in QUIESCING and report the fault. A product may perform a documented reset that establishes an equivalent access barrier and then finish drain. The stop deadline triggers fault handling. On power-cycle recovery the boot path establishes device ownership, establishes a verified fresh generation and restores the durable replay state required by policy, then opens application ingress.

## Rebinding with old traffic in flight

Ordinary unicast uses a verified new generation and fresh local tickets. Nodes pinning a trusted peer must authorize its new generation before resuming dispatch. Old requests, responses and release events can affect only their original work. If Compact omits generation, reusing its channel requires a drained old mapping, a trusted binding change and exclusion of old frames for their maximum residence interval. Keep the mapping closed if any condition is missing. [Compact representation](008-compact-encoding.md)

Suppose node A has submitted a BORROW transfer on a shared interface. During stop, its cancellation callback can finish first. The subsequent final DMA read permits return of the buffer. Node B can deliver messages within its own quota meanwhile. Even when a new A occupies the same address and slot, a duplicate old ticket cannot release the new buffer. Reserving an asynchronous release record allows this sequence to progress with the ordinary queue full.

| Acceptance input | Required observation |
| --- | --- |
| Fail the last reservation during bind, then retry with the same configuration | The registry, quotas, callbacks and ownership are unchanged after failure. Publish ACTIVE once resources become available |
| After closing admission, receive a new request and one registered completion | The new request never enters the endpoint. The completion settles only the original ticket. The node's callback count remains fixed after DRAINED |
| A cancels before the final DMA read, then drain times out | Report one operation outcome. Original storage stays unavailable until the valid driver barrier, then is returned once |
| Rebind the same address to a new generation and deliver a delayed old response and completion | The new transaction completion count and the new slot's reference count stay unchanged. Node B in the same Runtime continues to receive service |

M2 verifies single-owner local operation and binding rollback. M3 adds driver drain with delayed, duplicate and missed wakeups. M4/M6 cover application deduplication and trusted generation changes. M8 observes IRQ synchronization, final DMA access, line drain, key storage and restart on a selected board.

[中文](../015-lifecycle.md)
