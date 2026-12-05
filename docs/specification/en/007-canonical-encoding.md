# 007 · Canonical representation and hop envelope

The production `xlink::codec` component reads and writes Canonical A, the layout selected in M1. It processes complete hop envelopes using caller-provided fields and storage. When an application admits the record to a flow, `xlink::endpoint_can` checks deployment bindings, generations and authorization. [Codec interface](../../../include/xlink/codec/canonical.h) · [Endpoint adapter](../../../src/bindings/can/endpoint.c) · [M1 comparison](m1-results.md)

[简体中文](../007-canonical-encoding.md)

**M0 contract.** An endpoint encodes the logical Message as an immutable PDU. A router forwards on the same-domain destination and owns the mutable hop envelope. A binding maps the entire envelope to link records and reassembles segments on that hop when needed. The endpoints own business stream offsets and commit progress. [Addressing](004-addressing.md) · [Transport](009-transport.md)

**M1 encoding baseline.** The M1 layout covers same-domain unicast SAMPLE, REQUEST and successful RESPONSE. M4 adds EVENT, ACK, STREAM and application outcomes in the same representation. It provides byte-level inputs for independent implementations using statically bound services, flows and schemas. The C decoder returns a payload view into the supplied envelope. Keep those bytes alive and stable through their last use.

## Immutable PDU

All multibyte integers are little-endian, without padding. A record with an established boundary contains `header[H] || payload[P] || crc32c_le[4]`. Check the deployment limit first and bound each subsequent read by the supplied record length.

| Byte offset | Encoding | Candidate A meaning |
| --- | --- | --- |
| 0 | u8 | Canonical A marker in the high nibble. Kind octets are `0xA1` SAMPLE, `0xA2` EVENT, `0xA3` REQUEST, `0xA4` RESPONSE, `0xA5` ACK, `0xA6` STREAM, `0xA7` GROUP_SAMPLE and `0xA8` GROUP_EVENT |
| 1 | u8 | Flags. Send zero and reject any nonzero value |
| 2 | u8 | Claimed traffic class. 0 Critical, 1 Realtime, 2 Transactional, 3 Background. Deployment checks the admitted class for the flow |
| 3 | u8 | `H`, the offset of the first payload byte, including base header and all TLVs |
| 4–5 | u16 | `P`, application payload length only, possibly zero |
| 6–7 / 8–9 | Two u16 | Source unicast node ID and a destination node ID or group ID selected by kind |
| 10–11 / 12–13 | Two u16 | Source and destination endpoint IDs |
| 14–15 | u16 | Common domain ID |
| 16 up to H | TLVs | Zero or more structurally, with required entries checked by message kind |
| Starting at H | P bytes, then 4 bytes | Payload interpreted by the application schema, followed by CRC32C |

Every address field is nonzero. Cross-domain and group destinations require their own contract and representation. The field widths allow `16 ≤ H ≤ 255` and `0 ≤ P ≤ 65535`, giving a geometric maximum of 65,794 bytes. Configure a lower PDU cap per path. The vectors use 128 bytes. On a target with 16-bit `size_t`, check `20 ≤ n ≤ max_pdu`, then `16 ≤ H ≤ n−4` and `P == n−4−H`. Trailing bytes invalidate the record. Input length is a validation operand and cannot authorize unbounded allocation.

The payload length is a u16. The standalone codec reports the complete envelope size as `size_t`, including five hop-envelope bytes. On a host able to represent the result, SAMPLE, REQUEST and successful RESPONSE can each carry a 65,535-byte payload. With just their required TLVs the complete envelopes occupy 65,582, 65,604 and 65,607 bytes respectively. `xlink_canonical_size` returns `XLINK_NO_SPACE` if the result exceeds the target's `SIZE_MAX`. The M3 CAN binding separately limits the **complete record** to 65,535 bytes. That leaves at most 65,488, 65,466 or 65,463 payload bytes, respectively. A deployment can impose a smaller channel limit. [C codec contract](../../../include/xlink/codec/canonical.h)

CRC32C covers offset zero through the last payload byte, including skipped extensions. Use reflected Castagnoli polynomial `0x82F63B78`, initial register and final XOR `0xFFFFFFFF`, processing the least significant bit first in each byte. ASCII `123456789` gives `0xE3069283`, stored as `83 92 06 e3`.

## Extensions and endpoint admission

Each entry is `tag:u8, value_bytes:u8, value[value_bytes]`. A set high bit requires the endpoint to understand the entry. The low seven bits carry its number from 1 to 127. Entries occur in strictly increasing numerical order by those seven bits, without padding. Validate the two-byte entry header and its entire value within H. Reject duplicates, out-of-order entries, number zero, a known entry with its critical bit cleared, or an incorrect known width. Skip an unknown optional entry by length. Reject an unknown critical entry at the endpoint. The available header can contain at most 119 entries.

| Tag | Little-endian value | Message kind |
| --- | --- | --- |
| `0x81` | Source Generation:u64, target Generation:u64, Sample Sequence:u32 | Required in SAMPLE and GROUP_SAMPLE |
| `0x82` | Source Generation:u64, source Message ID:u64, expected target Generation:u64 | EVENT, REQUEST, RESPONSE, ACK, STREAM and GROUP_EVENT required |
| `0x83` | Requester Generation:u64, requester Transaction ID:u64 | Required in REQUEST and RESPONSE |
| `0x84` | Outcome:u8. Zero means success. Values 1–255 are declared by the service | RESPONSE required |
| `0x85` | Referenced Message ID:u64, Stage:u8 (`1` RECEIVED, `2` DELIVERED) | ACK required |
| `0x86` | Stream ID:u64, Offset:u32, Limit:u32, Operation:u8 | STREAM required |

For each kind accept only the known entries shown for it. Both generations must be nonzero and match their active bindings. The transaction generation equals the source generation in a request and the target generation in a response. The responder supplies its own message identity. Before completion the initiator checks the reversed addresses and generations and matches the transaction key against live state. A retry retains the logical identity. Resealing a protected message requires a fresh independent security counter. [Messaging](005-message-semantics.md) · [Identity](006-identity.md)

The endpoint admits delivery after validating structure, CRC, capabilities, identities, access policy and freshness. Rejection cannot create a transaction, advance a SAMPLE cursor or call a service. Clear Canonical A detects accidental corruption with CRC. Authorization depends on trusted deployment. A Flow that requires end-to-end protection uses the D2 security envelope below. The static SAMPLE benchmark admits this chapter's four-byte schema. The research RPC binds `0101/0050 → 0102/0051`, with two-byte requests and successful replies, Transactional class and reversed direction on return. Reject an unregistered endpoint, wrong class, ambiguous schema or length outside the schema. [Security](014-security-model.md)

## M4 delivery fields

An EVENT uses only the Message TLV. An ACK carries no payload and has its own Message ID in addition to the original event's referenced ID. RESPONSE uses the service's application outcome byte. The M3 runtime adapter serves the successful response contract. The M4 messaging path implements all outcomes.

| STREAM op | Offset | Limit | Payload |
| --- | --- | --- | --- |
| 1 · OPEN | Verified resume offset | Object length | Empty |
| 2 · DATA | First byte of this chunk | 0 | Nonempty |
| 3 · ACK | Next contiguous byte | Absolute granted right edge | Empty |
| 4 · FIN | Object length | 0 | Empty |
| 5 · FIN_ACK | Object length | 0 | Empty |
| 6 · ABORT | 0 | 0 | Empty |
| 7 · PROBE | 0 | 0 | Empty |

Codec validation covers representation and field geometry. Deployment-specific credit, authorization, generation and retry checks occur at the receiving messaging endpoint. The M4 examples use the same endpoint contract for local records and decoded CAN envelopes. With the required TLVs, EVENT uses 51 B plus payload, ACK uses 62 B and STREAM uses 70 B plus DATA bytes. [M4 state machines and admission](m4-delivery.md)

The public C record gains an outcome and stream operation byte. On AVR, `sizeof(xlink_canonical_record_t)` grows from 57 to 58 bytes. Recompile C consumers against the SDK headers they link with. The fixed M1 wire records still compare byte for byte.

## M5 group destinations

`0xA7` GROUP_SAMPLE reuses the Sample TLV and interprets the target generation as the group deployment generation. `0xA8` GROUP_EVENT reuses the Message TLV. Both interpret the destination as a group ID, with a namespace separate from Node IDs. With the required TLVs the full envelopes use 47 or 51 bytes respectively, plus application payload. Static group flows control destination, ingress, group generation and duplicate history. GROUP_EVENT uses best-effort delivery. [Group forwarding and resources](m5-network.md)

## M6 security envelopes

The hop byte precedes `scope:u8 || association:u32 LE || counter:u64 LE`. The visible Canonical header, encrypted payload and inner CRC, 16-byte tag and outer CRC32C follow. This adds 29 B to the corresponding clear envelope. Scope `0xD1` protects one hop and `0xD2` protects end to end. Both authenticate the security descriptor and visible header as associated data. D1 appends the hop byte to that data. The 12-byte nonce concatenates the configured u32 prefix and u64 counter in little-endian order.

Optional TLV `0x07` carries twelve source-time bytes consisting of a nonzero u32 clock epoch and u64 reading in µs. The security association supplies the bound clock domain. The receiver validates the extension geometry and epoch, and the tag covers its bytes. A four-byte SAMPLE with source time occupies 94 B. The historical M1 timestamp number remains discoverable in the fixed research vectors. [Route-visible envelope API](../../../include/xlink/codec/protected.h) · [Protected deployment and tests](m6-assurance.md)

A D2 forwarding node retains the security descriptor, visible header, ciphertext and tag. The destination verifies the tag. A security endpoint terminates D1. A route requiring end-to-end protection admits D2 on its bound Flow and rejects a clear record on that Flow.

## Router mutation boundary

The hop record is `remaining_hops:u8 || immutable_pdu || outer_crc32c_le:u32`. The outer CRC covers the first two parts. The PDU retains its own CRC. The record cap is the configured PDU cap plus five bytes, with checked addition at configuration. `xlink_canonical_inspect` checks inner and outer lengths, checksums, the routable base and TLV boundaries. After selecting an egress, the router calls `xlink_canonical_forward` on its own byte-identical copy of the checked input. It preserves end-to-end extensions it need not interpret, including an unknown entry marked critical for its destination.

- A local destination permits allowance zero and still performs all endpoint checks.
- Drop and account for a nonlocal packet with zero allowance. Otherwise decrement once and recompute the outer CRC. Backpressure retries of the same forwarding operation reuse the already decremented envelope.
- At a trust-domain translation a gateway terminates the original operation and initiates a separately authorized one. The binding must meet the actual per-hop integrity and confidentiality requirements. Link retransmission, segmentation and CRC confer no publisher authorization.

## Reproducible sample

In domain 1, `0101/0040 → 0102/0041` (hexadecimal node/endpoint pairs), generations 7→9, sequence `0x01020304`. The static schema supplies linear velocity −123 mm/s and angular velocity +45 mrad/s. This 46-byte SAMPLE contains a 16-byte base, 22-byte Sample TLV, four payload bytes and four CRC bytes.

```text
a1 00 01 26 04 00 01 01 02 01 40 00 41 00 01 00
81 14 07 00 00 00 00 00 00 00 09 00 00 00 00 00 00 00 04 03 02 01
85 ff 2d 00
81 aa 86 f3
```

The envelope with allowance 1 ends in `0a 0a e3 22`. After one router the allowance is zero and the outer check is `56 0d eb 6d`, with identical intervening 46 bytes. A second pair exchanges a two-byte request and a two-byte response in 66-byte and 69-byte PDUs. Requester transaction ID is 64. Request and response message IDs are 32 and 136 respectively.

An installed application can request just the codec. Here `capture` is an existing CMake application target.

```cmake
find_package(XLink 3 CONFIG REQUIRED COMPONENTS codec)
target_link_libraries(capture PRIVATE xlink::codec)
```

Run `python3 tests/vectors/check_encoding.py`. The encoding checker returns a reconstructed logical descriptor. The [messaging](005-message-semantics.md) and [time](013-time-model.md) contracts verify pending-operation matching, age checks and final endpoint use. Literal vectors cover damaged checksums on either layer, a truncated TLV with a valid CRC, transparent forwarding and endpoint refusal of an unknown critical entry, obsolete generations and response correlation. M1 compared layouts and target costs. M3 uses the same records to check single-hop delivery and the standalone production codec. [Known-answer vectors](../../../tests/vectors/encoding.json) · [Compact and Local](008-compact-encoding.md)
