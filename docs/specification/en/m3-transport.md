# M3 · Single-hop CAN transport and time budgets

A 74-byte background reply has just started when a 51-byte control sample becomes ready. They share a Classic CAN bus. Which arrives first depends on where the sender can select a new frame and whether the receiver has room for another record. `xlink::transport` implements that single-hop contract. An application uses `xlink::endpoint` to admit the received record to an authorized local flow. [中文](../m3-transport.md) · [Transport API](../../zh/api.md#api-transport) · [Endpoint API](../../zh/api.md#api-endpoint) · [M0 single-hop contract](009-transport.md)

![In a Classic CAN model with 160 microseconds per frame, one context sends 19 background frames and then 13 control frames. With two contexts the first background frame is followed by all control frames, then the 18 remaining background frames.](../figures/m3-timeline.svg)

## Run from the checkout

Build the example and host tests from the repository root. The library requires C11 and CMake 3.21 or later. The acceptance suite also uses Python 3.10 or later and a C++17 installed-package consumer. A default build includes the local kernel, standalone codec, single-hop transport and endpoint integration. Linux adds the SocketCAN port. [Scheduling example](../../../examples/realtime_control/main.c) · [Package configuration](../../../cmake/XLinkConfig.cmake.in)

```sh
cmake -S . -B build/transport -DXLINK_BUILD_EXAMPLES=ON -DXLINK_BUILD_TESTS=ON
cmake --build build/transport
./build/transport/examples/xlink_transport_schedule
ctest --test-dir build/transport --output-on-failure --no-tests=error
cmake --install build/transport --prefix "$PWD/build/transport-sdk"
```

The example gives the production scheduler two fixed-length records and advances its model clock after each copied frame. It prints B for a background frame and C for a control frame. Its last line comes from the separate Compact admission calculation.

```text
contexts=1 frames=BBBBBBBBBBBBBBBBBBBCCCCCCCCCCCCC control_latency_us=4960
contexts=2 frames=BCCCCCCCCCCCCCBBBBBBBBBBBBBBBBBB control_latency_us=2080
compact channel_us=480 adoption_us=2380 slack_us=2620
```

Point `CMAKE_PREFIX_PATH` at the installed SDK. The application below links `endpoint` to deliver a record to a configured flow. A frame scheduler or reassembler can request `transport` alone. An offline byte reader can request `codec` and an on-chip dispatcher can request `kernel`. [Component dependencies](002-architecture.md) · [M2 local delivery](m2-kernel.md)

```cmake
find_package(XLink 2 CONFIG REQUIRED COMPONENTS endpoint)
target_link_libraries(app PRIVATE xlink::endpoint)
```

## Two ways onto the bus

| Configured channel | Bytes on the link | Receiver's acceptance conditions |
| --- | --- | --- |
| Compact control sample | One extended-ID Classic CAN data frame. Its eight data bytes hold a little-endian u32 sequence and four velocity bytes. Deployment supplies the three priority bits and 26-bit mapping key | A trusted manifest supplies the source, destination, schema and generations. Deployment establishes freshness and old-frame residence. The M2 endpoint updates the SAMPLE sequence cursor on acceptance |
| Canonical A | A hop record carried in Classic CAN or CAN FD. Its four-byte segment header contains first/last flags, a u8 transfer ID and a little-endian u16 total length on the first frame or byte offset on a continuation. Classic and FD carry up to 4 and 60 record bytes per frame | Each active receive lane has its own slot. Offset order, length, end flag, legal FD DLC and zero padding must all match. A complete record passes endpoint validation before local queuing |

The fixed 51-, 71- and 74-byte records for the sample, request and reply take 13, 18 and 19 Classic frames, or 1, 2 and 2 FD frames respectively. Record length includes the hop envelope. DLC byte totals include any trailing padding. Compare the emitted bytes against the M1 vectors. [Segment and DLC vectors](../../../research/m1/transport/vectors.json) · [Canonical baseline](007-canonical-encoding.md) · [Compact mappings](008-compact-encoding.md)

The final `peer_count` entries in the node manifest refer to trusted remote peers. Outbound flows run from a local source to a declared peer. `xlink_transport_endpoint_encode` produces the complete record. On ingress, `xlink_transport_endpoint_accept` validates the record and `xlink_kernel_ingress` copies it into the local destination slot. A later `xlink_kernel_step` calls the endpoint. For a source-age contract the manifest supplies an established bound from acquisition to first-frame admission. Reassembly and retries spend the remaining lifespan. A flow requiring end-to-end authentication or an on-wire source clock is refused by these cleartext representations. [Endpoint interface](../../../include/xlink/runtime/endpoint.h) · [Canonical codec interface](../../../include/xlink/codec/canonical.h) · [Node generations](006-identity.md)

A constrained leaf with one fixed telemetry publisher can use `xlink_transport_compact_publish`. It checks both generations and the four-byte SAMPLE shape against a trusted static binding and offers eight Classic CAN data bytes to a synchronous copy port. TX queue depth is zero. If the driver is busy, the producer retains the sample and can retry with its original sequence. The product shapes the producer rate, closes admission and drains the driver queue. This path supports untimed, best-effort telemetry. [Single-frame publisher](../../../include/xlink/bindings/can/publisher.h)

## Who holds the bytes after a frame

One executor owns each interface's TX and RX state. The TX manifest provides one slot per lane, and `max_active` caps concurrently admitted records on the interface. At each frame boundary the scheduler chooses the smallest extended CAN ID among eligible lanes. An owner reports another write opportunity using `xlink_transport_tx_writable` and the driver's final read using `xlink_transport_tx_complete`. Each driver offer, expiry action or release notification counts as one `xlink_transport_tx_step` work item. An event loop arms its wakeup and then checks `xlink_transport_tx_next` so an event arriving during the transition to sleep remains visible. [TX interface](../../../include/xlink/transport/tx.h)

| Boundary | What the caller can observe |
| --- | --- |
| Whole record submission | An active lane enforces directional length, concurrency, arrival and lifetime limits. COPY saves the complete record on admission. A producer using BORROW keeps the input immutable through its completion notification |
| Busy driver | The driver consumes no frame. The bytes and record cursor remain available. The owner resumes after a writable event and may schedule other available lanes |
| Driver acceptance | Once the driver copies a frame, transport may reuse its scratch. With an asynchronous borrow, the interface retains the frame until the matching issuing interface, generation and ticket serial report last access. Cancellation closes future sends and preserves bytes still held by the driver |
| Complete record under backpressure | Check `consumed`. Once the receiver copies the final frame into its slot, the driver may release it even if the endpoint returns BUSY. The owner retries that completed record with its original deadline. Input refused before reservation stays with the driver |
| Stop or rebind | Close new admission and drain the old publisher, driver reads, completion notices and callbacks. Reusing an implicit lane identity requires confirmed mapping, drain evidence at both ends and the maximum old-frame residence interval. An old frame observed on that lane after the claimed last release plus residence invalidates the proof |

Feed a physical frame through `xlink_transport_rx_feed`. Retry through `xlink_transport_rx_service` when the upper consumer is available. `xlink_transport_rx_next` reports the CAN ID and original expiry of the earliest held slot, so the owner can release a partial or complete record on time even when no further frames arrive. Each segmented lane tracks a u8 transfer ID. A repeated matching prefix leaves both progress and the original deadline intact. A gap or conflict aborts the affected record. The maximum starts during receiver silence and old-frame residence must fit the configured window, strictly below the half range of 128. A record expires at equality. [RX interface](../../../include/xlink/transport/rx.h) · [Execution and wakeups](012-execution-model.md) · [Stop and drain](015-lifecycle.md)

## Two latency questions

**When does the control record finish?** In the figure, B is the background reply and C the control sample. The first frame occupies 0–160 µs and C is released at 160 µs. The model budgets 160 µs per frame, one copied mailbox, no other traffic, no retransmissions and no driver gaps. With one context all 19 background frames finish first. The control sample finishes at 5,120 µs, or 4,960 µs after release. With two contexts C wins at the next boundary. Its 13 frames finish at 2,240 µs, or 2,080 µs after release. Both paths send 32 frames. [M1 scheduling experiment](../../../research/m1/transport)

Two contexts hold 74 + 51 = 125 record bytes and up to two descriptors in each direction. One context holds 74 bytes and one descriptor. Peak bytes actually appended on RX are still 74 in the two-context trace. The production manifest assigns a dedicated static buffer to each RX lane. Lowering `max_active` to one limits the number admitted simultaneously. The static SRAM budget still includes every configured buffer, state object, driver and alignment gap. [Fixed inputs and high watermarks](../../../research/m1/transport/vectors.json)

**When can the control task adopt a sample?** A separate admission calculation uses a 100 Hz, four-byte Compact sample. On a 1 Mbit/s bus a single frame is budgeted at 160 µs. Its deadline and lifespan are both 5,000 µs. One low-priority frame may block it. One higher-priority flow has period 20,000 µs, burst 1 and zero jitter. The channel bound increases from 320 to 480 µs and stabilizes. Add 300 µs at the source, 200 µs to feed the driver, 400 µs for reception and local delivery, and 1,000 µs for the task to adopt it. The endpoint bound is 1,380 µs, the adoption bound 2,380 µs and the margin 2,620 µs. A missing bound prevents hard admission. Equality at the deadline also fails. [M0 admission algorithm](010-qos.md) · [Independent budget inputs](../vectors/budgets.json) · [Production budget interface](../../../include/xlink/transport/budget.h)

`xlink_transport_admit` takes one outstanding job with a deadline no longer than its period. Supply the maximum number and service time of lower-priority frames already committed to a FIFO, any bounded carry-in, and the period, burst, jitter and service of every higher-priority flow. Each arbitration point incurs blocking and interference again. A missing FIFO bound gives `XLINK_UNSUPPORTED`. Zero committed frames denotes an established zero. Reaching the deadline gives `XLINK_TIMEOUT`. If the fixed-point search cannot certify convergence in 64 iterations it gives `XLINK_EXHAUSTED`. Only success writes the result. [C acceptance cases](../../../tests/contract/test_transport_budget.c)

## What the tests exercise

The host interoperability test compares both directions with six fixed M1 Canonical records and checks Classic and FD sizes from a one-byte record to the 65,535-byte maximum. The expected data includes each complete frame and its physical DLC. A standalone codec test checks decoded fields, bytes and error returns, linking only the codec. The endpoint integration test also checks static flow bindings, both node generations and timed admission. Installed-package acceptance requests the raw transport, endpoint and Linux port in separate C and C++ projects and checks their actual dependencies. [Installed-package test](../../../tests/integration/install.cmake) · [Codec contracts](../../../tests/contract/test_codec.c) · [Frame vectors](../../../tests/integration/test_transport_vectors.py) · [Endpoint vectors](../../../tests/integration/test_transport_endpoint.py)

A Linux CAN frame consumer can request `socketcan_transport`, whose only dependency is `transport`. For delivery to a local node over SocketCAN, request `COMPONENTS endpoint socketcan_transport` and link both `xlink::endpoint` and `xlink::socketcan_transport`. The adapter borrows a configured CAN_RAW descriptor and uses nonblocking reads and writes. The regular test uses a Unix datagram socketpair to exercise the Linux frame ABI. On Linux with an existing `vcan0`, the command below opens two CAN_RAW sockets to send and receive Classic and FD frames. An FD-enabled vcan interface has MTU 72 bytes. On Linux 6.12.113 vcan, two local kernels exchanged a 256-byte SAMPLE in 76 Classic frames or six FD frames, and a four-byte Compact sample in one Classic frame. A successful Linux write transfers a copy to the OS kernel. [Reproducible CI network namespace](../../../.github/workflows/ci.yml) · [SocketCAN fixture](../../../tests/integration/transport_socketcan.c) · [Linux adapter](../../../include/xlink/ports/linux/socketcan.h)

```sh
./build/transport/tests/xlink_transport_socketcan vcan0
```

## Firmware resource measurements

Target tests feed the two complete M1 records through the production sender and receiver, linking separate Classic and FD images for that same bounded workload. The simulated driver and MCU simulators expose frame choices, reassembly, flash, static SRAM and the stack of the executed path. Classic background/control frames occupy 150/103 DLC data bytes in total. FD uses 84/64 bytes. On FD the first background frame contributes 60 bytes, then 51 control bytes coexist with them, giving a peak of 111 bytes appended. The FD control record takes one scheduling opportunity. Its duration depends on the actual arbitration and data bitrates. Both frame scratch and the copied driver mailbox grow from 8 to 64 bytes on FD. The archived records identify each image's ABI, toolchain, build inputs and linked symbols. [Interleaved target fixture](../../../tests/integration/transport/interleaved.c) · [AVR measurements](../../../tests/integration/transport/avr.json) · [Cortex-M0 measurements](../../../tests/integration/transport/arm.json) · [Measurement entry point](../../../tests/integration/transport/measure.py)

TI MSP430 GCC 9.3.1.11 also built the two-lane Classic, two-lane FD and Compact receiver images. All three ELFs ran to successful exit in the GNU MSP430 16-bit simulator. CI retains their ELFs and maps. The stack numbers below come from AVR and Cortex-M0 stack-pointer observations. [Cross-ABI CI jobs](../../../.github/workflows/ci.yml)

To reproduce the images in the table, install Ninja, AVR GCC and avr-libc, simavr development files, the Arm GNU bare-metal toolchain and QEMU with its micro:bit machine. The command retains ELF and linker maps for successful links, simulator observations and target JSON.

```sh
python3 tests/integration/transport/measure.py all --output build/m3-transport
```

| Standalone image | Flash (B) | Static SRAM (B) | Observed stack (B) | SRAM after static and stack (B) |
| --- | ---: | ---: | ---: | ---: |
| ATtiny85 · Compact publisher | 1,498 | 58 | 122 | 332 |
| ATtiny85 · Compact direct RX | 7,822 | 187 | 237 | 88 |
| ATmega328P · two Classic lanes | 15,338 | 816 | 191 | 1,041 |
| ATmega328P · two FD lanes | 15,334 | 928 | 191 | 929 |
| ATmega328P · Compact RX | 15,228 | 253 | 294 | 1,501 |
| Cortex-M0 · two Classic lanes | 8,988 | 664 | 332 | 15,388 |
| Cortex-M0 · two FD lanes | 8,996 | 776 | 332 | 15,276 |
| Cortex-M0 · Compact RX | 9,000 | 172 | 496 | 15,716 |

Compared with the first M3 release, the same toolchains and workloads give identical flash, static SRAM and observed stack for the ATtiny85 publisher and all four two-lane images. SDK 2 increases the cost of Compact receive. In flash, static SRAM and observed stack order, the increases are 112, 4 and 6 B for ATtiny85 direct RX, 186, 4 and 6 B for ATmega328P full RX, and 92, 0 and 16 B for Cortex-M0 full RX. Use the current table when budgeting a receiver. [First M3 measurements](https://github.com/X-Gen-Lab/xgen-link/blob/60d20e55f128695ca25a5b47bcb42e168e936283/docs/specification/en/m3-transport.md)

**512-byte leaf.** The publisher image includes the driver's eight-byte mailbox. It rejects an old generation, retries the original sequence after BUSY and verifies the copied frame after input reuse. The observed stack is 6 B below the 128 B stack allocation. Its 332 B of free SRAM covers the 128 B application reserve and 144 B margin, leaving 60 B. Direct RX validates a normalized frame, feeds a Compact endpoint and runs a deferred M2 callback. Its 88 B of free SRAM misses that partition. With the full RX state machine and Compact endpoint, the linker reports a flash overflow of 5,142 B on the 8 KiB ATtiny85. These images use `-Os -fno-lto -mcall-prologues`. [Publisher firmware](../../../tests/integration/transport/publisher.c) · [Receiver firmware](../../../tests/integration/transport/compact.c)

**16 KiB Cortex-M0.** Reserving the M0 reference allocation of 6,144 B for the application and 3,072 B for margin leaves 6,172 B for the two-lane Classic workload and 6,060 B for FD after the measured stack. These fixtures cover the modeled driver and selected communication code. Additional nodes, application callbacks and interrupt nesting require a new budget. The 2 KiB ATmega328P results report the measured remainder for a product to allocate. [M0 resource partitions](011-resource-model.md)

M8 attaches a real controller and transceiver to measure mailbox ordering, IRQ/DMA last access, retransmissions, source age, task jitter and worst-case latency. Redo admission for the product's hardware, load and clocks. M3 ends at single-hop delivery. M4 adds end-to-end reliability and M5 adds multihop route selection. [Milestones](README.md)
