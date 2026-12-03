# 012 Execution, driver handoff and wakeup

One executor owns the mutable protocol state of a Runtime. A bare-metal loop, an RTOS communication task or a Linux event loop can take that role. Multiple execution domains on a chip own separate state. Bounded queues transfer work between domains for processing in the receiving context. Local delivery is queued and uses the same endpoint acceptance contract as remote delivery.

## Execution boundary

The names below identify operations in the specification. Timed operations use local monotonic microseconds. A T0 deployment can omit timers and clock reads. A timestamp taken on entry to a step covers only decisions that account for the elapsed execution bound. Recheck freshness when the application actually adopts a sample. [Time model](013-time-model.md)

| Operation | Input supplied by the owner | Success and failure |
| --- | --- | --- |
| `input` | Interface, adjacency context, one complete binding input record and its ownership terms | Accept one record atomically. On backpressure the caller retains it. A byte-stream adapter separately reports the exact consumed prefix and retains its suffix across backpressure |
| `submit` | Active Flow, immutable message view, payload mode and completion context | Check state, capability, length, authorization and quota, then report local admission. The executor dispatches application callbacks and cross-node work |
| `step(now_us, budget)` | Local monotonic time and maximum work-item count | Report actual count and readiness. Process at most `budget` items. With zero budget, leave queues and state intact and invoke no callbacks |
| `next_deadline(now_us)` | A reading of the same clock | Side-effect-free query returning ready now, earliest absolute wake time, or external event only. A due timer reports ready now |

A work item is one bounded transition such as processing a driver completion, handing off one frame, advancing one transaction timer or invoking one application callback. Byte-oriented work has a maximum byte count per item and retains a cursor when it reaches that bound. Selection, scanning and queue checks within a call must also be bounded. Implementations can use fixed tables with cursors or precomputed readiness. Attempted recursive stepping from a callback on the same Runtime returns busy. A callback can post new work to a separate bounded request queue for dispatch after the outer callback returns.

The budget unit is a **work item**. Let `C_base` bound selection and maintenance overhead, and `C_item` bound lookup, byte processing and callback execution for each item on the selected deployment. The call's own execution time is bounded by `C_base + budget × C_item`. Account separately for preemption and IRQ interference. If processor, callback, synchronous storage or driver time is unknown, the item-count bound is the available guarantee. Long product operations can run on a product executor and post a completion event.

A busy port spends one attempted work item, leaves the cursor and unconsumed data with the current owner, and waits for a writable event or a bounded retry deadline. Other eligible channels progress under [transport scheduling](009-transport.md). An unchanged busy condition must not cause unbounded spinning. Before sleeping, the owner registers its wake interest and rechecks readiness, event queues and deadlines, or uses a platform operation that makes this sequence atomic. Timer expiry, new input and submissions from other tasks can all wake the owner.

## Platform contracts

| Provider | Obligation |
| --- | --- |
| Clock, Executor | Supply local monotonic time, supported resolution and wake or interrupt notification. Account for actual wakeup jitter |
| Link Driver | Declare MTU, retained RX/TX counts, atomic transmission unit and final-access boundary. Hold required bytes after successful submission. On failure they remain with the caller |
| Memory, Crypto, Storage | Supply bounded allocation, cryptographic operations and durable commit respectively. Report busy, failure, the durability boundary or asynchronous completion. Charge retained buffers against their quota |
| Trace | Optional and bounded, with no blocking in the critical path. On overflow, the deployment may omit records and retain an observable loss count |

A bare-metal owner calls `step` from the main loop. An RTOS task normally owns the Runtime and accepts ISR events. Linux can combine fd readiness, a monotonic timer and a wake fd in one event loop. Multicore shared memory must specify producers, consumers, cache coherence and available atomic operations. An 8-bit MCU without the required atomic width can implement the same handoff with a bounded local critical section.

### IRQ, DMA and full queues

1. The producer writes event fields and the stable ticket before publishing the slot with release ordering and notifying the consumer. The consumer observes publication with acquire ordering. A single-core port may achieve the same effect by masking the relevant IRQ in a critical section. The platform must meet visibility, atomicity and cross-core coherence requirements individually.
2. For noncoherent DMA, the driver cleans TX cache lines before handoff and prepares an exclusively owned, suitably aligned region before handing it to RX. After DMA's last write, invalidate the CPU cache in the platform-required order before returning data to the consumer. Observe controller-specific descriptor visibility, device barrier and doorbell ordering.
3. Every accepted async descriptor must retain a way to record its terminal state. Latch the completion in its slot and coalesce wake notifications, or reserve enough completion entries before admission. A full ordinary event ring leaves a return path for the outstanding ticket. Follow the declared backpressure or drop policy when the receiver lacks credit and account for losses.
4. RS-485 TX has three distinct observations. After the final driver read the buffer can be returned. The line drains after the controller sends the final stop bit. Releasing DE also follows the transceiver's turnaround requirement. Handle disconnect or shutdown according to [lifecycle](015-lifecycle.md).

## Acceptance traces

| Inputs and interference | Required observation | Verification stage |
| --- | --- | --- |
| Local A has submitted to B. Step once with budget 0, then with budget 1 on each call until delivery. B attempts to step recursively in its callback | First call leaves state intact. Each subsequent call performs at most one transition. Recursive stepping returns busy and callback depth remains one | M2 local contract |
| Two ready interfaces, one busy and one writable | Retain the first record, service the second according to its scheduling opportunity, and submit the retained record once when writable | M3 scheduling and backpressure |
| Set an event between the final queue check and sleep, then repeat the completion | The owner either sees work or receives a wake. The ticket is returned once | M2/M3 controlled interleaving |
| Maximum input length coincides with the maximum number of due timers | Returned work count respects the budget. Establish single-item execution time and preemption bounds separately on the selected platform | M3 model, M8 platform qualification |

[中文](../012-execution-model.md)
