# 011 Resource model and payload ownership

M0 defines capacity, admission and release for every deployment. Static storage suits bare metal, fixed pools suit bounded concurrency and a caller-supplied allocator can serve a non-real-time host. An allocator still declares byte and object limits and its exhaustion behavior. Real-time flows may use only resources with bounded allocation time.

## Resource ledger

For each resource, record its owner, instance count, maximum per instance, alignment, memory region and acquisition and release conditions. Express capacity in slots, records or bytes. Use the target link map to determine whether read-only tables occupy SRAM.

| Object and unit | Charge to | Capacity basis |
| --- | --- | --- |
| Runtime, interfaces, routes and control-plane snapshots, instances or entries | Once per shared resource domain | Configured interfaces, static routes, simultaneously live configuration versions |
| Node, Endpoint and Flow, instances or entries | Each local node, endpoint and deployed flow | Bindings, subscriptions, sequences, quotas and latest-value slots |
| Message descriptors, timers and pending notifications, entries | Runtime or node quota | Independently live messages, deadlines and release obligations |
| Payload classes, blocks × bytes per block | Dedicated or shared block pools | Lifetimes of frames, complete PDUs, retained requests and replies |
| TX/RX contexts, entries and private bytes | Channels of each interface | Independent send progress, concurrent assemblies and maximum size per assembly |
| Pending transactions, deduplication history and Stream windows, entries and retained bytes | Endpoint or Flow | Retry horizon, bursts and concurrency. History sizing is defined in [message semantics](005-message-semantics.md) |
| Security associations, replay windows and scratch, entries and bytes | Trusted association, executor or provider | Concurrent cryptographic operations, key transitions and maximum protected PDU |
| Event rings, driver descriptors, DMA buffers and mailbox mirrors, entries and bytes | Interface or platform | Peak work handed to the driver and still awaiting its final access |

Charge zero dedicated mutable state for an unselected capability. Count shared tables once under their actual owner. A new node adds its own quotas and application state, plus any actual increase in shared capacity. Include generations, retry copies and configuration snapshots that can coexist.

### From slots to target bytes

Use the target ABI's byte sizes, alignment and pointer width for each contiguous arena. A region has element size `s`, required alignment `a > 0` and element count `n ≥ 0`. An enabled region requires `s > 0`. The workspace base satisfies every selected region's alignment.

```text
align(x, a) = x + ((a - (x mod a)) mod a)
offset = 0
for each region with n > 0 in layout order
    start  = align(offset, a)
    stride = align(s, a)
    offset = start + n × stride
required workspace = offset bytes
```

Check representability in the target size type before every addition and multiplication. Overflow, a misaligned base or insufficient space rejects initialization and preserves the caller's state. Compute the base and padding of independent arenas separately. For example, place a 5 B prefix before three 9 B descriptors aligned to 4 B and three 16 B blocks aligned to 8 B. The two arrays begin at offsets 8 and 48 and end at 96. A 95 B arena must be rejected.

Compare each memory region's peak against its own available capacity. The board SRAM budget includes statically linked RAM, peak simultaneously live dynamic storage, stack reservations per execution context, application state and headroom. Count a workspace, task stack or DMA buffer already in a static array once. When preempting contexts share a stack, add the frames that can nest. A noncoherent DMA buffer must also meet device reachability, cache-line and platform alignment constraints.

## Bounded admission and payloads

Before accepting work, determine every local resource required for the operation, including its descriptor, payload blocks, TX slot and eventual completion notification. Check class and owner limits and commit the reservations atomically. On any failure, roll back this attempt and leave the message with its caller. A payload larger than the configured limit returns a length error. Temporary exhaustion returns backpressure. Consuming one node's quota preserves the guaranteed capacity of the other nodes.

Six equal-sized blocks may provide two reserved for real-time work, one reserved for reliable feedback and three shared. Once two background publishers occupy all three shared blocks, the next background submission receives backpressure. Real-time and feedback submissions retain their dedicated capacity. The guarantee extends through descriptors, channels, completion records and scheduling opportunities on the path to the driver. A latest-value flow may replace an old sample while the queue has exclusive ownership. An in-flight sample requires another available slot or the configured overflow policy.

| Submission mode | On acceptance | Earliest reuse of original storage |
| --- | --- | --- |
| COPY (default) | Runtime has saved the required bytes | On return from successful submission. The Runtime drains its own copy |
| BORROW | Caller keeps storage and grants immutable read access to the specified range | After exactly one release notification for the loan. Retries, DMA and retained history can extend it |
| TRANSFER | Caller hands the Runtime a buffer handle and the agreed release operation | The buffer becomes available for acquisition when its legal owner returns it. Invoke the release operation exactly once |

Rejection preserves ownership in every mode and schedules no release callback. By default an RX view expires on callback return. Asynchronous processing copies it or explicitly retains another charged reference. Where an operation reports both a business outcome and a buffer release, it reports each once. Their order depends on the last user of the storage. See [lifecycle](015-lifecycle.md) for shutdown.

## Example deployment budgets

These are M0 design allocations. One KiB is 1,024 B. Communication includes port state and driver buffers. Stack includes the intended interrupt and task reservations.

| Deployment and workload | Communication | Stack | Application | Headroom |
| --- | ---: | ---: | ---: | ---: |
| 512 B Micro Leaf, one interface and one static telemetry Flow | 112 B | 128 B | 128 B | 144 B |
| 4 KiB Small Endpoint, one node, telemetry, one stop-and-wait transaction and one reply history entry | 1,024 B | 1,024 B | 1,536 B | 512 B |
| 16 KiB Realtime Runtime, two nodes share an interface with separate real-time and background TX contexts | 4,096 B | 3,072 B | 6,144 B | 3,072 B |

The PR #8 ATtiny85 SPI telemetry image used 87 B of static RAM. Simavr observed 174 B of stack on its exercised path, 46 B above the 128 B design target. M1 compares representation and ABI layout costs in prototypes. M2/M3 measure the new implementation. M8 adds the driver, concurrency and physical interrupt load. Exceeding any allocation requires revising the workload, implementation or product budget and repeating admission. [Baseline measurements](https://github.com/X-Gen-Lab/xgen-link/blob/4e8576f467bdc73e6e266ad009e8689cc4cbcac7/docs/zh/qualification.md)

[中文](../011-resource-model.md)
