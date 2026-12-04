# XLink Next · M0 architecture baseline

The default C11 SDK can deliver a sample between two nodes on one chip or send a single-hop record over Classic CAN or CAN FD. Applications can use the local kernel, codec or transport independently. An application delivering a remote record to a local flow links the endpoint component. On Linux, the SocketCAN port depends only on the transport. [Source modules and dependencies](002-architecture.md) · [Local example and image costs](m2-kernel.md) · [CAN transport and timing budgets](m3-transport.md) · [中文](../README.md)

The 15 M0 chapters and 16 architectural decisions define the system contracts. M1 compared encodings, resources and scheduling parameters. M2 and M3 implement the selected Canonical A, Compact and Local representations. M4 adds reliable events, RPC and bounded streams. M5 adds static routing, multicast and authorized RPC gateways. M6 adds trusted time, security associations and configuration snapshots. M7 connects the leaf, controller, configuration MCU and Linux relay in a reproducible system. [M7 deployment](m7-deployment.md) · [M1 research](m1-results.md) · [M4 delivery](m4-delivery.md) · [M5 routing](m5-network.md) · [M6 assurance](m6-assurance.md) · [Architecture decisions](../../adr/en/README.md)

Pinned Git revisions preserve the Wire v1 format, APIs, tools and deployment results. Use PR #8 to reproduce the original comparison and the M3 merge commit to reproduce the release that shipped both stacks. [PR #8 comparison baseline](https://github.com/X-Gen-Lab/xgen-link/tree/4e8576f467bdc73e6e266ad009e8689cc4cbcac7) · [Historical M3 snapshot](https://github.com/X-Gen-Lab/xgen-link/tree/60d20e55f128695ca25a5b47bcb42e168e936283)

## Follow a business operation to an observable outcome

| Task | Reading path and result |
| --- | --- |
| Select capabilities for a 512 B sensor or several nodes on one chip | [001 Requirements](001-requirements.md) → [002 Architecture](002-architecture.md) → [003 Objects](003-object-model.md). Identify the owners of devices, execution domains, nodes, endpoints, interfaces, links, channels and flows |
| Move a local operation across a mixed network | [004 Addressing](004-addressing.md) → [005 Semantics](005-message-semantics.md) → [006 Identity](006-identity.md). Specify the route and feedback, distinguishing new samples, old transactions and delayed callbacks |
| Build an independent codec for the same velocity sample | [007 Canonical](007-canonical-encoding.md) → [008 Compact](008-compact-encoding.md). Recover the same logical value field by field and check bytes, CRC, hop lifetime and unsupported capabilities |
| Decide whether a 100 Hz control target can be adopted within 5 ms | [009 Transport](009-transport.md) → [010 QoS](010-qos.md) → [013 Time](013-time-model.md). Follow arbitration, mailboxes and task scheduling through application adoption |
| Budget RAM and remove a node safely | [011 Resources](011-resource-model.md) → [012 Execution](012-execution-model.md) → [015 Lifecycle](015-lifecycle.md). Account for static storage, transactions, drivers and coincident stacks, then identify last access |
| Place a device across a trust boundary | [014 Security](014-security-model.md) → [004 Addressing](004-addressing.md). Identify who authenticates, who may call the endpoint, where protection terminates and how restart is handled |

## Invariants and review criteria

| Invariant | Observable violation | How to check |
| --- | --- | --- |
| I01 Memory safety and return | A buffer is reused while a DMA engine or callback can still access it | [011 Resources](011-resource-model.md), [015 Lifecycle](015-lifecycle.md), LIFETIME-DMA |
| I02 Bounded resources | Admission beyond capacity overwrites protected feedback, history or reassembly | [005 Semantics](005-message-semantics.md), [009 Transport](009-transport.md), POOL-RESERVE, RPC-HISTORY |
| I03 Failure preserves state | Backpressure consumes a refused record or partial assembly exposes an address | [003 Objects](003-object-model.md), [009 Transport](009-transport.md), forward retry and binding rollback cases |
| I04 Expired controls cannot take effect | Adoption at or beyond expiry, or replacing source age with arrival time | [010 QoS](010-qos.md), [013 Time](013-time-model.md), age boundary and synchronization loss |
| I05 Generation isolation | An old request, response or driver ticket mutates a new incarnation | [006 Identity](006-identity.md), SAMPLE-ORDER, RPC-CLIENT, LIFETIME-DMA |
| I06 Bounded reliable delivery | An early ACK settles a later stage, a retry repeats execution, or completion fires twice | [005 Semantics](005-message-semantics.md), EVENT-ACK, RPC-HISTORY, STREAM-CREDIT |
| I07 Analyzable service opportunities | One background submission monopolizes the driver indefinitely and starves an admitted channel | [009 Transport](009-transport.md), [010 QoS](010-qos.md), response time and unknown interference |
| I08 Authority and security strength | Rerouting, restart or unauthenticated discovery adds authority, or a nonce counter is allocated twice | [004 Addressing](004-addressing.md), [014 Security](014-security-model.md), ROUTE-ADMISSION, SECURITY-LEASE |
| I09 Lifecycle | An instance reaches DRAINED while transactions, borrows, driver references or callbacks remain | [012 Execution](012-execution-model.md), [015 Lifecycle](015-lifecycle.md), both completion orders |
| I10 Trimming and isolation | A single static leaf reserves RPC/routing state, or removing a sibling breaks another quota | [002 Architecture](002-architecture.md), [011 Resources](011-resource-model.md), target-ABI examples. M2/M3 check the final ELF |

## Reproduce the experimental inputs

Run the following from the repository root with Python 3.10 or later. It compares fixed inputs with independent expected outcomes and exits nonzero on a mismatch.

```sh
python3 docs/specification/vectors/check.py
```

The [entry point](../vectors/check.py) runs these three independent checks. Keep the scripts and JSON files in the same directory when downloading them separately.

| Corpus | What is compared |
| --- | --- |
| [Encoding vectors](../vectors/encoding.json) · [checker](../vectors/check_encoding.py) | Canonical and Compact decoding, Local semantic equivalence, RPC reverse correlation, immutable PDU and hop envelope, corrupt and unsupported inputs |
| [Budget vectors](../vectors/budgets.json) · [checker](../vectors/check_budgets.py) | Utilization, nonpreemptible blocking, interference and response time, applicable T0–T4 conditions, source age, narrow-clock wrap, target ABI alignment, SRAM allocation and history capacity |
| [Behavior traces](../vectors/contracts.json) · [checker](../vectors/check_contracts.py) | State after each input, return count, feedback stage, history/credit, restart isolation and path refusal |

Under the specified reference load a four-byte velocity target fits one Compact CAN frame. At 100 Hz, 1 Mbit/s and a 160-bit frame budget it occupies 1.6% of the bus. Conditional end-to-end adoption takes at most 2,380 µs, leaving 2,620 µs against a 5,000 µs deadline. The listed load, mailbox, driver and task bounds must hold. This single-frame representation carries no source timestamp or end-to-end authentication. A 512 B leaf's 112 B communication region and 128 B stack are allocation targets. The previous implementation already observed 174 B of stack. Both examples include conditions that invalidate their conclusions.

## M1 experiment register

Record the workload, candidate parameters, refused combinations, raw results and reproduction command for every comparison. A smaller encoding must still meet the same business, trust and time contract. Revise a failed candidate and its vectors, then rerun. Open questions remain assigned to the applicable implementation or board milestone.

| Choice | Comparison and observable | Decision condition |
| --- | --- | --- |
| Canonical header and extensions | Empty payload, 4/8 B samples, RPC in both directions and bulk chunks. Count endpoint and hop overhead separately | Independent byte interoperability, preservation of required identity and bounds, total bytes and frames for each workload |
| Compact CAN identifier | Same and different flows, wrong priority and conflicting transmitters | Prove unambiguous mapping on one trusted link. Report available IDs, frames, arbitration order and unsupported guarantees |
| SAMPLE sequence width | Compare 16 and 32 bits across wrap, half range, delayed frames and rebind | Prove the strict half-range condition at the chosen rate/residence bound and demonstrate generation isolation |
| Multichannel TX/RX segments | Block one transfer, interleave two, lose the final segment and apply upper-layer backpressure | Verify original PDUs, per-hop lifetimes, queue peaks, per-frame scheduling boundaries and RX slot release |
| Target memory layout | AVR and Cortex-M0, static direct path versus bounded pools and sibling nodes | With matched toolchain, workload and linker options measure Flash, static RAM and observed stack. Check ABI alignment and reserve |
| Reliable transaction window | Stop-and-wait versus a bounded sliding window with lost request/response, full history and peer restart | Count repeated effects, throughput, feedback latency, retained bytes and cancellation completions |
| COPY, BORROW, TRANSFER | Same payload and peripherals with cancellation before return and return before settlement | Observe last access and return, copied bytes, latency and additional mutable state |
| Protected representation and counter recovery | Same business operation on trusted cleartext, hop-protected and endpoint-protected paths, including restart and counter leases | Preserve every required protection. Report payload capacity, cryptographic state, durable write frequency and recovery |
| Time mapping | Known/unknown residence, growing uncertainty, lost synchronization and asymmetric paths | The bound excludes over-age adoption. Missing evidence causes refusal. M8 measures physical clock and bus error |

M0 supplies specifications and fixed corpora. M1 supplies candidate comparisons, independent codecs and resource measurements. M2 delivers a heap-free local kernel, M3 single-hop transport and admission, and M4 reliable delivery. M5 delivers static routing, multicast and authorized proxies. M6 delivers trusted time, security, management snapshots and Linux recovery. M7 runs two end-to-end workloads and records the bytes from simulated firmware and the Linux relay's path change. M8 measures physical latency, worst-case timing, DMA drain and power-loss persistence on the product bench, which remains unavailable. [M7 acceptance](m7-deployment.md)
