# XLink Next architecture decision records

[SDK 5 Fabric decisions](sdk5-fabric.md) cover distributed execution, durable configuration and deployment evidence.

[SDK 4 system and driver decisions](sdk4.md) cover runtime boundaries, driver capabilities and release evidence.
M0 adopts these sixteen decisions as constraints on implementation and deployment. Byte assignments, cryptographic suites and target-board resource figures require evidence from their respective milestones. Record affected flows, evidence and requalification scope when changing an adopted contract. [M0 specification](../../specification/en/README.md) · [中文](../README.md)

## ADR-001

**Make legacy compatibility a product choice**

Use the pinned PR #8 revision to reproduce the original frames, APIs, tools and resource measurements. The default SDK build, installed components and examples on the main branch use the new architecture. A product that must interoperate with deployed devices can separately install the corresponding endpoint or an explicitly authorized translating gateway. [Archived Wire v1 baseline](https://github.com/X-Gen-Lab/xgen-link/tree/4e8576f467bdc73e6e266ad009e8689cc4cbcac7)

Mixed deployments must verify both protocol endpoints and the mapping of failures. In M1 compare old and new costs for equal payloads and trust requirements. Revisit when a concrete installed base defines the required messages and migration cost. [Requirements and acceptance](../../specification/en/001-requirements.md)

## ADR-002

**Share semantics across representations**

Local uses bounded descriptors, Compact recovers fields from a static channel and Canonical carries general metadata explicitly. A single frame format simplifies inspection but imposes transport overhead on local delivery and eight-byte CAN frames.

Each representation needs an explicit capability boundary. In M1 decode the same SAMPLE and compare addresses, kind, order and payload, then request a source timestamp or end-to-end tag from the static Compact candidate and verify rejection. Restrict a representation when a required field cannot be recovered unambiguously. [Canonical](../../specification/en/007-canonical-encoding.md) · [Compact](../../specification/en/008-compact-encoding.md)

## ADR-003

**Separate devices, resource domains and business entities**

A Device owns hardware, a Runtime owns execution and resources, a Node holds a logical identity, an Endpoint exposes operations and a Flow describes the resource and delivery contract. Replicating drivers and routing tables per node consumes RAM repeatedly. Sharing a Runtime requires separate quotas and generations for each node.

In M2 stop one of two nodes on one Runtime and check that the sibling still delivers. Moving the first node to another device preserves its application address. Review the sharing boundary when the target ABI's marginal state cost or isolation requirements change. [Object model](../../specification/en/003-object-model.md)

## ADR-004

**Share delivery contracts between local and remote operations**

Endpoint authorization, queue admission, completion stages, ownership and failure reporting have the same meaning on either path. A direct recursive local call can avoid queuing but changes callback context, stack use and reentrancy. Local delivery may omit encoding while preserving bounded asynchronous dispatch.

In M2 exercise a single-slot queue, cancellation and a new submission attempted inside a callback. In M4 compare terminal outcomes of the same RPC over local and remote paths. A synchronous product facade must preserve completion and deadline semantics. [Message semantics](../../specification/en/005-message-semantics.md) · [Execution](../../specification/en/012-execution-model.md)

## ADR-005

**Assemble deployments from capabilities**

Select codecs, routing, transactions, time and security independently. Fixed profiles can serve as deployment presets. Inferring dependencies from presets alone makes a pure router retain transaction history or forces an authenticated endpoint to enable routing. Assembly must check dependencies, limits and incompatible combinations for each flow.

Build a telemetry leaf, a router without local application endpoints and an authenticated RPC endpoint. Check that absent state has zero capacity and that advertised capabilities implement their failure paths. New presets preserve capability semantics. Use target ELF files, maps and workspace reports when considering consolidation. [Modules and capabilities](../../specification/en/002-architecture.md) · [Resources](../../specification/en/011-resource-model.md)

## ADR-006

**Connect the core to systems and hardware through narrow ports**

The core receives time, admitted input and a work budget. Deployed providers supply drivers, clocks, storage, wakeups and crypto jobs. Embedding an OS task or vendor handle simplifies one device's startup at the expense of bare-metal operation, multiple runtimes and independent verification.

Exercise the core with a single-threaded owner in M2. In M3/M7 check busy-without-consumption, final access, shutdown and error propagation on real ports. Extend a port when an identified platform cannot otherwise express a required hardware completion. [Executor and providers](../../specification/en/012-execution-model.md)

## ADR-007

**Model each delivery semantic explicitly**

SAMPLE replaces a pending stale value, reliable EVENT retains identity and duplicate history, RPC correlates a pair of endpoints and a transaction, and Stream bounds outstanding bytes through offsets and credit. A generic command with a reliable bit conflates expiry, acknowledgment and durable commit.

In M4 inject expired samples, lost ACKs, duplicate requests, invalid windows and interrupted transfers into their respective contracts. Charge retained history and durable Stream recovery to the capabilities that require them. Share internal algorithms when completion and fault behavior match. [Message semantics](../../specification/en/005-message-semantics.md)

## ADR-008

**Give each identity its own scope**

Node generation, per-flow sample sequence, logical message identity, transaction reference and security counter have separate owners, lifetimes and comparison rules. Sharing one incrementing number lets fast samples exhaust reliable identities and can reuse a nonce after reset. Separation costs state and sometimes additional encoded references.

Check sample wrap, a delayed old response and post-reset retries in M1/M4. Check key aliases and counter leases in M6. Revisit widths with peak rate, maximum residence, reboot frequency and persistent storage guarantees. [Identity and duplicate handling](../../specification/en/006-identity.md) · [Security](../../specification/en/014-security-model.md)

## ADR-009

**Admit real-time traffic by flow contract**

Each flow declares its period or minimum separation, burst, payload, deadline, lifespan, path, required time capability and resource quota. Priority alone cannot bound lower-priority work already in flight. Average utilization cannot establish when a control task adopts a value.

Deployment supplies assumptions and recomputable bounds for each path segment. In M3/M7 test both a known driver queue bound and an unknown FIFO depth and observe admission or refusal. Re-admit on changes to the path, load or clock-error bound. [QoS and budgets](../../specification/en/010-qos.md) · [Time](../../specification/en/013-time-model.md)

## ADR-010

**Schedule bounded channels at physical transmission boundaries**

Transport supplies bounded TX/RX contexts for independently scheduled channels. CAN can select again at frame boundaries. UART DMA has nonpreemptible records. A single TX context held until a whole background PDU completes makes blocking increase with the entire PDU.

Concurrent contexts cost receive slots and driver state. In M3 interleave two transfers, lose a final segment and introduce backpressure. Check progress, release and maximum blocking. A single-context binding can serve deployments whose contracts it meets. Re-evaluate admission after a mailbox or DMA policy change. [Transport](../../specification/en/009-transport.md) · [QoS](../../specification/en/010-qos.md)

## ADR-011

**Cap every mutable resource class**

Independently limit nodes, flows, descriptors, buffers, transport contexts, transactions, history, security, drivers and stacks. Shared capacity improves utilization. Per-node and class reservations protect essential feedback from background work. Caller-provided allocators must enforce their caps.

In M2/M3 test each limit and one attempt beyond it. Check error propagation, reclamation and other nodes' progress. Recalculate total RAM from the target ABI, alignment and actual ELF. Recheck every reserve after changing capacity or sharing policy. [Resource model](../../specification/en/011-resource-model.md)

## ADR-012

**Hand off buffers and lifecycle explicitly**

COPY, BORROW and TRANSFER define ownership after acceptance or rejection and identify the final access event. Copying limits the caller's lifetime burden for short payloads. Zero copy can save bandwidth at the cost of longer borrows and drain paths. Cancellation and protocol timeout can both precede DMA completion.

In M2/M3 verify exactly one release under late and duplicate completions, IRQ withdrawal, stopped ingress and node rebinding. If a driver cannot prove final access, use a copy or keep its storage isolated until verified hardware drain. [Resources](../../specification/en/011-resource-model.md) · [Lifecycle](../../specification/en/015-lifecycle.md)

## ADR-013

**Separate data and control planes**

Deadline-sensitive delivery reads admitted routes, time, security and resource configuration. The control plane handles discovery, authorization updates, time mapping and topology changes, publishing validated state atomically. Synchronous discovery or recomputation in the data path introduces network-size-dependent waits.

The split requires revisions, leases and revocation rules. In M5/M6 interrupt the controller, replace a snapshot and expire credentials while work is active. Each operation must see a coherent snapshot and obey the applicable failure policy. Revisit scheduling if worst-case publication interferes with delivery. [Architecture](../../specification/en/002-architecture.md) · [Addressing](../../specification/en/004-addressing.md)

## ADR-014

**Start with static deployment and select dynamic management as needed**

Static addresses, neighbors, flows and capabilities let a constrained node communicate at startup. When topology changes, discovery yields candidates. A trusted manager publishes leased configuration after checking address conflicts, authorization and resources. Mandatory discovery adds startup dependencies and state to every leaf.

In M5/M6 operate a static leaf without a manager and inject untrusted announcements and expired leases. Neither can install an unauthorized route. Revisit for products requiring zero-touch enrollment once the registrar, conflict recovery and offline policy are defined. [Addressing](../../specification/en/004-addressing.md) · [Security](../../specification/en/014-security-model.md)

## ADR-015

**Assign functional safety decisions to the product**

Communication reports expiry, loss of liveness, refusal, identity and completion stage. The product owns hazard analysis, final actuation conditions, its fail-safe state and an independent stop mechanism. Interpreting an ACK or critical priority as proof of physical braking skips device-state and feedback checks.

In M7/M8 interrupt the link in the product reference deployment, measure detection and verify the required physical response. Record the work as pending until the safety requirement and hardware exist. Reassess when the product's safety requirements or intended use change. [Time and actuation](../../specification/en/013-time-model.md) · [Safety boundary](../../specification/en/014-security-model.md)

## ADR-016

**State the scope of each piece of evidence**

Distinguish specification derivation, host and processor simulation, target measurements and theoretical bounds under stated assumptions. Record workload, toolchain, path, observation points and fault model. Existing Wire measurements supply a comparison baseline. A new implementation requires its own evidence.

M0 provides reproducible contract vectors, M1 compares encodings under equal conditions, and M8 qualifies a particular board, load and interference model against RAM reserves and deadlines. Withdraw the corresponding claim and revise the model if a premise is missing or an observation exceeds its bound. [Requirements and acceptance](../../specification/en/001-requirements.md) · [Budgets](../../specification/en/010-qos.md)
