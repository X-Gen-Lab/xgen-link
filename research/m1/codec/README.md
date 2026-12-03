# Candidate A interoperability

From the repository root, use a C11 compiler and Python 3.10 or later on Linux.

```sh
python3 research/m1/codec/check.py
python3 research/m1/codec/check.py --json
```

The second command emits every immutable PDU and its one-hop envelope as hex, the payload and encoded sizes in bytes, and the number of frames on each CAN binding. Set `CC` to use another native C compiler. Both commands compile into temporary storage. The admitted deployment size is 512 B. The original M0 corpus retains its own 128 B limit.

The C peer implements a caller-bounded Canonical encoder, an endpoint reader, an opaque forwarding reader, a Compact CAN reader and writer, and comparison of admitted RPC transaction identities. The encoder takes a local descriptor and a directed static binding. The reader returns a view that borrows the supplied record. Rejection preserves caller outputs. Domain, addresses, class, generation, required TLVs, capabilities and schema length participate in admission. Flow and schema IDs come from the installed binding. The manifest owner verifies a unique binding and sole Compact publisher before activation. The runtime owns final authorization, age checks, queue admission and the cursor update. The Local comparison uses typed business data from the deployment and holds no encoded bytes.

All 52 literal M0 encoding, Compact and forwarding inputs run through the C peer. For six flows the Python writer produces bytes for C, and the independent Python reader consumes the C writer's output. The original Python reader covers the velocity sample and RPC pair. An additional Python SAMPLE reader admits the empty, eight-byte and 256-byte schemas on their own endpoint pairs. Tests compare every logical field with the Local input, verify a forwarded PDU byte-for-byte, check the reversed RPC operation key, and observe unchanged output on rejection. Other cases exercise 64-bit operation identities, the 255-byte maximum header, and a 65,535-byte opaque payload on a host ABI that can represent the complete record.

| Workload | Payload B | PDU B | Envelope B | Classic frames | FD frames |
| --- | ---: | ---: | ---: | ---: | ---: |
| Empty SAMPLE | 0 | 42 | 47 | 12 | 1 |
| Velocity SAMPLE | 4 | 46 | 51 | 13 | 1 |
| Octets SAMPLE | 8 | 50 | 55 | 14 | 1 |
| Bulk octets SAMPLE | 256 | 298 | 303 | 76 | 6 |
| RPC request | 2 | 66 | 71 | 18 | 2 |
| Successful RPC reply | 2 | 69 | 74 | 19 | 2 |

Each envelope includes one mutable hop byte and a four-byte outer CRC. Each segment consumes four data bytes for its header, leaving four bytes per Classic frame and sixty per FD frame. Final FD padding fits the last frame. The bulk record has a statically admitted 256-byte SAMPLE schema. Its measurement counts one immutable PDU and its link segments. Stream credit and durable progress require separate contracts. The reference motion sample also occupies one 8 B Extended Classic CAN frame using its Compact binding. That binding requires a trusted deployment and sufficient time evidence for the application.

The target probe in [mcu.c](mcu.c) processes the same two samples using each representation. Each positive receive is followed by a rejected receive that preserves the last descriptor. The simulator can bracket `m1_decode_trial` to measure the first successful decode. Target results include the linked probe and are reproducible through the [memory experiment](../memory/).

[Workload inputs and fixed checksums](workloads.json) · [M0 vectors](../../../docs/specification/vectors/encoding.json) · [Independent Python reader](../../../docs/specification/vectors/check_encoding.py)
