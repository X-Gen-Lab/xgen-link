# CAN binding experiments

Run `python3 tests/research/m1/transport/check.py` from the checkout. The independent expected inputs and observations are in [vectors.json](vectors.json). The receiver also consumes literal M0 packets, including the 51-byte hop envelope, then compares the delivered record byte for byte. All time in these experiments is integer simulated microseconds.

## Single-hop segments

Select the four-byte segment header for the general M3 prototype. A competing three-byte header saves two Classic CAN frames on the 51-byte sample. Its total and offset fields overflow at 256 bytes. The selected layout carries records of 1–65,535 bytes. Each deployment still sets a smaller limit per lane. For a five-byte outer envelope the largest representable inner PDU is 65,530 bytes.

| Byte | Binding meaning |
| --- | --- |
| 0 | Bit 0 marks the first segment and bit 1 the last. Both may be set. Other bits are zero. |
| 1 | Consecutive modulo-256 transfer ID within the installed lane and generation. |
| 2–3 | Little-endian total record length on the first segment, or byte offset on later segments. The short experiment uses only byte 2. |
| Following bytes | Next record bytes. Non-final segments fill the configured data area. Final CAN FD segments use the smallest legal DLC and zero-valued padding. The receiver checks the flags, geometry, DLC and padding. |

The input includes the entire hop envelope. Frames carry up to 4 record bytes on Classic CAN and 60 on CAN FD. The short field changes these to 5 and 61. Both ends have the same static field width, frame format, MTU and manifest. The normalized driver input to the segmenter consists of an interface, authorized extended data-frame ID and the data area. A prior driver format check excludes RTR, error and wrong-format frames. A trusted assignment maps the ID to a neighbouring sender, channel and binding generation. The transfer ID distinguishes records within that lane. The physical data-frame ID alone provides no sender authentication.

| Record with hop envelope | Four-byte header, Classic frames / DLC bytes | Three-byte header, Classic frames / DLC bytes | Four-byte header, FD frames / DLC bytes | Three-byte header, FD frames / DLC bytes |
| --- | ---: | ---: | ---: | ---: |
| 51 B SAMPLE | 13 / 103 | 11 / 84 | 1 / 64 | 1 / 64 |
| 71 B REQUEST | 18 / 143 | 15 / 116 | 2 / 80 | 2 / 80 |
| 74 B RESPONSE | 19 / 150 | 15 / 119 | 2 / 84 | 2 / 80 |

DLC bytes count the physical data area, including padding. Arbitration, control bits, CRC, interframe spacing, stuffing and bit-rate switching require a separate bus-time model. An empty business payload still has a nonempty network record. Compact CAN uses its own single data frame.

An accepted TX record gets the next transfer ID. The scheduler chooses again at every copied frame; a busy mailbox leaves the cursor and bytes unchanged. RX appends in order in a lane's only slot. An identical prefix replay preserves the original deadline. Conflicting or missing ranges abort that record. A complete record passes the supplied integrity check before the upper consumer can accept it. If the consumer is busy, the slot retains the record until the original deadline. Expiry wins at equality. After release a duplicate first segment cannot restart the same transfer. A whole-record retry uses the next transfer ID; its logical message identity remains the endpoint's responsibility.

Each active lane keeps a watermark even after its slot is freed. The manifest must prove `B + ceil(r × (reference silence + old-frame residence)) ≤ W < 128` for the 8-bit transfer ID. Rate shaping and elapsed time evidence belong to deployment. The test lanes budget 1,000 starts/s, a burst of one, 100 ms of reference silence and 12 ms of residence, giving 113 advances against W=127. A longer interruption requires trusted resynchronization. On reuse of an implicit generation, both ends stop admissions, drain driver and bridge queues, wait the proved residence from the last possible release and confirm the new mapping. An old frame with identical wire bytes is indistinguishable if that barrier is skipped.

## Scheduling and occupancy

A 74-byte RPC response starts at time zero. After one frame, a higher-priority 51-byte canonical sample becomes ready. A copied mailbox allows one frame per boundary. All frames use a 160 µs budget on Classic CAN. Both records expire at 10,000 µs on TX; each RX assembly has its own 10,000 µs lifetime from the first frame. The experiment uses one sender interface, known ready times and no other traffic, errors, retransmissions or driver gaps.

| Observation | One context | Two contexts |
| --- | ---: | ---: |
| Frame order | A × 19, B × 13 | A, B × 13, A × 18 |
| Control completion from its own release | 4,960 µs | 2,080 µs |
| TX-held record bytes / peak descriptors | 74 / 1 | 125 / 2 |
| RX reservation by declared length / peak descriptors | 74 B / 1 | 125 B / 2 |
| Peak bytes actually appended on RX | 74 B | 74 B |
| Fixed 80-byte buffers needed for the RX payloads | 80 B | 160 B |

The single-context sender leaves the 51-byte sample with the caller until it can accept it. On RX, an active record also needs a transfer ID, total length, next offset, deadline and occupancy state. A lane retains a last-start ID, valid state and reference time. TX holds a reference to its record until the driver copies the last frame. Fixed state, alignment, driver buffers and stack are additional to the table. The Python counters measure records and data in the protocol model. The companion target-layout experiment supplies compiled MCU resource measurements. Bus-load admission and hardware FIFO depth must be established for a target before using a bound in a product.

## Compact allocation and serial width

Select the 29-bit extended static allocation for the 4-byte control sample on the trusted Classic CAN reference link. Three high bits select arbitration priority; the low 26 identify the mapping. An 11-bit alternative with the same eight priority levels has eight remaining key bits. The experiment admits 257 distinct extended mappings on one interface and rejects the 257th standard mapping. The limits before deployment reservations are 67,108,864 and 256 distinct keys per bus. A key cannot be reused by another active publisher even at a different priority. The install also checks the manifest of other bus owners, including segment IDs. Separate interfaces may reuse keys.

For the M0 mapping, priority 2 and key `0x123` produce `0x08000123`. A standard data frame with base ID `0x200` wins arbitration over that extended ID. A different source transmitting the same wire ID cannot be identified by the receiver, so the trustworthy bus and verified sender configuration are conditions of admission. A wrong priority, unsupported frame format or unproved time/security contract rejects the Compact input or deployment.

The selected 32-bit SAMPLE sequence and 4-byte value fit one 8-byte Classic frame. The short alternative uses 6 data bytes and the same frame count. Bounds below include a burst of one and round up partial samples. Rebinding guards both ends' generations. Admission failures, including an expired sample, cannot move the watermark.

| Maximum rate, observation interruption and old-frame residence | Maximum advance | u16 | u32 |
| --- | ---: | --- | --- |
| 100 Hz, 10 s + 200 ms | 1,021 | Admit | Admit |
| 1 kHz, 32.666 s + 100 ms | 32,767 | Admit | Admit |
| 1 kHz, 32.666001 s + 100 ms | 32,768 | Reject | Admit |
| 1 kHz, 40 s + 100 ms | 40,101 | Reject | Admit |

The two widths share the same modulo ordering, strict half-range test and maximum accepted advance. Unknown residence, an ambiguous half range and observation gaps beyond the proof require rejection or trusted resynchronization as specified in [M0 identity](../../../../docs/specification/en/006-identity.md). The table covers reference operating envelopes; high-rate or long-disconnected links need their own bounds.
