# Specification and executable contracts

These chapters define requirements, objects, identity, record bytes and state transitions. A deployment uses the same contracts to compute resources, deadlines and failure outcomes. [System architecture](../../architecture/en/README.md) · [Architecture decisions](../../adr/en/README.md) · [中文](../README.md)

See the [SDK 5 Fabric specification](distributed-system-fabric.md) for execution domains, system admission, configuration and evidence.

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
python3 tests/vectors/check.py
```

The [entry point](../../../tests/vectors/check.py) runs these three independent checks. Keep the scripts and JSON files in the same directory when downloading them separately.

| Corpus | What is compared |
| --- | --- |
| [Encoding vectors](../../../tests/vectors/encoding.json) · [checker](../../../tests/vectors/check_encoding.py) | Canonical and Compact decoding, Local semantic equivalence, RPC reverse correlation, immutable PDU and hop envelope, corrupt and unsupported inputs |
| [Budget vectors](../../../tests/vectors/budgets.json) · [checker](../../../tests/vectors/check_budgets.py) | Utilization, nonpreemptible blocking, interference and response time, applicable T0–T4 conditions, source age, narrow-clock wrap, target ABI alignment, SRAM allocation and history capacity |
| [Behavior traces](../../../tests/vectors/contracts.json) · [checker](../../../tests/vectors/check_contracts.py) | State after each input, return count, feedback stage, history/credit, restart isolation and path refusal |

Under the specified reference load a four-byte velocity target fits one Compact CAN frame. At 100 Hz, 1 Mbit/s and a 160-bit frame budget it occupies 1.6% of the bus. Conditional end-to-end adoption takes at most 2,380 µs, leaving 2,620 µs against a 5,000 µs deadline. The listed load, mailbox, driver and task bounds must hold. This single-frame representation carries no source timestamp or end-to-end authentication. A 512 B leaf's 112 B communication region and 128 B stack are allocation targets. The previous implementation already observed 174 B of stack. Both examples include conditions that invalidate their conclusions.


Use the qualification index to locate milestone and product evidence. [Evidence and product qualification](../../qualification/en/README.md)
