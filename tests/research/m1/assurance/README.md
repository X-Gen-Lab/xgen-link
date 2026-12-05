# Directional protection and clock evidence

Run the experiment from the repository root with Python 3.10+ and the existing Python security extra. The gate reads the M0 motion binding and literal PDU, exchanges protected records, exercises nonce recovery and replay, and checks four-timestamp clocks against fixed and generated inputs. It uses synthetic public keys. The reference run used `cryptography` 50.0.0 with its OpenSSL 4.0.1 provider. The five packet paths and one timestamped packet in the fixture were calculated separately using libsodium 1.0.18. An additional standard known answer checks the cipher independently of the record layout. [Inputs and expected outputs](vectors.json) · [RFC 8439 §2.8.2](https://www.rfc-editor.org/rfc/rfc8439.html#section-2.8.2)

```sh
python3 tests/research/m1/assurance/check.py
```

## Three records for the same logical sample

All three carry the same 4 B velocity sample, endpoints, generations and sequence. Each result below includes one hop-count byte and the four-byte outer CRC32C. The 128 B cap applies to a complete single-hop record before link segmentation.

| Record | Bytes per hop | Space left at 128 B | Geometric payload ceiling with this header | What the receiver establishes |
| --- | ---: | ---: | ---: | --- |
| Clear Canonical A | 51 | 77 | 81 B | Static endpoint binding over an explicitly trusted link |
| Hop ChaCha20-Poly1305 | 80 | 48 | 52 B | Identity of the configured adjacent sender and integrity of this hop count |
| End-to-end ChaCha20-Poly1305 | 80 | 48 | 52 B | Identity of the configured original endpoint and confidentiality of its payload across relays |
| End-to-end with a source clock epoch and stamp | 94 | 34 | 38 B | The same source also binds its sampling time to this message |

The tested Schema accepts exactly four payload bytes. The geometric ceiling shows the cost of this header for a separately admitted Schema. A deployment charging one unsegmented Classic CAN frame must select another representation. The 8 B Compact flow requires trusted isolation and its own residence evidence. [Compact and Local](../../../../docs/specification/008-compact-encoding.md)

A protected body starts with a one-byte research scope (`d1` hop or `d2` endpoint), u32 association ID and u64 counter. It then carries the visible Canonical header, the encrypted application data and inner CRC, and the 16 B tag. Integers are little-endian. The 12 B nonce concatenates a statically provisioned u32 prefix and the u64 counter. Associated data contains the complete descriptor and visible header. Hop scope appends the outer hop count to associated data. A trusted next-hop relay opens the record, decrements the count, then seals under its independently provisioned outgoing direction. Endpoint scope allows the relay to validate routing structure and outer CRC, decrement once and keep all protected bytes identical. Mutable hop counts need separate link protection when their authenticity is required. A protected payload still exposes routing metadata.

**Decision.** Admit the least costly representation that provides the exact evidence required by the Flow. The experiment admits trusted clear, hop-authenticated, or endpoint-authenticated SAMPLE under distinct policies. A requirement for both authenticated scopes needs a separately qualified composition. An endpoint association binds one actual key, nonce prefix, direction, authorized endpoint pair, Schema and both current generations. A name or new key ID alone cannot change a nonce domain. The pure inbound verifier checks lengths, tag and binding before committing its replay bitmap. Business dispatch receives only a successful return. The fixtures repair the outer CRC after changing protected fields, exercise a valid tag for an unregistered endpoint or retired generation, and check that a failed submission or duplicate cannot publish a sample.

## Nonce lifetime and cost

One executor owns each actual key/prefix issuer. Each durable write raises the exclusive u64 upper bound before any counter from its range can be used. The all-ones counter remains unissued so the bound always fits. Reset discards the unused lease, and a submission failure after issue burns the counter. For 100 messages at 100 Hz, starting with an empty lease and no reset, the model counted these logical durable commits.

| Lease size | Commits in this run | Persisted exclusive end | Maximum counters lost immediately after a commit |
| ---: | ---: | ---: | ---: |
| 1 | 100 | 100 | 1 |
| 8 | 13 | 104 | 8 |
| 64 | 2 | 128 | 64 |
| 256 | 1 | 256 | 256 |

For a contract of at most two commits per 100 sends from cold start and at most 64 counters abandoned on a failed reservation, select the 64-counter candidate. In steady operation at 100 Hz it averages 100/64 reservations per second. Choose a different lease when a product changes the write or recovery budget. One logical durable commit can require multiple physical flash operations. Physical endurance and interrupted writes depend on the storage provider.

A minimal tightly packed direction with W=8 charges 16 B of volatile TX counters and 8 B of durable TX high-water state. RX charges two u64 bounds (floor and high), one bitmap byte and one byte of validity, totalling 18 B of logical volatile state. Configuration additionally supplies 32 B of key material or a handle, 4 B each for prefix and association ID, and 1 B of scope. The record carries the tag. Provider workspace, RX/TX buffers, durable-record redundancy, binding metadata, alignment and temporary Python objects have separate costs. These field counts describe the research representation. MCU allocation and crypto timing require the chosen provider.

Power cuts immediately before and after the modeled atomic commit yield respectively the old and new durable high-water values. Neither case emits ciphertext from an unconfirmed interval. An exhausted counter or untrusted store closes sending. On receive reboot, ingress starts closed. The recovery experiment quiesces all prior issuers, obtains a trusted floor equal to their durable limit, then starts a new issuer there. Old records below the floor are rejected. This choice requires an authenticated recovery authority that excludes concurrent use of abandoned ranges. A product unable to establish that floor must keep ingress closed or establish an independent key domain. [M0 security contract](../../../../docs/specification/014-security-model.md)

## Four clock stamps and a 5 ms control deadline

Let `t1, t4` be request transmit and response receive on the source clock and `t2, t3` request receive and response transmit on the destination clock. Both clocks are monotonic. The offset converts source to destination. For the fixed capture `[10000, 12800, 12820, 11020]` µs, true offset is +2,000 µs, forward transit is 800 µs, processing 20 µs and reverse transit 200 µs. Every time claim relies on a valid epoch and a conservative bound on timestamp precision and relative drift.

| Evidence | Offset interval | Age interval at destination 26,850 µs for source stamp 20,000 µs | Before 5,000 µs |
| --- | --- | --- | --- |
| Nonnegative transit and round-trip observation | [1,800, 2,800] µs | [4,050, 5,050] µs | Reject |
| Independently qualified forward [700,900], reverse [100,300] µs | [1,900, 2,100] µs | [4,750, 4,950] µs | Accept |

The first interval is `[t3−t4, t2−t1]`. The directed interval intersects `[t2−t1−fmax, t2−t1−fmin]` with `[t3−t4+rmin, t3−t4+rmax]`. Both expand by the declared pair error. An empty intersection invalidates the calibration. At destination 27,100 µs the true age is 5,100 µs. A midpoint-only estimate gives 4,800 µs and would admit the expired sample. The two bounded methods reject it. An independent forward model covers 441 delay pairs, three timestamp-error combinations and both estimators, totalling 2,646 interval-containment checks.

**Decision.** Use T2 on an admitted fixed path when a source-to-anchor bound and local elapsed-time proof cover the full sampling-to-adoption interval. The reference gives 1,380 + 1,000 = 2,380 µs. An unknown residence bound or equality at 5,000 µs closes adoption. For T3 use the round-trip interval when only causality is available and narrow it with independently established directional bounds. For protected T3 the experiment authenticates a static clock-domain binding plus a 14 B research TLV (tag 5, size 12, u32 clock epoch and u64 source µs). An endpoint requiring this evidence rejects a missing stamp, a changed authenticated header or a clock-epoch mismatch. A receiving service can still decline a valid protected sample when it reaches the age limit.

Between updates, each side of the offset interval grows by the ceiling of elapsed time times the certified relative ppm divided by 1,000,000. The holdover horizon is measured from the last accepted exchange. Both observations must lie in the active epoch and the half-open validity interval. Missing drift/holdover evidence, clock regression or an unrepresentable timestamp closes the dependent operation. All calculated ages include clock error. No RTC is assumed.

T4 additionally charges clock error, 20 µs of gate jitter and 15 µs of driver jitter at **each** edge. With the directed bounds above, each guard costs 135 µs. A nominal 500 µs reservation has 230 µs available for a 160 µs record. The RTT-only bounds give 535 µs guards and zero usable time. A 430 µs directed slot exactly fits, and a 429 µs slot is rejected. Mapping lifetime must cover the full reservation and guarded close. These figures assume one previously admitted collision-free slot, the declared clock rates, gate sequencing and bounded driver timing. Measuring oscillator drift, asymmetry, bus delay, jitter and Flash persistence belongs to target qualification. [M0 time model](../../../../docs/specification/013-time-model.md)
