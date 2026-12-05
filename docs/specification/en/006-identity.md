# 006 Generations, message identity and replay boundaries

Equal numbers can belong to different nodes, Flows or purposes. Resolve the scope and current binding before interpreting a value. M0 fixes the scopes, matching rules and lifetimes below. Experimental field widths support M1 prototype comparisons.

## Identity spaces and comparison keys

| Space | Comparison key and issuer | Reuse and state ownership |
| --- | --- | --- |
| Generation | `(domain, node, generation)`. The identity owner establishes a nonzero generation for each activation of a logical node | A new generation must be distinguishable from any incarnation with surviving traffic, transactions, persistent authority or keys. Sibling nodes on a Device may rotate independently. |
| Sample Sequence | `(source_node, source_generation, flow_id, sequence)`. The source Flow allocates independently. The receiver binds the destination and expected generation in the same deployment | Conditional modular wrap is allowed. Each receiving Flow retains a reference-present flag and the last accepted value. |
| Message ID | `(source_node, source_generation, message_id)`. The source node of an identifiable message allocates the value. The source node key includes its domain | Distinct logical messages in one generation cannot share an ID. Retries preserve the message ID and semantic bytes. A reply has a separate identity issued by the responder. |
| Transaction ID | `(requester_node, requester_generation, transaction_id)`. The requesting node allocates the value | Bind both Endpoints, the target generation, operation and request contents. The server deduplicates and the client correlates a RESPONSE using this key. Matching only a port or number is insufficient. |
| Security Counter | Counter within the security association defined by actual key material, direction and nonce prefix. The protecting sender allocates it | Nonces must be unique under the key and prefix. Sender counter allocation and the receiver replay window are independent of business generations, transactions and time. |

STREAM additionally identifies a transfer by its originator, direction, both bound generations and Stream ID. Offsets count bytes. The application issues a durable transfer identifier for recovery across a restart and verifies it with the content identity and authorization. [Message semantics](005-message-semantics.md)

The Canonical prototype represents Generation, Message ID and Transaction ID with u64. Sample Flows may evaluate u16 or u32, with u32 in the Classic CAN candidate. Generation reserves zero. Sample, message and transaction numbers may all be zero. Presence is separate. The sender allocates each space independently. An exhausted message or transaction space refuses new operations pending rotation. A sample sequence may wrap under the window rules below. An exhausted security counter requires a new unique nonce space for the association. A reliable retry or replayed result preserves its logical identity. When a protected retry must reach the peer's reliable layer, seal it with a fresh security counter. The receiver may reject bytewise replay of old ciphertext. [Canonical candidate](007-canonical-encoding.md) · [Security contract](014-security-model.md)

## Establishing and retiring generations

1. Choose a trusted generation source before activation. Options include a rollback-resistant persistent monotonic counter, an authorized unique lease or a random value with an acceptable collision probability over the specified fleet and lifetime. Reserve persistent values atomically before using them. A storage failure prevents activation. A random scheme must state its entropy source, collision risk and recovery.
2. A manager or trusted static binding gives the peer the source and target generations and configuration revision. A data packet claiming a new generation cannot replace the active binding. A request with potential side effects must prove the intended target generation, either explicitly in the encoding or through a context that isolates old traffic.
3. Stop new work, terminate or drain old pending operations, callbacks and driver borrows, and close the old binding. A Compact link whose frames omit generation must quiesce both ends, drain every old queue and controller and wait out the bounded network residence time before activation. Alternatively use a new channel that isolates all in-flight old frames. Without evidence the binding stays closed.
4. Establish the new binding, then initialize the affected Flow sequence references and operation allocators. Both identities, generations, endpoints, operation kind and protection policy must match before touching a pending transaction or business state. Other nodes retain their own transactions and quotas. [Compact representation](008-compact-encoding.md) · [Lifecycle](015-lifecycle.md)

For example, node 10 generation 7 opens transaction 0 to node 11 generation 3. After rotation node 10 generation 8 can allocate transaction 0 again. A late RESPONSE from the same responder with the same ports and number still references requester generation 7 and cannot settle the new transaction. Conversely, if only node 11 rotates, an old REQUEST addressed to generation 3 cannot run the business operation on generation 4.

## Modular sample sequences

For width w compute `d = (incoming − last) mod 2^w` with unsigned modular arithmetic. The first valid sample in an active binding and generation establishes a reference. Subsequently d = 0 is a duplicate, `0 < d < 2^(w−1)` is newer, and the remaining values are old or exactly half-range. Reject the ambiguous half-range. Only an identity-checked, fresh, admissible sample can advance last. Invalid input cannot advance the watermark before rejection.

Prove that any two samples eligible for comparison differ at the source by strictly less than half the space. A conservative check is `B + ceil(r × L) < 2^(w−1)`. B is the sample burst, r the peak issue rate and L covers maximum stale-frame residence and the longest period a receiver can keep a reference. When a long outage invalidates this bound, stop ordering against the old reference. Recover through a trusted rebind or verifiable synchronization point. At T0/T1 receipt time and sequence supply only locally observed order. Source age requires a separate argument. [Time contract](013-time-model.md)

At 1,000 new allocations per second a full u16 space lasts about 65.54 seconds, u32 lasts 49.71 days and u64 about 585 million years. The usable ordering window is strictly smaller than half the space. Independent reliable and sample spaces let high-rate sampling wrap separately.

## Capacity and verification traces

Allocate state only for enabled capabilities and admitted peers, Flows, transactions and security associations. Budget the generation binding table, sample references, sender pending slots, receive history, durable counter reservations and replay windows separately. If no eligible slot or trusted generation is available, refuse new work and preserve the old binding and live history. [Resource budget](011-resource-model.md)

- **SAMPLE-ORDER**. With w=32 and last=`0xfffffffe`, accept `0xffffffff` followed by zero. Reject subsequent 0, `0x80000000` and `0xffffffff` as duplicate, half-range-ambiguous and old respectively. A sample numbered 1 at its expiry leaves last at zero. Reject a rebind without old-frame isolation. Once isolation is proven, zero may be the new generation's first sample.
- **RPC-CLIENT**. A pending transaction 0 from a new generation receives an old RESPONSE, an old responder generation or the wrong responder endpoint. Each leaves the completion count intact. A matching reply can settle an operation only once.
- **SECURITY-LEASE**. The sender reserves counters [0,8), consumes 0 and 1, then restarts. A successful new lease starts at 8. Changing only the key label still uses the same allocator. With receive high-water mark 10, an invalid tag on counter 50 leaves the watermark at 10. Subsequent valid counters use the same window.

[Executable contract traces](../../../tests/vectors/contracts.json) · [中文](../006-identity.md)
