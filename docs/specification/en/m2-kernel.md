# M2 · Local communication kernel

The first production XLink Next component is the separately linkable C11 library `xlink::kernel`. A static flow addresses two endpoints within one runtime. The sender copies its payload into the flow's dedicated slot, and the executor calls the destination on a later step. The caller supplies all node state, slots and payload storage. Local delivery consumes zero physical frames. [中文](../m2-kernel.md) · [Public C interfaces](../../zh/api.md#api-kernel) · [Three M1 representations](m1-results.md)

![A submitter copies four velocity bytes into a dedicated flow slot. On a later executor step the endpoint borrows those bytes until its callback returns.](../figures/m2-local.svg)

## Run and integrate

Build the local kernel and host example from the repository root. A library-only build needs CMake 3.21 or later and a C11 compiler. Running the acceptance tests below also requires Python 3.10 or later and a C++17 compiler for the installed SDK consumer. [Runnable deployment](../../../examples/multi_node/main.c)

```sh
cmake -S . -B build/kernel -DXLINK_BUILD_TRANSPORT=OFF -DXLINK_BUILD_EXAMPLES=ON -DXLINK_BUILD_TESTS=ON
cmake --build build/kernel
./build/kernel/examples/xlink_kernel_local
ctest --test-dir build/kernel --output-on-failure --no-tests=error
cmake --install build/kernel --prefix "$PWD/build/kernel-sdk"
```

The example submits four velocity bytes from node `0x0101` to node `0x0102` and immediately clears the source array. The executor delivers the sample at 1,200 µs on its local clock, with 3,800 µs remaining before expiry at 5,000 µs. The printed values come from the receiving callback.

```text
flow=70001 sequence=16909060 linear=-123 mm/s angular=45 mrad/s
```

Point `CMAKE_PREFIX_PATH` at the installation prefix, include `<xlink/runtime/kernel.h>` and link the kernel. Requesting the `kernel` component brings in just the local delivery library. [Package configuration](../../../cmake/XLinkConfig.cmake.in)

```cmake
find_package(XLink 2 CONFIG REQUIRED COMPONENTS kernel)
target_link_libraries(app PRIVATE xlink::kernel)
```

## Static configuration and delivery

| Owner | Provides | Lifetime |
| --- | --- | --- |
| Deployment | Nonzero address domain, node IDs, and each flow's ID, source and destination nodes and endpoints, kind, traffic class, schema, exact payload length, handler and context | Configuration and static tables live through successful `xlink_kernel_deinit` |
| Runtime | Zero-initialized `xlink_kernel_t`, instance-local node state, one slot per flow in manifest order and disjoint writable storage | Each instance has its own storage. An RPC slot also needs an `xlink_kernel_rpc_t`. A timed flow needs a u64 expiry value |
| Sender | Current source and target generations, identity and payload valid for the flow. An empty schema permits a null data pointer | A successful `xlink_kernel_submit` lets the sender reuse its input. A SAMPLE may replace a pending sample on that flow |
| Endpoint | Bound flow and read-only message view passed to the callback | Borrowed through callback return. To stage work elsewhere, copy the required data, identity and deadline, and check freshness again at adoption |

`xlink_kernel_init` checks the complete manifest and slot capacities before initializing any node as UNBOUND. The deployment assigns flow IDs across its manifests. Each kernel verifies uniqueness in its own table. Submission selects a flow by ID. Several flows may share an endpoint pair and operation, with independent schemas, traffic classes, quotas and sequence cursors. [Static object model](003-object-model.md) · [Public header](../../../include/xlink/runtime/kernel.h)

The product calls `xlink_kernel_bind` to publish a trusted, nonzero, strictly increasing generation for each node. A single runtime can initialize directly. For multiple runtimes, serialize publication and pass all existing and proposed manifests to `xlink_kernel_check_partition`. A repeated node ID in one domain gives `XLINK_DUPLICATE` and the existing runtime continues operating. The check covers every reserved local node in each manifest, including UNBOUND nodes. M3 lets a manifest declare a trailing list of peer references. Those entries carry no local address claim. [Logical addressing](004-addressing.md) · [M3 peer integration](m3-transport.md)

Independent restarts within one runtime keep its manifest. To migrate an address across runtimes, drain its old node and revoke the old owner's ability to submit. An initialized runtime's node roster stays fixed through deinitialization. When rebuilding the affected manifests, preserve the address claims of all siblings and check the complete new deployment.

**SAMPLE.** Submit a u32 sequence. An equal value gives `XLINK_DUPLICATE`, an old value or exactly half the sequence space gives `XLINK_DENIED`, and a jump beyond the configured window gives `XLINK_EXHAUSTED` and requires a trusted rebind. The deployment bounds the publication rate, observation gap and old-sample residence to justify the window. Timed flows use an absolute deadline in local monotonic microseconds derived from source acquisition. Both admission and dispatch check the clock. The record expires at equality. Untimed flows require no deadline storage or clock read. [Serial arithmetic](006-identity.md) · [Time contract](013-time-model.md)

**REQUEST and successful RESPONSE.** Records carry a message ID, requester generation and transaction ID. The requester generation matches the source for REQUEST and the destination for RESPONSE. The success outcome is zero. An occupied RPC slot or a slot lent to a callback returns `XLINK_BUSY` on another submission. An operation can use separate request and reply flows. The transaction owner is responsible for service execution, reply correlation and settlement. [Message semantics](005-message-semantics.md)

A main loop, a FreeRTOS task or a Zephyr thread can own the same local kernel. Both RTOS examples read two events from an OS queue. The kernel owner sends a one-byte sample to the peer for each event, steps one item and shuts down after checking delivery in both directions. Each OS supplies the queue and wakeup. A product qualifies its own interrupts and driver completions. [FreeRTOS example](../../../examples/multi_node/freertos) · [Zephyr example](../../../examples/multi_node/zephyr) · [Shared runtime owner](../../../examples/multi_node/owner.c)

## Stepping and shutdown

`xlink_kernel_step` consumes up to the supplied number of work items and reports the actual count. One item delivers or discards a record, or moves one node to DRAINED. The executor checks slots and nodes in round-robin order. The endpoint reads the CRITICAL, REALTIME, TRANSACTIONAL or BACKGROUND class from the static flow. To turn an item budget into a time budget, the product must bound its callback duration. [Execution contract](012-execution-model.md)

For F flows and N nodes, submission checks at most F IDs and then copies the fixed payload. `xlink_kernel_ready` examines at most F + N positions. With a budget B, a step examines at most (B + 1) × (F + N) positions, with no scan for a zero budget. Recursive stepping from an endpoint returns `XLINK_BUSY` with zero work. A callback may submit on another available flow. That endpoint runs after the current callback returns. [Executor implementation](../../../src/runtime/kernel.c)

| Node transition | Observable behavior |
| --- | --- |
| UNBOUND → ACTIVE | Successful binding enables submission and receipt. A failed bind preserves the current state and sibling capacity |
| ACTIVE → QUIESCING | `xlink_kernel_quiesce` closes new work in both directions. Subsequent steps cancel pending copies involving this binding. A running handler retains its borrowed view until it returns |
| QUIESCING → DRAINED | Keep stepping until all local slots and callbacks involving this node have been released. Independent flows between active siblings remain available |
| DRAINED → UNBOUND | Call `xlink_kernel_unbind` with the retiring generation. Reactivating the address requires a higher generation. The runtime can be released after all nodes are unbound |

A callback may request quiescence. Let it return to end the borrow, continue stepping and unbind after drain. Storage remains live while the node is QUIESCING. Across runtime destruction and reinitialization the product fences old callers and provides generation uniqueness. [Lifecycle](015-lifecycle.md) · [Production contract tests](../../../tests/contract/test_kernel.c)

## Target resources and qualification boundary

The host interoperability test compares six production callback views field by field against the logical records decoded from M1's fixed bytes. Four SAMPLEs carry 0, 4, 8 and 256 bytes. The remaining records are a REQUEST and a successful RESPONSE. A second run sets the high bits in generations and RPC identities and uses the largest u32 sample sequence to check that the local path preserves their full width. [Six interoperability cases](../../../tests/integration/test_kernel_vectors.py)

The single-node images have two endpoints and one untimed SAMPLE flow. The caller reads the sequence and four velocity bytes from an eight-byte input cell, reuses the cell and verifies delivery, duplicate rejection, quiescence and drain. A second Cortex-M0 image runs the two-node timed example above. The linker map accounts for flash and static SRAM across each complete image. simavr and QEMU record the lowest stack pointer during the corresponding workload. [Leaf firmware](../../../tests/integration/kernel/leaf.c) · [Raw ATtiny85 record](../../../tests/integration/kernel/avr.json) · [Raw records for both Cortex-M0 images](../../../tests/integration/kernel/arm.json)

The table reports the local-kernel workload rebuilt with the current SDK. The original M2 ATtiny85 image used 5,010 B of flash, 86 B static SRAM and 83 B of observed stack. [M2 release measurements](https://github.com/X-Gen-Lab/xgen-link/blob/d23b14620e0add5f94c951b6b53a079e44316471/docs/specification/en/m2-kernel.md)

| Standalone image | Flash (B) | Static SRAM (B) | Observed stack (B) | SRAM after static and observed stack (B) |
| --- | ---: | ---: | ---: | ---: |
| M1 Compact codec, ATtiny85 | 2,268 | 133 | 145 | 234 |
| M2 single node, ATtiny85 | 5,230 | 88 | 89 | 335 |
| M2 single node, Cortex-M0 | 3,760 | 72 | 200 | 16,112 |
| M2 two nodes and a clock, Cortex-M0 | 3,692 | 128 | 204 | 16,052 |

The ATtiny85's 88 B of static SRAM comprises 27 B for the flow, 15 B for its slot, 15 B for deployment configuration, 12 B for the node, 8 B for the input cell, 5 B for the runtime, 4 B for the copied payload, 1 B for the test callback count and 1 B of alignment. M0 allocates 112 B to communication and 128 B to stack on this 512 B device. This image comes in 24 B and 39 B below those allocations. Of the remaining 335 B, 128 B is reserved for the application and 144 B for margin, leaving another 63 B. [M0 resource allocation](011-resource-model.md)

The M1 Compact image measured on-wire encoding and decoding, with 126 B of static SRAM attributable to representation and configuration. The three M2 images measure local delivery. The two Arm workloads exercise different paths and retain different sections at link time, so their flash sizes cannot be subtracted to price an additional node. Deployments adding a physical driver, nesting interrupts or running other application callbacks must measure that complete path. [M1 resource comparison](m1-results.md)

With AVR GCC, avr-libc, simavr development files, the Arm GNU bare-metal toolchain and QEMU's micro:bit model installed, rebuild from the repository root. Each image retains its ELF and map. Two JSON files record the toolchains, build inputs and stack observations. The Arm file's `two_node` entry covers the timed example. CI also runs the single-node leaf with TI's toolchain for the 16-bit MSP430 ABI. [Measurement command](../../../tests/integration/kernel/measure.py) · [Target CI jobs](../../../.github/workflows/ci.yml)

```sh
python3 tests/integration/kernel/measure.py all --output build/m2-kernel
```

M2 qualifies local COPY, atomic static configuration, runtime and sibling isolation, work budgets, generations and callback lifetimes. M3 takes up physical link scheduling, backpressure and driver completion. M4 adds end-to-end retry, deduplication and reliable transactions. M8 measures IRQ/DMA drain, physical latency and application headroom on a product bench. The three M2 results above apply to the simulated local workloads. [M0 milestones](README.md)
