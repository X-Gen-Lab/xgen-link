# Distributed System Fabric

SDK 5 extends the static SDK 4 application runtime across bounded execution
domains and known devices. Each application runtime, transport state machine,
driver and interrupt/DMA resource keeps its existing owner. Record exchange
uses the existing wire encodings and transport record contract. The compiler
resolves the graph before runtime. Independent static work can continue while
the deployment coordinator is offline.

## Objects and ownership

| Object | Identity and owner | Lifetime |
| --- | --- | --- |
| System and deployment | System name, strictly increasing revision and canonical deployment digest, issued by deployment authority | Static plan, compiled into each role and carried in evidence |
| Device | Provisioned device ID and boot incarnation, issued by a trusted platform | One boot, with recoverable incarnation where required |
| Execution domain and runtime | Domain ID in a device and generation within its boot, issued by the domain owner | Stops accepting, drains, fences, then releases provider storage |
| Node, service and endpoint | Existing node/endpoint wire identifiers and binding generation. Service and schema are static metadata | Node binding belongs to its runtime. Service layout is resolved at compile time |
| Flow, interface, link, channel and path | Stable plan IDs. Each live link binding has a provider-issued path generation | Flow activates under a current admitted path lease and compatible deployment |
| Resource pool and fault domain | Static resource and fault-domain IDs. A physical driver has one owner | Resources remain reserved until the last access is proven |
| Operation and security counter | Existing protocol operation identity and provider-issued replay counter in its security scope | Neither the retry nor the replacement path issues a new operation identity |

Revisions, boot incarnations, owner generations, node bindings, path generations,
operation identities and security counters have distinct issuers and comparison
scopes. A numeric value from one scope has no meaning in another.

## Execution and recovery

Cross-domain channels use an independent COPY by default. FIFO preserves order
and origin/deadline; a latest-value channel can replace only a record that the
consumer does not hold. A bounded try-enter provider can serialize a portable
queue when the target cannot supply lock-free atomics and can prove its
critical-section bound. Linux process channels reuse the POSIX record queue.
A coalesced wake is a hint to check the queue and its generation. Callbacks
run in their owner context with no queue lock held. Shared buffer use requires
an explicit lease, coherent storage, a matching generation and a final-access
proof. A platform lacking memory isolation can contain contract failures at
a channel boundary but offers no isolation from arbitrary memory writes.

Only an admitted activation and a live lease allow a Flow to open. Close
affected admission first, finish or settle pending work, then obtain the
provider fence and release storage. An unavailable fence quarantines the
storage. Recovery requires fresh activation identity and new admission for
resource, timing, reverse-link and trust constraints. Match shared resource
and fault-domain dependencies before treating paths as redundant. A path
change preserves absolute expiry and the reliable operation's identity.

## Admission

The compiler extends the normalized SDK 4 model. Source format 3 adds explicit
system metadata and produces manifest format 3, a canonical IR and reports
derived from it. Format 1/2 readers remain migrations at the host compiler
boundary. A report binds its bounds and evidence to one normalized graph and
records the applicable analysis conditions. Target build assertions establish
only compiled layout; ELF measurements and physical timing have separate
evidence.

Budget both steady-state and recovery, including shared memory, control and
diagnostic reserves, feedback, in-flight reliable results, configuration
journals and retained storage while fencing. Combine time as source processing,
hop service, target execution, application adoption and conservative clock
uncertainty. Link arbitration and CPU response-time models apply only to
their documented scheduling assumptions. Include non-preemptive blocking,
burst and release jitter. Decline a timed guarantee when a critical bound
or provider contract is unknown. Reject overlap of a claimed independent
backup's mandatory fault domains.

## Configuration and trust

Use one bounded plan with a known authorized coordinator, explicit
participants, an affected Flow set, base and target deployment revisions and
plan digest. Existing authorizers and target-specific durable providers
establish identity, authority and anti-rollback. A local transaction still
uses the SDK 4 management path.

Prepare, validate and reserve at each participant before closing its affected
gate. Commit is durable only after every participant reports the affected work
drained and fenced. Retry the same plan idempotently. After the durable commit,
recover and install the exact decision. Each participant verifies its installed
target identity and holds the gate shut until the coordinator verifies every
participant. Propagate activation only under the current authorized revision,
generation and plan. Reopening the base needs an authoritative abort before
commit. Lost replies, reset, unknown durable state or network partition can
leave gates closed. An unknown or unavailable persistence outcome is a
recovery state. No general consensus or autonomous repair under partition is
required. Do not enable protected work on a weaker fallback.

## Evidence and qualification

An owner-local bounded ring or collector records metadata only. Each event is
bound to the deployment, producer invocation identity, operation and local
monotonic clock. Trace loss is counted and widens the uncertainty of inferred
behavior. Only the consuming application attests adoption or business
completion; a transport completion is a separate stage. Across devices,
retain explicit causal edges and mapped clock intervals when mappings are
available. Studio consumes versioned files from the compiler and runtime;
it never opens a Flow.

| Invariants | Implementation and evidence entry points |
| --- | --- |
| INV-01, 02, 06, 07 | Record channel boundaries, owner/driver fences, queue and drain contracts |
| INV-03, 12, 13, 14, 17 | Compiler admission/resource/time reports, linked layout, evidence conditions |
| INV-04, 05, 08, 15, 16 | Generation checks, path leases, lifetime, reliable resource reservation and recovery tests |
| INV-09, 15, 16 | Authorization, decision journal and configuration network fault tests |
| INV-10 | Micro component closure and unchanged executable resource ledger |
| INV-11, 14, 17 | Evidence ownership, bounded storage and trace consumer contract tests |

Qualification binds one candidate commit, deployment and executable to its
recorded tests and builds. The required continuous soak runs for at least
259,200 wall-clock seconds. Product acceptance additionally needs actual board
captures, power/transport faults and independently measured application adoption.
See the [Chinese specification](../distributed-system-fabric.md) and
[qualification entry points](../../qualification/en/sdk4.md).
