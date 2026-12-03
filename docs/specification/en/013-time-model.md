# 013 · Time domains, message age and expiry

The local owner detects timeouts. Source age runs from application sampling to actual product use. The configuration must identify the start event, decision point, clock domain and error bound. The reference runtime uses milliseconds. Convert to the new logical units in the conservative direction. The sampler records the generation instant. Retries and forwarding preserve that instant.

## Clock records and capabilities

Local time is monotonic elapsed time in integer µs, with u64 as the reference representation. A cross-clock stamp carries `(time_domain, clock_epoch, reading)`. A compact encoding can recover the domain and epoch from trusted configuration. A mapping record holds its validity interval, conversion parameters, error bound, maximum drift and update instant. The executor observes an atomic snapshot. Direct comparisons require the same valid domain and epoch. A device restart, clock reset and network resynchronization each update the state to which they apply.

| Capability | Available contract | Required evidence |
| --- | --- | --- |
| T0 | Best-effort operation without timing requirements | Static configuration or an explicit event suffices to terminate the operation. Resources requiring timed reclamation need a clock. |
| T1 | Local timeouts, queue residence, watchdog | Bounded tick interval and precision. A shared monotonic domain supports age checks for local samples. Across devices the receiving clock alone measures elapsed local time since arrival. |
| T2 | Source-age bound on a fixed path | Maximum residence from the real sampling event to the receipt anchor, trusted source and binding generation, bounded errors, retries and buffer lifetime, plus an upper bound on local elapsed time after the anchor. |
| T3 | Mapped source time and cross-device age | Clock-domain relationship, valid epoch, binding between the source stamp and message identity, synchronization error and drift bound. |
| T4 | Admitted send or apply windows | T3 evidence, bounded start/stop latency, guards, reservation conflict checks and gate timing that the device can enforce. |

T2 can combine a static Compact binding with bounded transport. T3 can check age on arrival over a variable-delay path. A deadline commitment for that flow requires its own evidence. For T4 the usable window must accommodate the longest permitted record, and guards must cover clock uncertainty, driver and gate jitter. The clock service supplies mappings and quality. The product defines its response to loss of validity. [Admission](010-qos.md) · [Identity and security](014-security-model.md)

Consider a validated T4 reservation 500 µs wide. At each edge the relative clock error totals 10 µs, gate jitter is 20 µs and driver jitter is 15 µs. A 45 µs guard at each end leaves 410 µs for a 160 µs record. Under the same conditions a 240 µs window offers only 150 µs, so admission refuses that reservation. A record may exactly fill the usable window. Its application must still meet its own strict deadline. Stop opening dependent windows when the mapping becomes invalid.

## Decision rules

M6's `xlink::time` implements time evidence for T1 through T4 with integer intervals. The caller supplies trusted observations, epochs and drift bounds and owns sampling, calibration exchange and gate actuation. The authenticated adoption path recovers the source clock domain from the security binding and checks policy and freshness at use. [Public time interface](../../../include/xlink/time/clock.h) · [M6 deployment](m6-assurance.md)

**Local and T2.** Select a recorded receipt anchor such as destination endpoint acceptance. Let `P` bound residence from generation to the anchor in µs, including source queues, transport, any applicable feedback policy, routing and destination waits before the anchor. Let `E_local` upper-bound local elapsed time since that anchor, including timer quantization and drift. Then `age_upper = P + E_local`. If the anchor is physical frame arrival, charge decoding, queueing and the application wait to `E_local`. Count each interval once. An unbounded source cache or a controller that can release old frames after restart invalidates P. Increasing sequence numbers cannot supply that evidence.

**T3 and T4.** Map the source sample into the comparison domain, obtaining estimate S and error eS, and obtain estimate N and error eN at use. Include synchronization, path asymmetry, quantization and drift since the last valid synchronization in the relative-error bound. The age interval is `[N − S − (eN + eS), N − S + (eN + eS)]`. A negative upper bound contradicts causal order and is refused. If the interval straddles zero and causal binding is trusted, clamp the lower bound to zero and still use the upper bound for admission. A flow that requires proof that the source time never lies ahead must also reject a straddling interval.

**Strict endpoints.** Valid source age is in `[0, L)`. Completion deadlines also use a half-open interval. A sample cannot be promised for timely use if its age upper bound equals L, the decision instant reaches its local deadline, or `age_upper + remaining_worst_us >= L` at admission. To compare two uncertain absolute times require the completion upper bound to precede the deadline lower bound. D and L may use the smaller limit when their start and end events coincide. Publish a sample and advance its accepted sequence only after freshness checks pass. [SAMPLE and completion semantics](005-message-semantics.md)

Preserve the source origin and apply the relevant checks at generation, submission, frame selection, receive and final use. A physical send in progress can drain under the driver contract. The receiver must still reject obsolete controls. Measure the watchdog from the last **qualified new sample**. Replays, expired values and duplicate notifications cannot postpone fault detection.

## Loss of synchronization, wrap and resources

A mapping moves from unavailable to validated and may then enter holdover. During holdover, add the drift bound multiplied by time since lock loss to the original uncertainty. Continue only within the validity interval and the remaining error budget. Lock loss without bounded holdover, clock rollback, a change of mapping epoch or arithmetic overflow invalidates affected commitments. Stop accepting or applying control that depends on the stale mapping. Restoration requires readmission. Independent monotonic T1 timeouts continue.

Restricted implementations may use 16- or 32-bit counters. For an n-bit counter let `d=(now−then) mod 2^n`. The caller must prove that the actual interval between observations is below the half range `2^(n−1)` ticks to exclude multiple wraps. Convert only with this proof and d below the half range. Exactly half a range, an unknown observation interval or an indistinguishable reset returns unknown time. On a 16-bit counter `0xfffc` to `0x0003` is 7 ticks. Zero to `0x8000` reaches the boundary. Poll within the half range or use a wider counter.

T1 needs the local time base and configured timers. T2 holds a residence bound per admitted path. A constrained node can keep constants in read-only configuration and retain only the receipt anchor of its current pending sample. For T3/T4 budget one mapping slot per active domain and epoch plus bounded timestamp/deadline metadata per active flow. Refuse a new contract when mapping or timer slots are exhausted. A mapping with active users retains its slot. A deployment supporting a transition with concurrently active mapping epochs must budget each epoch explicitly.

The executable checks cover unknown remote age at T1, T2 with and without residence evidence, T3 expiry under uncertainty, lost lock, a future stamp and narrow-clock wrap and half range. Run `python3 docs/specification/vectors/check_budgets.py`. M8 captures sampling, bus, receipt and use on a common acquisition clock and retains clock offsets, load and lock-loss conditions. [Budget vectors](../vectors/budgets.json)

[中文](../013-time-model.md)
