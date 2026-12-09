# XLink diagnostics exchange

The optional diagnostics component records metadata in an owner-local fixed ring. Products place OBSERVED at the physical observer, RECEIVED at the endpoint, ADOPTED after final authorization and freshness checks, and COMPLETED at the transaction owner. Assign the producing node activation and monotonic clock domain when allocating the ring. Interrupts wake the owner. The producer performs one bounded copy and a saturated loss count when the ring is full.

## Export

Take SHA-256 over the exact compiler-produced `manifest.json`. Pause this ring's consumption while the owner calls `xlink_trace_encode_header` for a selected count, then drains that many events in order with `xlink_trace_read` and `xlink_trace_encode_event`. The application owns storage and the writer. Encode on a separate queue of copies when serialization needs independent scheduling.

| Header offset | Width | Value |
| --- | --- | --- |
| 0 | 8 | ASCII `XLTR`, format `1`, header bytes `80`, LE record bytes `72` |
| 8 | 32 | SHA-256 of exact manifest bytes |
| 40 | 8 | Producer node generation |
| 48 | 8 | Producer domain, node, clock domain and two reserved zero bytes |
| 56 | 16 | Captured and dropped counters as two `u64` values |
| 72 | 8 | High-water depth and pending depth as two `u16` values, exported count as `u32` |

| Record offset | Width | Value |
| --- | --- | --- |
| 0 | 48 | Timestamp in microseconds, link generation, message serial, correlation ID, source generation, target generation as six `u64` values |
| 48 | 8 | Flow ID and numeric detail as two `u32` values |
| 56 | 14 | Source domain, node and endpoint, target domain, node and endpoint, link ID as seven `u16` values |
| 70 | 2 | Evidence stage and record kind |

All integers use little endian. The producer may assign detail codes to faults and resource observations. Those codes contain status or counters. Leave application data, raw frames, credentials and keys in their original authorized collection channels.

## Inspect and relate to Studio

```sh
python3 tools/diagnostics/xlink_trace.py build/generated/manifest.json capture.xltr --output trace-view.json
python3 tools/diagnostics/xlink_trace.py build/generated/manifest.json capture.xltr --studio-cli /path/to/xlink-cli --output trace-view.json
```

The view has `schema` set to `xlink.trace-view` and `format` set to `1`. It carries the manifest SHA, immutable producer activation and clock domain, ring counters and plain event rows. Each row preserves its reported stage, native timestamp and original Flow/link generations. A deployment match checks endpoints, the record kind and link binding. `recorded_final_use` indicates that a matching ADOPTED row came from the expected consumer activation. Establish acquisition trust and cross-clock mapping independently before signing timing conclusions.

The optional command validates the hardware-facing `studio.json` with the installed Studio CLI and records its project result in the same view. The SDK trace view is a separate metadata input for consumers using the manifest. The current Studio CLI continues to consume its generated CAN project. The trace format supports non-CAN links and local Flow evidence as well.
