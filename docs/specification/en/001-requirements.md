# 001 · Requirements and acceptance boundaries

M0 fixes observable communication behavior across on-chip, intra-board, inter-board and cross-domain deployments. “Must” denotes an acceptance condition for a future implementation. Candidate bytes and worked budgets are subject to M1 experiments. The comparison baseline is the [Wire v1 reference deployment at 4e8576f](https://github.com/X-Gen-Lab/xgen-link/commit/4e8576f467bdc73e6e266ad009e8689cc4cbcac7).

## Four reference deployments

| User and workload | Minimum composition | Resource or path acceptance |
| --- | --- | --- |
| 512 B SRAM leaf, fixed sensor | Static SAMPLE, one attachment, fixed schema, Compact | Account separately for the final ELF, coincident stack usage and application reserve. The deployment proves restart isolation. Losing that proof stops channel intake |
| 4 KiB MCU answering configuration requests | One node, stop-and-wait transactions, bounded replay history, monotonic clock | Losing the first response replays the original result. Full history refuses a new request and retains existing results |
| Control MCU with 16 KiB or more, several local nodes | Local delivery, independent generations and quotas, time contract, bounded channels | A saturated background flow leaves capacity for control and feedback. Removing a node leaves sibling delivery active |
| Linux host and two-interface relay | Static routing, Canonical, multiple executors, optional IPC, management and a trusted gateway | Loss of the primary path triggers alternate-path admission. The endpoint observes delivery results. Gateway authorization and security termination are traceable |

These capacities are design environments. Board resources, IRQ nesting, bus load, clock uncertainty and the product's allocation determine deployability. Processor word size does not select the capability set. M7 supplies the firmware for three MCU targets, the Linux relay and two reproducible application paths. [M7 implementation and resources](m7-deployment.md)

## Traceable requirements

| ID | Observable contract | Acceptance method |
| --- | --- | --- |
| R01 | Logical addresses are independent of physical interfaces. A Runtime can host several Nodes and a Device can host several Runtimes | Move an endpoint from local delivery to another interface, preserving its address and business result. Run the same node number in two domains concurrently |
| R02 | Local, Compact and Canonical recover every semantic attribute and identity required for an admitted flow | Recover the same four-byte sample in all three representations. A flow requiring source time or end-to-end authentication must be refused if the capability intersection omits it |
| R03 | SAMPLE accepts a fresh, valid value in the active generation. Reliable events and RPC have explicit acknowledgment stages, deduplication horizons and bounded retries | Exercise reordering, the ambiguous half range, a lost response, stale-generation feedback and callback reentry. Stream progress stops at its credit limit |
| R04 | Routing uses the destination, admitted path and hop lifetime. Cross-domain gateways require explicit authorization | Allow local delivery on the last hop. Refuse another forward with zero remaining hops. Suspend a flow if the alternate loses a required property |
| R05 | Flow admission includes the traffic envelope, interference at every hop, resources and timing assumptions | Recompute frame cost, queues, CPU and application adoption for a 100 Hz control sample. An unknown critical bound disqualifies a deadline guarantee |
| R06 | Memory, queues, transactions, reassembly, driver submissions and control-plane work each have a capacity and exhaustion outcome | Fill background quotas while retaining control and feedback capacity. Check alignment, arithmetic overflow, per-node quotas and last access after stop |
| R07 | A single owner can drive Core on bare metal, RTOS or Linux, with bounded progress on critical paths | Check work under zero budget, backpressure, continuous input and a stalled synchronous callback. A wall-clock bound also requires WCET and scheduling bounds |
| R08 | Local timeout, source age and application adoption are separate observation points. Epoch or clock changes cannot refresh an old command | Recheck at expiry equality, lost synchronization, route changes and delayed application adoption |
| R09 | Identity, authentication, authorization and cryptographic counters are independent. Endpoints can verify data across an ordinary Router | Exercise revocation, cross-domain mapping and durable counter recovery. Discovery cannot enlarge authority. Missing evidence closes the affected flow |
| R10 | Static tables can start the data plane. An optional control-plane update becomes visible as one change | Reject a deployment with duplicate addresses, inconsistent schemas or invalid quotas and retain the previous revision. A static sample still runs with discovery disabled |
| R11 | CPU, Flash, static RAM, stack and physical latency are separate results with reproducible conditions | Label software vectors, CPU simulation, board measurements and conditional analytical bounds separately. The product qualifies its safe state independently |
| R12 | The product selects a schema and representation with explicit widths, byte order, ranges, length and ownership | Compare independent known answers containing a negative value and zero bytes. Both host byte orders follow the field definitions. Oversized input is rejected without mutation |

## Fault model and evidence

A link may lose, corrupt, duplicate or reorder frames. Nodes may restart and clock synchronization may be lost. Resource exhaustion is a reportable outcome. Delivery guarantees identify the attempt limit, network residence bound, peer liveness and retained history. Side effects across power loss require a durable transaction or an idempotent business key. The product owns its motion safe state, STO and image activation policy.

M0 delivers requirements, module contracts, state tables and executable specification vectors. M1 tests encoding hypotheses against resource and frame costs. M2–M7 qualify implementations and deployments. M8 requires physical evidence identifying the board, load, observation points, clock error and application reserve. [Decisions and milestone gates](README.md)
