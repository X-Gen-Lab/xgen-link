# 009 · Single-hop transport and bounded scheduling

A background object can occupy hundreds of bus frames while a control target fits in one. A binding must identify the first boundary at which the scheduler can choose another sender. M0 fixes the contracts for PDU admission, driver handoff and reassembly storage. M1 trials and deployment configuration determine segment bit layouts, mailbox arrangements and queue depths.

## Inputs and capabilities

Transmit takes an immutable PDU, next hop, hop metadata selected by the network layer, channel, ownership mode and bounded lifetime. With a hop envelope, segment length totals and offsets address the entire encoded envelope, excluding the controls of each segment. The receiver reconstructs and validates the envelope before handing the PDU, hop metadata, ingress interface, neighboring station and receipt time to the network layer. Single-frame Compact uses its own record contract. Each handoff also reports whether it consumed its input. On refusal without consumption the caller owns the data and may retry. [Resources and borrows](011-resource-model.md) · [Execution context](012-execution-model.md)

| Capability or resource | Unit, scope and constraint |
| --- | --- |
| Maximum PDU / frame | Declare byte limits for each direction. Account for the hop envelope, segment header, integrity check and padding at the layer that carries them. |
| Atomic transmission bound | Maximum µs from irrevocable handoff until the next arbitration opportunity. Identify bitrate, maximum record, queue discipline, error and retry model. Represent an unknown bound explicitly. A zero bound requires evidence that this boundary incurs no blocking. |
| TX / RX contexts | Limit active records per interface, quota per channel, bytes per record and maximum residence time. A single-frame channel can omit segmentation state. |
| Driver handoff | Declare copy or borrow, pending mailbox count, last cancellation point, ordering, frames that may be submitted per wakeup and how the device signals its last access. |

A link may provide one channel or one hardware mailbox. Admission of a flow with a hard deadline uses the actual queue and arbitration behavior. A missing bound leaves the deadline unproven. Analyze CAN using eligible mailboxes and bus arbitration identifiers. For UART DMA an indivisible record of N encoded bytes at 8N1 needs at least `10N / baud` seconds. Add any flow-control stall. Include turnaround and slot waits on RS-485, master polling on SPI, connection events on BLE, airtime and duty limits on LoRa, and notification and consumer service intervals on shared memory. [Flow admission](010-qos.md)

## Transmit states and last access

| State and event | Owner action |
| --- | --- |
| Idle, PDU submitted | Atomically check full capacity, channel quota, lifetime and identity. Acquire the required descriptors and data before publishing acceptance. Failure preserves the original ownership. |
| Ready, frame selected | Build the next frame at the TX context cursor. A busy driver that consumes nothing leaves the cursor and bytes intact for the next service opportunity. |
| Driver accepts the frame | Advance the cursor once. A driver that copies can release the frame view after copying. A borrowing driver records a unique outstanding ticket and local binding generation, holding the bytes until its last access. |
| Arbitration boundary | Select again among channels with valid admission, lifetime and credit. The order A first frame, B complete frame, A next frame is legal. Issue one frame at a time per transfer if the driver cannot preserve its order. |
| Last frame, cancellation, timeout or link loss | Stop issuing outstanding unsent frames. Release storage once the device has drained all accepted records. A driver that signals copying can report that stage. A physical transmit-complete report requires corresponding driver evidence. |

A late or duplicate completion may retire its matching local ticket and binding generation once. Retain the original object while an old callback can still reach its memory. If the device cannot prove drain, quarantine that storage until a platform reset with proven quiescence or other evidence of last access. [Node and driver lifecycle](015-lifecycle.md)

## Receive states and segmentation identity

A segmented binding must unambiguously recover `(ingress interface, sending neighbor, binding generation, channel, transfer_id)`. A dedicated point-to-point link may supply constant components from configuration. Each transfer has a total length, offset and segment length in bytes. Different keys can interleave. The bounded baseline appends in order within a key. An out-of-order binding must separately account for its bitmap, maximum gap count, acceptance rule and memory cost.

| State and input | Atomic behavior |
| --- | --- |
| Idle, first segment | Validate total length, initial offset zero, segment length, key, quota and deadline before assigning a slot. A combined first and last segment may complete immediately. Report backpressure or count a drop under the declared media policy when slots are exhausted. |
| Collecting, next segment | Append only if `offset == next` and `len <= total - next`, then set `next += len`. Nonempty transfers must make positive progress. The last marker must agree with reaching the declared total exactly. |
| Collecting, duplicate or invalid segment | A duplicate entirely within the retained prefix with consistent boundary flags and identical data preserves the cursor and original deadline. A gap, conflicting start, out-of-range segment or conflicting overlap terminates that key. Discard a non-start segment for an unknown key. |
| Complete, upper handoff | Check complete-PDU integrity and recheck the deadline before delivery. On upper backpressure retain the complete PDU until its next opportunity or original deadline. Consume only on explicit acceptance. A slot that delivered successfully cannot deliver again. |
| Expiry, generation change or link shutdown | At expiry the record immediately loses eligibility for delivery. The owner reclaims the slot on its first expiry service within the declared service interval. Duplicates and upper retries cannot extend its deadline. Reuse of a transfer key requires a drain or maximum-residence proof, or a distinguishable new generation. |

Once the driver frame has been consumed, report that consumption even if a complete PDU is still waiting. On media without backpressure count lost frames under overload. End-to-end handling of a PDU retransmitted from the beginning uses message identity. Single-frame receive, empty application payloads and protocol-defined empty stream terminators each respect their binding's minimum record rules. A stream chunk offset can survive reconnection. A segment offset in this table belongs to the current hop. [Message semantics](005-message-semantics.md)

## Contract checks

1. Give A and B one RX slot each. A starts with `ab` of total length 4, B receives and delivers its complete `XY` of length 2, then A receives `cd` at offset 2. Delivery order must be B, A, with `abcd` for A. A duplicate of `ab` leaves that outcome and the expiry time unchanged.
2. Change A's last offset to 3. A is discarded and returns its slot, while B can still complete. Hold upper-layer backpressure on B until expiry. Its slot must be released when the owner services the original deadline, with zero application acceptances after expiry.
3. Repeat a low-class driver submission while the driver is busy and then submit control traffic. Check the low-class cursor and unconsumed bytes. The control frame must be eligible at the next arbitration boundary. Count low-class frames already in the hardware FIFO as blocking.
4. Cancel a driver borrow, detach the node and inject a late completion from the old ticket. Check one release per borrow and isolation of the new node's storage and the other channels' quotas. M8 measures hardware drain, physical arbitration and worst observed times on a specified board and workload.

[中文](../009-transport.md)
