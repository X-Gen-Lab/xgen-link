# 005 Message semantics and completion

Endpoints select an operation by message kind. A Flow declares reliability, payload bounds, timing, admission and the completion stage. Local, Compact and Canonical must provide the selected contract. Reject a deployment if the representation cannot carry or reconstruct required fields. [Object model](003-object-model.md) · [Identity keys](006-identity.md)

## Six observable stages

| Stage | Authority and evidence |
| --- | --- |
| ACCEPTED | The submitter has reserved a local descriptor, quota and payload rights. Its bounded queue has accepted the work. |
| TRANSMITTED | The local driver reached the transmit completion point declared by its binding. The interface defines this point. Buffer release has separate evidence. |
| RECEIVED | The destination stack has a complete message, has checked the required identity, format and policy, and holds bounded state for the subsequent work it promises. |
| DELIVERED | The destination endpoint accepted the message. A temporary busy result leaves delivery pending. |
| COMPLETED | The endpoint produced an operation result or terminal error. The response must pass lifetime, correlation and result validation. |
| COMMITTED | The storage backend committed state at the endpoint's stated durability boundary. The endpoint can attest this outcome in its response. |

A Flow declares its required feedback stage. Reliable EVENT can select RECEIVED or DELIVERED. Its ACK identifies the original message and the stage reached. An earlier stage cannot settle an operation waiting for a later one. A local delivery has no physical TRANSMITTED event. The storage owner, driver and device application provide evidence for persistence, transmit completion and physical action respectively.

## Seven endpoint semantics

| Kind | Normal behavior | Capacity, expiry and failure |
| --- | --- | --- |
| SAMPLE | Track the active source generation and latest sequence per Flow. A new, valid and admissible sample may replace an older sample whose transmission has yet to start. Check freshness again at actuation. | Retain the old driver buffer until last access. Discard expired, duplicate, out-of-order and half-range-ambiguous samples. Rejection preserves any previously valid sample. Expired samples are never retransmitted. |
| EVENT | A discrete one-way event. Best effort can report local admission. Reliable unicast uses a Message ID, finite retries, deduplication and explicit ACK. | Apply backpressure when feedback or history capacity is full. Group events follow the deployment's distribution policy. Each reliably acknowledged receiver needs an independent unicast contract. |
| REQUEST | Bind one operation to a separate Transaction ID and a stable request Message ID. Retry against the expected peer and generation within an absolute deadline. | Timeout or cancellation ends local waiting. Neither authorizes submitting the same side effect as a fresh transaction. The product can recover by reading state or using an idempotency key. |
| RESPONSE | A reply owns its own message identity, cites the requester's generation and Transaction ID, and carries the contractually defined result. | Settle one waiting transaction once, after both endpoint addresses and generations match. Duplicate or late replies have no business callback. |
| ACK | The destination stack explicitly identifies the original message and delivery stage. A reliable duplicate may elicit cached feedback. | Check origin, protection, destination, generation, reference and stage. ACK itself requires no acknowledgement. A standalone ACK cannot substitute for an RPC result. |
| STREAM | A bounded directional transfer with a Stream ID, offsets, credit and an explicit end. It can use stop-and-wait. | A producer pauses when credit runs out. Disconnect, cancellation and resumption follow the rules below. All windows and concurrent streams have configured caps. |
| MANAGEMENT | Discovery, capability and configuration operations enter the control plane. Queries and writes reuse the declared transaction contract. Authorized writes carry the applicable revision or idempotency key. | Bound request rate and concurrent records, and enforce authorization. Reject insufficient privilege, stale configuration and excess capacity without partially publishing changes. Discovery alone grants no authority. |

## Reliable unicast and RPC

The origin checks identity, deadline and capacity before admission. An accepted operation creates one pending record. The single owner orders these transitions per operation.

| State | Input | Transition and observation |
| --- | --- | --- |
| Idle | Submission failure | Remain idle, with no callback or business delivery |
| Idle | Accepted | Enter waiting. Record both endpoints and generations, message or transaction identity, attempt limit, deadline and completion target |
| Waiting | Retry due before expiry | Preserve the original business bytes, identity and deadline. Charge an attempt when the egress accepts it. A busy egress waits for a bounded wakeup. Cryptographic wrapping uses a separate counter |
| Waiting | Matching feedback or explicit terminal error | Success requires a match within the waiting interval. At or after the local deadline a matching reply cannot settle successfully, even if the timer callback has yet to run. Mark terminal before notifying the caller once. A reliable EVENT checks the ACK stage. RPC checks the RESPONSE |
| Waiting | Cancellation, deadline or attempt budget exhausted | Terminate locally and notify once. A timeout or cancellation can leave the remote outcome unknown |
| Terminal | Late feedback, cancellation or timer | No further operation callback. Release the corresponding buffer after the last driver access |

Before exposing a request to the application, reserve a deduplication record, room for the maximum result and feedback capacity. A first request advances from EMPTY to IN_PROGRESS. Temporary busy before business acceptance can retry under the contract with no side effects. After acceptance, a duplicate only observes IN_PROGRESS and cannot dispatch again. On completion, store DONE and the stable result before publishing the reply. Egress backpressure retains the result for replay. Reusing a key with different endpoints, schema or request bytes is a conflict. Retain the original request or provide an equality check appropriate to the threat model. [Security contract](014-security-model.md)

Let `R_retry` be the maximum time from initial send through the last permitted retry. Let `D_max` bound request residence from transmission to destination receipt. Retain the history entry from first receipt for at least `H = R_retry + D_max`, including the instant H itself. IN_PROGRESS remains allocated until its handler terminates. If S bounds the accepted service time, the record occupies a slot until past `max(H, S)` or longer. When sizing guaranteed admission, include any additional feedback or callback delay that holds this slot in its total lifetime bound L.

Let A(L) bound distinct new operations arriving in any closed interval of length L under this quota. Reserve at least A(L) history slots. A conservative closed-interval envelope may use `b_extra + ceil(r × t)` with b_extra as additional burst allowance. When using the half-open token-bucket bound in [flow admission](010-qos.md), evaluate a window of L+1 µs on a discrete microsecond clock and count the initial token once under that definition. For example, take R_retry = 100 ms, D_max = 20 ms and S = 40 ms. With remaining waits covered by L = 120 ms, b_extra = 2 and r = 25 operations/second, five slots are required. Budget request comparison data, maximum reply bytes and state per slot. Refuse new work at capacity and retain all live history. With unbounded residence or service time, only bounded storage and backpressure can be promised. Across power loss, deduplication requires a durable operation key, result or verifiable product state.

## Bounded streams and recovery

A directional stream binds both endpoints, their generations, a Stream ID, chunk limit, byte window W and at most K outstanding chunks. Use half-open ranges. The receiver's next marks the end of the contiguous accepted prefix. Its limit is the absolute authorized right edge, with `next ≤ limit ≤ next + W`. The sender retains unacknowledged new bytes and checks integer addition, offsets, credit and chunk slots before transmission. A repeated limit grants no additional credit. Stop-and-wait sets K to one and submits another chunk only after cumulative acknowledgement.

| State or input | Endpoint behavior |
| --- | --- |
| OPEN | Check authorization, length or maximum offset, window and resources before creating context. Publish initial next and limit. |
| OPEN, DATA | The default ordered receiver writes a nonempty block only at offset = next with end ≤ limit, then advances next on success. A gap or partial overlap crossing next leaves state intact and reports next. A complete duplicate is never written twice. Compare retained bytes and report a conflict on mismatch. Discard old chunks outside the retention window and report next. A deployment requiring detection of every conflict must supply verifiable readback. |
| OPEN, ACK / credit | Accept only monotonic absolute positions for this stream and generation. Reject acknowledgements beyond bytes sent and credit beyond the negotiated window. An old ACK cannot reduce an existing grant. Retrying the same block or a bounded probe recovers a lost ACK. |
| OPEN, FIN | Enter FINISHED and confirm close only when the contiguous prefix reaches the declared end and required validation or commit has succeeded. Replay the result for duplicate FIN within the declared end-history window. |
| OPEN, cancel or disconnect | Cancellation terminates the stream and stops new grants. Old DATA/ACK cannot reopen it. On disconnect the contract chooses resumable suspension or termination. Report cancellation and its business effect independently. |
| Resume | Both peers check the durable product transfer ID, content identity, authorization and checkpoint. Establish a new generation binding and transport context. Grant fresh credit starting at durable committed_offset. Previously accepted bytes may require retransmission. |

Optional out-of-order buffering requires declared limits on reorder slots, gaps and retention time. Each stream needs finite idle and final-history timers and a cleanup rule. Close or timeout must still drain notifications and buffer accesses. [Transport and backpressure](009-transport.md) · [Lifecycle](015-lifecycle.md)

## Verification traces

- **RPC-HISTORY**. A single slot accepts a request at 0 µs. A duplicate in progress cannot dispatch again. Cache the result at 44 µs and replay it after reply loss. This deployment holds the result for an additional 40 µs after completion. Another transaction still sees backpressure at 84 µs and can enter at 85 µs.
- **RPC-CLIENT**. Cancel transaction 0 and deliver a late response. The next generation uses transaction 0 again. Old generations and the wrong endpoint cannot match. Deliver a matching reply at transaction 0’s deadline before dispatching its timeout and a late response. Then complete transaction 1 and duplicate its reply. The three operations produce three callbacks.
- **EVENT-ACK**. An event waiting for DELIVERED receives RECEIVED first and keeps waiting. An incorrect generation or reference makes no progress. Retry with the original identity and accept a valid DELIVERED. Subsequent feedback cannot produce another callback.
- **STREAM-CREDIT**. Start at next=0, limit=4, repeat the same grant, then send two bytes. A three-byte block at offset 2 crosses the right edge and must wait for limit=6. Replaying the first chunk cannot write it twice. Restart with five accepted and two durable bytes, then resume at offset 2 after a fresh grant.

[Executable contract traces](../../../tests/vectors/contracts.json) · [中文](../005-message-semantics.md)
