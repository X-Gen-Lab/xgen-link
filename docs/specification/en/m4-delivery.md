# M4 · Reliable events, RPC and bounded streams

M4 puts acknowledgement, deduplication, retry and byte-stream credit at the endpoints. A single owner maintains pending operations, receive history and send timers for a local node. Business input is statically bound to the destination node, endpoints and both generations. Reliable operation requires admitted paths in both directions and a bound on record residence time. [Message semantics](005-message-semantics.md) · [Identity and generations](006-identity.md)

## Choose a completion condition

| Application operation | Expected stage | Completion evidence |
| --- | --- | --- |
| Queue an alarm event | `RECEIVED` | The peer validates the complete message, reserves receive history and retains a payload copy. |
| Hand an alarm event to its handler | `DELIVERED` | The application entry point accepts it. A temporarily busy recipient retains the original record for a later service opportunity. |
| Set a device parameter | `COMPLETED` | The responder's RESPONSE links to the original transaction and carries an application outcome and result. The product defines the code that indicates a durable commit. |
| Write a bounded object in chunks | Stream `FIN_ACK` | The destination accepts the complete prefix, finishes the operation and acknowledges the end. The product defines verification and durable write completion. |

M3 CAN frame completion follows the driver's single-hop contract. M4 waits for feedback from the destination endpoint. After a local deadline or cancellation, the application can query the remote outcome using a known operation key. [Driver completion and deadlines](m3-transport.md) · [Feedback definitions](005-message-semantics.md)

## One request with a lost response

```text
Requester                        Both directions               Service
  submit transaction 0 ── REQUEST (message 0) ────────────────► reserve request and result storage
                                                               execute once
  wait                         RESPONSE ◄─── × ─────────────── cache the application result
  retry ───────────────── REQUEST (same message 0) ───────────► match transaction 0 in history
  complete once ◄──────────── original RESPONSE ─────────────── replay the cached result
```

The sender reuses the request bytes, Message ID, Transaction ID and original local deadline. Each accepted COPY consumes one attempt and has a bounded transport deadline. A busy send consumes no attempt. After the retry window or attempts are used, valid feedback can settle the operation before the original exclusive deadline. The service reserves storage for comparing requests and caching results before calling the business handler. A duplicate in progress observes the original record. A completed duplicate within the history window receives the same response. The receive API reports `XLINK_DUPLICATE` after arranging cached feedback. A changed request carrying the same transaction key triggers a conflict and leaves the original result available. [State transitions](005-message-semantics.md)

Let `R_retry` be the interval from the first send through the last permitted retry and `D_max` the maximum forward record residence. Receive history covers at least the closed interval `R_retry + D_max` from first receipt. It can then be reclaimed after the right edge. Business processing, output backpressure and runtime stalls may increase occupancy. Budget the slot count and the request and response bytes per slot together. A new transaction waits when the history is full, and accepted entries stay available for replay. [Closed intervals and sizing](005-message-semantics.md)

## Step through a stop-and-wait stream

Assume a four-byte window. After the receiver acknowledges `next=2`, it advertises `limit=6`. The initiator can submit one chunk after checking the offset and absolute right edge. A repeated advertisement of `limit=6` still grants `[2,6)` until a later ACK advances the prefix. The receiver writes new bytes at `offset=next`. Duplicate and out-of-order chunks cause position feedback and preserve the accepted prefix. The initiator can send FIN after the final chunk is cumulatively acknowledged. Once the finish operation succeeds, the receiver caches FIN_ACK so it can respond again if the confirmation is lost. Only real progress refreshes the idle timer. At the end of the last successful copy’s retry interval, the sender times out if feedback is still missing. Each copy also has its own transport residence bound.

| Direction | Encoded position | Receiver action |
| --- | --- | --- |
| OPEN → | Resume offset and object length | Check the session and static configuration, then advertise initial position and right edge. |
| DATA → | Absolute chunk offset | Check the chunk size, contiguous prefix and credit before writing. |
| ← ACK | `next`, `limit` | Advance the confirmed prefix and use absolute credit to admit the next chunk. |
| FIN → / ← FIN_ACK | Object length | Check the prefix reaches the end and complete verification or commit. |
| PROBE → / ← ACK | Both position fields are zero | Query the current position if credit or acknowledgements have been lost. |
| ABORT ↔ | Both position fields are zero | Terminate the stream and enter its lifecycle end state. |

Across a restart the product verifies content identity, its durable checkpoint and authorization. It then assembles a new generation with the durable offset. With five bytes accepted and only the first two confirmed durable, both peers begin the new session at offset two and grant credit from there. Budget receive history, storage readback and physical power-loss retention separately. [Durable checkpoints](005-message-semantics.md) · [Shutdown order](015-lifecycle.md)

## Canonical A overhead

A complete record contains the 16-byte base PDU header, ordered TLVs, payload, a four-byte PDU CRC and five hop-envelope bytes. The table counts only required TLVs. Budget CAN DLC, segmentation, link headers and bus time separately. [Field layouts](007-canonical-encoding.md) · [Single-hop transfer](m3-transport.md)

| Kind | Fixed record overhead | Application payload |
| --- | ---: | --- |
| EVENT | 51 B | Bounded by the Flow. |
| REQUEST | 69 B | Bounded by the service contract. |
| RESPONSE | 72 B | May carry bytes associated with the application outcome. |
| ACK | 62 B | Empty. |
| STREAM | 70 B | DATA only. |

Trusted static deployments check peer addresses, endpoints, generations, direction, message kind and payload contract. CRCs detect accidental damage. M6 adds end-to-end authentication, keys and time synchronization. M5 adds multihop routing. [Security model](014-security-model.md) · [Milestones](README.md)

## Assemble the same endpoints

```cmake
find_package(XLink 2.1 CONFIG REQUIRED COMPONENTS messaging)
target_link_libraries(device PRIVATE xlink::messaging)
```

For bidirectional communication within one chip, give two `xlink_messaging_local_t` mailboxes separate copy buffers. Submit with `xlink_messaging_local_send` and deliver later with `xlink_messaging_local_step` in the main loop. Each node owns its own allocator. EVENT, RPC, ACK, RESPONSE and stream records from one node share that node's allocator. One owner serializes calls. Copy data needed beyond callback return. [Mailbox and identity](../../../include/xlink/messaging/port.h)

For CAN, request `messaging_can`. Configure the admitted CAN lane, record limit, traffic class, residence and capacity independently for each direction. The send adapter encodes Canonical into dedicated scratch storage, then submits a COPY record to TX. Scratch holds one record and is separate from storage still in flight. The receive adapter verifies interface, lane and transport generation, then decodes the borrowed record using the current owner time. The destination checks the static identities and endpoint contract before admission. On `XLINK_BUSY` the original deadline and work identity still apply. Once a lower layer accepts a copy, the product waits for the driver's last access before reusing that storage. [CAN adapter](../../../include/xlink/messaging/can.h) · [Last access contract](015-lifecycle.md)

`xlink_delivery_submit` admits a local copy. `xlink_delivery_step` tries sends, application admission and terminal notifications up to its budget. `xlink_delivery_ingress` receives validated records. The owner can query `xlink_delivery_next` or `xlink_stream_next` before sleeping, and wakes separately on lower-layer receive or driver completion. Once an RPC handler accepts work, the application later calls `xlink_delivery_resolve` with the history token. The history token’s local generation and ID together fence delayed application completions. The product verifies a new peer generation before `xlink_delivery_rebind_peer` and settles any running RPC for that peer first. The originating application calls `xlink_delivery_cancel` to end local waiting. Stop ingress and settle running RPCs before `xlink_delivery_close`. [Event and RPC API](../../../docs/zh/api.md#api-messaging)

`xlink_stream_init` binds one direction, Stream ID and pair of generations. Each side reserves `max_block` bytes. The receiver retains the latest complete block for byte comparison. `xlink_stream_grant` advances absolute credit within the allowed window. `xlink_stream_progress` reports the accepted or acknowledged prefix and current phase. `xlink_stream_cancel` ends local work immediately and attempts a bounded notification. `xlink_stream_deinit` releases the context after terminal history expires. Deployments that must compare duplicates older than the retained block need separate storage evidence and endpoint policy. [Stream API](../../../include/xlink/messaging/stream.h)

### Size static storage

A reliable initiator reserves `pending slots × (descriptor + maximum request bytes)`. The receiver reserves `history slots × (descriptor + maximum request bytes + maximum result bytes)`. Also count the shared node allocator, flow bindings, peer generation table and state object. Each side of a stop-and-wait stream adds one context and `max_block` bytes. For CAN, account separately for encoder scratch, raw TX and RX slots and driver workspace. AVR, 16-bit targets and Arm use different alignment and pointer sizes. Use the target link and observed execution stack, then account for driver and application margin separately. [Memory model](011-resource-model.md) · [M3 workspace](m3-transport.md)

## Recover a dropped response

```sh
cmake -S . -B build/m4 -DXLINK_BUILD_TESTS=ON
cmake --build build/m4
./build/m4/examples/xlink_messaging_demo
./build/m4/examples/xlink_messaging_can_demo
./build/m4/examples/xlink_messaging_can_demo fd
./build/m4/tests/xlink_messaging_stream_can
ctest --test-dir build/m4 -R '(delivery|stream|messaging)' --output-on-failure
```

All three RPC runs print `rpc calls=1 completions=1 result=42 recovered_reply=1`. The local deployment uses two bounded mailboxes. Each CAN direction uses the production endpoint adapter, TX segmentation and RX reassembly, with the first complete response dropped at the receive entry after reassembly. On either Classic or FD, the retried original request finds the history entry and the handler runs only once. The common application entry point lets you compare the terminal semantics of local and remote operations. The CAN FD stream test drops the first FIN_ACK after completing a four-byte stream. It prints `stream bytes=4 writes=2 commits=1 recovered_finish=1`. [Example](../../../examples/reliable_rpc/main.c) · [CAN fixture](../../../examples/reliable_rpc/can_link.c) · [Event and transaction contracts](../../../tests/contract/test_delivery.c) · [Stream contracts](../../../tests/contract/test_stream.c)

On Linux with an active CAN FD-capable virtual interface named `xlink-ci`, run `xlink_messaging_can_demo classic xlink-ci`, then use modes `fd` and `event` with the same interface. Two CAN_RAW endpoints replayed the dropped RPC reply over Classic and FD, and the FD EVENT reached one handler and one completion after its first ACK was dropped.

## Linked target workloads

The RPC image runs both endpoint owners, two local copy mailboxes, one pending slot and one retained history. Its request and response have two payload bytes each. The Stream image sends a four-byte object, with a two-byte block buffer on each side. It drops a DATA ACK and a FIN_ACK. The images use the production APIs. Their link maps verify that neither workload imports the other state machine, the sample runtime, CAN or heap symbols.

| Target and workload | Flash | Static RAM | Observed stack | Remaining RAM |
| --- | ---: | ---: | ---: | ---: |
| ATmega328P · RPC | 15,954 B | 511 B | 218 B | 1,319 B |
| ATmega328P · Stream | 13,252 B | 508 B | 165 B | 1,375 B |
| Cortex-M0 · RPC | 6,888 B | 488 B | 440 B | 15,456 B |
| Cortex-M0 · Stream | 5,528 B | 416 B | 256 B | 15,712 B |
| ATtiny85 · RPC | Overflow by 6,434 B | — | — | — |
| ATtiny85 · Stream | Overflow by 3,590 B | — | — | — |

The table counts both endpoints and the local test transport in one linked image. The remaining RAM is after statics and the observed execution stack. MSP430 also executes both images. They use instruction-level simulation and exercise the tested workloads. IRQ and DMA ownership, physical latency and persistence after power loss require the M8 bench. [ATmega328P](../../../tests/integration/messaging/atmega328p.json) · [Cortex-M0](../../../tests/integration/messaging/cortex-m0.json) · [ATtiny85](../../../tests/integration/messaging/attiny85.json)

```sh
python3 tests/integration/messaging/measure.py all --output build/m4-messaging
```

[Measurement and output format](../../../tests/integration/messaging/measure.py) · [RPC target fixture](../../../tests/integration/messaging/reliable.c) · [Stream target fixture](../../../tests/integration/messaging/stream.c)
