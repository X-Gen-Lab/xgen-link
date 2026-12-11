# Fabric trace exchange

The optional `xlink::fabric_evidence` component wraps the existing bounded
SDK trace ring. Provide a trace slot and one annotation for each pending
record. Bytes reserved are `sizeof(xlink_fabric_evidence_t) + capacity *
(sizeof(xlink_trace_event_t) + sizeof(xlink_fabric_evidence_annotation_t))`.
This diagnostic budget belongs to its producer. Emission uses memory operations
to copy metadata and reports full-ring loss with
`XLINK_NO_SPACE`. Collect and serialize from the same owner or give an
independent exporter its own bounded staging storage.

A statically provisioned producer ID, device boot incarnation and execution
domain generation identify one sequence stream. Allocate these identities
from the product's trusted acquisition context. Refresh the incarnation or
domain generation before resetting that stream's sequence. Provision a
separate stream per role when an execution domain owns several diagnostics
boundaries.

| Producer | Work evidence |
| --- | --- |
| Driver | Observed, submitted to driver, driver completed |
| Runtime | Admitted, received |
| Application | Adopted at the actual target after freshness and authority checks, completed at the target after a business result. Use the reverse Flow as the target when the requester consumes the reply. |

Any producer can record expiration, drops, state, faults and resource peaks. Resource
peaks address pool IDs in that producer's namespace. Select the units and
capacity in the product's resource budget. Detail for a state or fault event
is a product-owned numeric code. Application data and credentials stay in
their authorized channels.

## Export and inspect

Bind the producer to SHA-256 of the exact format 3 manifest and executing
firmware. From the owner, call `xlink_fabric_evidence_encode_header` for
a known count, then call `xlink_fabric_evidence_read` that many times before
emitting or reading elsewhere. Write the header followed by the returned
record bytes. Each export becomes one `.xlfx` acquisition file. On interruption
the collector may archive a partial acquisition; each referenced file must
itself match its header, records and digest.

Assign file digests, expected producer identities and optional clock maps in
the acquisition document. The operator or
trusted acquisition system attests these bindings. The reference consumer
checks consistency against the acquisition and compiled artifacts.
Clock offsets are conservative lower and upper bounds to the named
reference during the half-open validity window. Use the same reference
identity only for graphs of the same clock incarnation. Leave the map absent
if its scope or error is unknown. List a producer and leave its captures
empty if no trace from that producer could be acquired.
[Acquisition schema](fabric-acquisition.schema.json)

```sh
python3 tools/diagnostics/fabric_trace.py \
  build/generated/manifest.json capture/acquisition.json \
  --output capture/studio-trace.json
```

The consumer binds `system-ir.json` and `reports/topology.json` to the manifest.
The field `matches_deployment` checks planned Flow endpoints, generations,
kind and allowed link bindings. It includes both the primary and admitted
backup plans. Captures from other generations can remain available as
observations. Recognizing one as a matched binding requires current plan
evidence.
`recorded_final_use` and `recorded_business_completion` identify matching
records acquired from the target application. They remain reported facts
within the acquisition's scope.

Studio reads the `xlink.fabric-trace-view` format `1` JSON output with exact
manifest and System IR digests, producer identities and cumulative counters.
Events are presented in stable identifier order for browsing. Use
`predecessor_status` and explicit predecessor IDs for causal order. The
consumer checks same-record edges and paired feedback to the originating
record. A predecessor outside the acquisition stays missing. Within one
producer the latency uses its local monotonic clock. A cross-producer
latency requires two applicable maps to the same reference, and is an
interval. Other cross-producer durations are null. Read identities, counters
and timestamps as exact unsigned integers and clock offsets as exact signed
integers. The largest fields use 64 bits.

Missing files from expected producers, unexported events and ring loss
appear through `capture_incomplete` and counters. Evidence scope covers the
reported capture interval.

## Binary format 1

All numbers are fixed-width little-endian. The 140-byte header and 112-byte
records are independent of the target ABI.

| Header offsets | Bytes | Meaning |
| --- | --- | --- |
| 0, 4, 5, 6 | 4, 1, 1, 2 | ASCII XLFX, version, header bytes, record bytes |
| 8, 40 | 32 each | Manifest SHA-256, firmware SHA-256 |
| 72, 80, 88 | 8 each | Device boot incarnation, domain generation, producer node generation |
| 96 | 4 | Producer ID |
| 100, 102, 104 | 2 each | Logical domain, node and producer clock domain |
| 106, 107 | 1 each | Role (driver 1, runtime 2, application 3) and a zero byte |
| 108, 116, 124 | 8 each | Cumulative captured, dropped and attempted counts |
| 132, 134, 136, 138 | 2 each | High-water depth, pending depth, exported record count, ring capacity |

| Record offsets | Bytes | Meaning |
| --- | --- | --- |
| 0 | 72 | SDK trace record layout. Stage adds 9 = submitted, 10 = driver completed, 11 = resource peak, 12 = faulted |
| 72 | 8 | This event's sequence, including gaps for dropped attempts |
| 80, 84 | 4 each | Predecessor producer ID and four reserved zero bytes |
| 88, 96, 104 | 8 each | Predecessor boot incarnation, domain generation and sequence. All four predecessor fields are zero when absent. |

See the [SDK 4 record layout](README.md#export) and [中文](fabric-trace.zh.md).
