# 008 · Compact static channels and Local delivery

M1 verified the extended 29-bit CAN identifier, 32-bit SAMPLE sequence and a one-slot local COPY. The [M1 results](m1-results.md) give costs, conditions and cross-representation evidence.

[简体中文](../008-compact-encoding.md)

**M0 contract.** The sender selects a representation from the flow's endpoints, schema, message semantics, authorization, time and resource contracts. The receiver must reconstruct the same semantics uniquely from the record and admitted context. Reject ambiguous mappings, records beyond the MTU and capabilities the deployment cannot provide. [Object model](003-object-model.md) · [Flow admission](010-qos.md)

**M1 research input.** The following candidate carries best-effort SAMPLE on one trusted, statically configured Classic CAN link. M1 compares identifier allocation, sequence width, arbitration and the cost of draining before rebinding.

## Reconstructing a sample from eight data bytes

The standalone `xlink::codec` component reads and writes the eight-byte data area. Its inputs are a u32 sequence and four payload bytes already encoded by the schema. The decoded view borrows the input. The product's static binding supplies the source, destination, schema and both generations. To transmit on a trusted link, the fixed CAN publisher in `xlink::endpoint_can` checks the binding before offering a frame to the driver. [Compact interface](../../../include/xlink/codec/compact.h) · [Fixed CAN publisher](../../../include/xlink/bindings/can/publisher.h)

The `no_std` Rust binding calls the same C codec. The decoded payload borrows the input slice, and its Rust lifetime is tied to that slice. [Rust binding and interoperability tests](../../../languages/rust)

| Location | Encoding and units |
| --- | --- |
| Extended CAN ID bits 28..26 | Three-bit static arbitration priority, zero highest, selected by the admitted flow configuration |
| Extended CAN ID bits 25..0 | Channel mapping key scoped to the link and deployment generation. The deployment's 32-bit Flow ID is independent |
| Data 0..3 | Per-flow u32 Sample Sequence, little-endian |
| Data 4..5 | Linear velocity, two's-complement i16, little-endian, mm/s |
| Data 6..7 | Angular velocity, two's-complement i16, little-endian, mrad/s |

Submit one complete 29-bit extended data frame containing eight bytes. The CAN driver handles the link CRC. Reject standard, remote and FD frames, error indications, any other length and identifiers wider than 29 bits. This single-frame representation needs no reassembly state. The example application schema accepts both full i16 ranges. At business admission the product also checks the physical control range it permits.

The deployment table records at least `(interface, mapping_key, priority) → (Flow ID, source, destination, both generations, kind, schema, traffic class, capability policy, maximum sequence advance)`. Installation establishes direction and the sole publisher. Each active mapping on a bus must have a unique 26-bit key, including mappings with different priorities. The receiver also checks priority so an elevated frame cannot select the original mapping. Before activation compare both maps, identifiers across the entire arbitration domain and other traffic on the bus. Fairness and deadlines across arbitration keys depend on the admitted schedule. A CAN ID alone cannot authenticate the publisher.

**Known answer.** The binding supplies deployment Flow ID `70001`, research schema `velocity-i16-v1`, domain 1, `0101/0040 → 0102/0041`, generations 7→9 and traffic class Realtime. Link priority 2 and mapping key `0x123` give identifier `(2 << 26) | 0x123 = 0x08000123`. Data `04 03 02 01 85 ff 2d 00` yields sequence `0x01020304`, −123 mm/s and +45 mrad/s. The Canonical PDU for this example occupies 46 bytes. Local delivery can retain the logical fields directly. [Canonical sample](007-canonical-encoding.md)

## Generations, stale samples and capacity

| Condition or event | Required outcome |
| --- | --- |
| Initial installation | Activate after establishing both identities and generations, mapping, schema and admission proof, and isolating old records. The first accepted sequence initializes the cursor |
| Active reception | Compute `d = (new − last) mod 2³²`. Zero is duplicate, exactly `2³¹` is ambiguous and greater than `2³¹` is old. Accept only `1 ≤ d ≤ W < 2³¹` |
| Beyond the declared maximum advance W | Withhold this sample and request trusted resynchronization from the owner. Retain the cursor pending verification. The vectors use W of 1,024 |
| Expiry, authorization failure or lack of an application slot | Drop or report the contract's backpressure. Commit the new cursor only when the logical record is accepted. A latest-value queue typically retains at most one replaceable sample |
| Deactivation, either endpoint restarting or key reuse | Close publish and receive admission, withdraw sends and drain both ends' software queues, controllers, DMA transfers and bridge caches. Isolate old in-flight frames for their proven maximum residence. Confirm the new binding at both ends before enabling reception |
| Unknown generation or drain outcome | Remain unbound. An alternative already admitted representation can distinguish the new generation, or a new key can be configured while the old key stays isolated |

Budget one static binding, receive cursor and validity flag per active flow. An enabled latest-value slot needs one payload and descriptor. Account for mailboxes, DMA, IRQ handling and driver rings per interface. In addition to W, use maximum generation rate, longest observation gap, frame residence and reordering bounds to prove the comparison window stays below half the sequence space. Silence spanning a full counter revolution requires context resynchronization. The ordinary sequence wrap `0xffffffff → 0` is admissible. A generation change requires rebinding. [Identity contract](006-identity.md) · [Lifecycle](015-lifecycle.md)

Deployment establishes trusted one-hop operation and endpoint authorization. Compact carries no source timestamp or end-to-end tag. If a flow requires synchronized source time, cross-domain routing, end-to-end authentication, reliable transactions, stream credit or another schema, select a suitable admitted representation before submission. A T2 age contract needs a bound on residence from source sampling to final application. Reception time or CAN error checking alone cannot establish source freshness. [Time model](013-time-model.md) · [Security model](014-security-model.md)

## Business contract for Local delivery

Within one runtime, enqueue the static flow's validated addresses, generations, schema, sequence, time evidence and payload descriptor. This path can omit a PDU, CRC and segmentation. A bounded queue dispatches the callback on a subsequent owner step. COPY allows caller reuse after acceptance. BORROW and TRANSFER follow their release contracts. Check a control sample's validity again before use, and retain the defined completion stage for a reliable transaction. Full queues, shutdown, authorization failure and destination generation change each follow their error path. [Execution model](012-execution-model.md) · [Resource model](011-resource-model.md)

Run `python3 tests/vectors/check_encoding.py` from the repository root. The vectors compare a separately specified local logical record field by field against Canonical and Compact decoding, including both addresses and generations, flow, schema, class, sequence and payload. They also cover zero difference, the half range, wrap, excess advance, inactive binding, incorrect priority and missing security or source-time capabilities. Link experiments in M1/M3 verify key isolation and drain timing. Physical mailbox order, arbitration and application time require a target system. [Vectors](../../../tests/vectors/encoding.json)
