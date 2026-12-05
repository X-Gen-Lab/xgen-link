# M1 · Protocol research results

M1 selects three implementation paths. Nodes on one chip exchange logical messages through a bounded queue. A trusted, statically mapped CAN link can use Compact. A routed path uses Canonical A with a 16-byte base header and a separate hop envelope. Each path has to meet the admitted identity, time and protection requirements. The research peers cover same-domain unicast SAMPLE, REQUEST and successful RESPONSE. The developer handbook describes the released C11 SDK. [中文](../m1-results.md) · [M0 acceptance register](README.md) · [Research source](../../../tests/research/m1)

## One control sample on three paths

Node `0101/0040` sends −123 mm/s linear velocity and +45 mrad/s angular velocity to `0102/0041`. All three paths recover the same four application bytes, source and target generations 7 and 9, and sequence `0x01020304`. Local COPY survives producer reuse and dispatches on a later executor step, provided the deadline has not been reached. Compact carries `04 03 02 01 85 ff 2d 00` on extended CAN ID `0x08000123`. Canonical carries routable addresses and identity, and the router rewrites the hop envelope. [C and Python codecs](../../../tests/research/m1/codec) · [Mapping and segmentation](../../../tests/research/m1/transport)

![Classic CAN frame counts for a four-byte velocity sample. The 16-byte layout uses 13 frames, the 12-byte alternative 12, Compact one and local delivery zero.](../figures/m1-frames.svg)

### Two routable encodings

A declares its payload length. B packs kind and traffic class into one byte and derives payload length from a bounded record, bringing its base header down to 12 bytes. The alternatives carry the same endpoint addresses, generations, typed extensions and CRC32C. The table reports actual encoded and reassembled records. Each hop adds 5 bytes. Each segment adds 4 bytes, leaving up to 4 bytes of record per Classic frame and 60 per FD frame. FD pads the final frame to a legal DLC. The 256-byte SAMPLE uses its own fixed-size schema. The two RPC rows together form a round trip. [Literal records and DLC totals](../../../tests/research/m1/layout/vectors.json)

| Same workload | PDU bytes A / B | Hop record bytes A / B | Classic frames A / B | FD frames A / B |
| --- | ---: | ---: | ---: | ---: |
| Empty SAMPLE | 42 / 38 | 47 / 43 | 12 / 11 | 1 / 1 |
| 4-byte velocity SAMPLE | 46 / 42 | 51 / 47 | 13 / 12 | 1 / 1 |
| 8-byte SAMPLE | 50 / 46 | 55 / 51 | 14 / 13 | 1 / 1 |
| 256-byte SAMPLE | 298 / 294 | 303 / 299 | 76 / 75 | 6 / 5 |
| 2-byte REQUEST | 66 / 62 | 71 / 67 | 18 / 17 | 2 / 2 |
| 2-byte RESPONSE | 69 / 65 | 74 / 70 | 19 / 18 | 2 / 2 |

**A is the general baseline.** On a delimiter-terminated input with a 128-byte limit, A can reject the oversized 256-byte sample after the sixth decoded PDU byte. A schema-independent B reader without a prior record length needs the 129th byte. If the outer length is already known, both can reject before consuming PDU bytes. B saves one Classic frame on all six workloads and one FD frame on the 256-byte workload. M2/M3 can implement one general encoding and retain B as a reproducible comparison. Endpoint delivery requires complete integrity, binding, generation and capability checks. [Layout comparison and rejection cases](../../../tests/research/m1/layout)

## Transport, identity and reliable delivery

| Choice | Observed result | Decision for implementation |
| --- | --- | --- |
| Compact identifier | After assigning three priority bits, 11-bit and 29-bit CAN identifiers leave 256 and 67,108,864 mapping keys. The 11-bit alternative refuses the 257th distinct key | Use 3+26 extended IDs for the trusted static single-hop flow. Keys must be unique in their arbitration domain, with a provisioned publisher and priority. Refuse a mapping that cannot meet endpoint protection or source-age requirements |
| SAMPLE sequence | At 100 Hz, a 10 s observation gap, 200 ms old-frame residence and a one-sample burst give an advance bound of 1,021. At 1,000 Hz, 40 s and 100 ms this becomes 40,101, outside the strict u16 half range | Use u32 for the shared experiment format. A narrower endpoint layout needs a deployment-specific rate, residence and rebind proof. Half range, unknown generations and out-of-window inputs require refusal or resynchronization |
| Hop segmentation | A 3-byte header uses u8 total or offset and tops out at 255 bytes. The 4-byte alternative reassembles opaque records from 1 through 65,535 bytes. Interleaving a 74-byte background record and a 51-byte control record reserves up to 125 bytes | Use a 4-byte header, independent channel progress and per-frame arbitration. With one copying mailbox and 160 µs frames, modeled ready-to-completion time for control falls from 4.96 ms to 2.08 ms. Missing tails, backpressure, quotas, generations and timeout have explicit release behavior |
| Reliable window | Eight RPCs on the same clean link take 72 / 21 / 21 ms for stop-and-wait, a contiguous four-entry selective window and four independent RPC credits. With request loss, reply loss and a duplicate reply, they take 95 / 42 / 31 ms. Each batch produces eight business effects | Default to stop-and-wait. Admit a contiguous window or independent RPC credits according to the workload. Each retained history slot costs 61 bytes, and peak occupancy rises from four to eight. Budget outstanding requests, retained history and cancellation separately |
| Payload ownership | COPY / BORROW / TRANSFER copy 64 / 0 / 0 payload bytes on the same 64-byte operation. With cancellation first and final driver read at model time 9 ms, producer reuse becomes possible at 0 / 9 / 9 ms | Default to COPY. A borrowed or transferred buffer must cover the last driver read and any retry. A transferring producer must reacquire a valid handle through its pool |

Link and transaction times above use deterministic models. A Compact frame, single-hop segmentation and an application Stream have separate boundaries. Other CAN traffic and controller limits reduce the IDs and service opportunities available on a deployment. [Transport and identity inputs](../../../tests/research/m1/transport/vectors.json) · [Transaction and buffer expectations](../../../tests/research/m1/delivery/expected.json)

## Target memory and decoding cost

Dedicated storage and a bounded pool run the same four-byte sample with matched compiler, workload, optimization and linker settings on each target. Each cell is **linked Flash / static SRAM / observed simulator stack, in bytes**. Dedicated storage provides two slots per node. With two nodes, the pool reserves one slot for each node and shares a third. One node sees backpressure when both need their second slot concurrently. [Raw AVR measurements](../../../tests/research/m1/memory/avr.json) · [Raw Arm measurements](../../../tests/research/m1/memory/arm.json)

| Separate image | ATtiny85, 512 B SRAM | Cortex-M0, 16 KiB SRAM |
| --- | ---: | ---: |
| One node, dedicated | 810 / 22 / 37 | 524 / 28 / 92 |
| One node, pool | 858 / 25 / 37 | 556 / 28 / 92 |
| Two nodes, dedicated | 1,246 / 44 / 59 | 744 / 52 / 112 |
| Two nodes, pool | 1,284 / 40 / 57 | 788 / 48 / 100 |
| Canonical codec | 3,612 / 161 / 173 | 2,208 / 128 / 304 |
| Compact codec | 2,268 / 133 / 145 | 1,416 / 96 / 208 |

At `-Os`, the first valid Canonical and Compact decodes took 11,120 and 2,221 simulated cycles on simavr, and 4,103 and 491 executed instructions in the QEMU Cortex-M0 trace. Each row is a separate linked image. Drivers, IRQs and product code require their own budgets. The ATtiny85 codec images leave 178 and 234 bytes after subtracting static SRAM and observed stack. The Compact path alone accounts for 126 bytes of static state, buffers and configuration, including a 67-byte generic message descriptor. That exceeds the M0 communication allocation of 112 bytes. The observed 145-byte stack also exceeds its 128-byte allocation. **M2 should use a dedicated slot and narrow descriptor for the 512-byte leaf, then relink and measure before declaring that budget met.** The two-node pool saves four bytes of static SRAM under the stated burst-sharing contract. [Measurement method and linked symbol accounts](../../../tests/research/m1/memory)

## Protection and source time

For the same four-byte velocity sample, the clear, hop-protected and endpoint-protected records occupy 51, 80 and 80 bytes including the hop envelope. The protected experiment uses ChaCha20-Poly1305 with an explicit association, direction, counter and tag. Carrying an authenticated clock epoch and u64 source timestamp takes the endpoint record to 94 bytes. At the 128-byte record cap those four forms leave 77, 48, 48 and 34 bytes. A hop-protected relay verifies and reseals the input. Endpoint protection preserves the authenticated body across relays. With a 64-counter lease, 100 consecutive sends starting at zero require two durable commits. A receiver without a trusted recovery floor keeps the association closed. [Protection records and time vectors](../../../tests/research/m1/assurance/vectors.json)

For the same four timestamp observations and asymmetric forward/reverse transit of 800/200 µs, round-trip evidence alone gives an offset interval of [1,800, 2,800] µs. Qualified directional bounds narrow it to [1,900, 2,100] µs. The upper source age for one sample is 5,050 or 4,950 µs respectively. **Only the second observation admits adoption under a 5 ms deadline.** Reaching 5,000 µs, exhausting holdover or allowing uncertainty to exceed the lifespan prevents adoption. A 500 µs T4 slot has 0 or 230 µs usable under these conditions. T2 may use a complete residence bound. T3 and T4 require the corresponding clock evidence. [Timing models and decision conditions](../../../tests/research/m1/assurance)

## Reproduction and milestone exit

Run the commands at the repository root. Host comparisons need Python 3.10+, a C11 compiler and the Python `cryptography` package. Target comparisons use AVR GCC, avr-libc, the simavr development package, the Arm GNU bare-metal toolchain and QEMU's microbit machine. Saved evidence identifies compilers, linkers, libraries, inputs and simulators. Each target CI artifact retains JSON, ELF images and maps for comparison across toolchains.

```sh
python3 tests/research/m1/check.py
python3 tests/research/m1/memory/check.py --targets all --output build/m1-memory
```

The host entry point exercises the M0 corpus, all nine comparisons and the composed paths. Six messages pass through a local queue and two Canonical layouts across two CAN MTUs, giving 24 link comparisons. Six A paths join the C encoder, Classic segmentation, router envelope rewrite, FD reassembly and C endpoint acceptance. An endpoint-protected record also traverses both links, recovers the original sample at the C endpoint and rejects a repeated counter. The target step independently rebuilds 12 images. M2 takes heap-free local delivery, node generations, static resources and lifecycle into implementation. Physical CAN arbitration and retry, IRQ/DMA drain, clock error, Flash persistence under power loss and worst-case system latency remain target-bench obligations. [Research suite](../../../tests/research/m1) · [M0 contracts](README.md)
