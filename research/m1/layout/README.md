# Canonical prefix comparison

Keep **A, the 16-byte Canonical prefix**, as the general research baseline for
same-domain SAMPLE, REQUEST and successful RESPONSE. It lets a bounded receiver
reject an excessive declared length from six decoded prefix bytes on a
delimiter-terminated link. A common Canonical representation serves both
length-prefixed and delimiter-terminated bindings. B is the comparison
candidate for links whose binding already supplies a trustworthy complete
record boundary. Its largest frame-count saving in this workload occurs on
the 256-byte CAN FD sample.

```sh
python3 research/m1/layout/check.py
```

The checker compares six pairs of literal, CRC-guarded PDUs, decodes B to the
application fields, tests independent size limits, and exercises unknown TLVs
and invalid identities. The 4-byte velocity sample and both RPC captures come
from the [M0 encoding vectors](../../../docs/specification/vectors/encoding.json).
The empty, 8-byte and 256-byte samples have separately registered endpoints
and fixed schemas. The 256-byte value comprises octets 0 through 255 and
represents one application sample.

## What changes on the link

B byte 0 has the marker `110` in bits 7–5, kind in 4–2, and traffic class in
1–0. Byte 1 is the unsigned header size. Bytes 2–11 carry the source node,
destination node, source endpoint, destination endpoint and domain, each as a
little-endian u16. Source and destination generations, SAMPLE
sequence, RPC message identity, requester generation, transaction identity
and outcome use the same sorted TLVs and width as A. Both formats protect
immutable bytes with CRC32C. B derives payload length from the complete PDU
size minus header and checksum. It retains the domain and both endpoints
even when a route or physical interface changes.

Each A/B cell lists the sizes or counts in that order. A five-byte hop envelope
and a four-byte header on every segment apply to both layouts. Classic CAN
carries up to four envelope bytes per segment, CAN FD up to sixty. The last
column sums actual CAN FD data-field octets, rounding each individual frame
up to a legal DLC. Arbitration, physical framing, bit stuffing, retries and
security overhead are outside these counts. The executable transport trial
separately exercises interleaving and backpressure. [Transport experiment](../transport/)

| Shared workload | PDU bytes A/B | Hop bytes A/B | Classic frames A/B | FD frames A/B | FD data octets A/B |
| --- | ---: | ---: | ---: | ---: | ---: |
| Empty sample | 42/38 | 47/43 | 12/11 | 1/1 | 64/48 |
| Velocity, 4 B | 46/42 | 51/47 | 13/12 | 1/1 | 64/64 |
| Opaque sample, 8 B | 50/46 | 55/51 | 14/13 | 1/1 | 64/64 |
| Opaque sample, 256 B | 298/294 | 303/299 | 76/75 | 6/5 | 327/320 |
| RPC request, 2 B | 66/62 | 71/67 | 18/17 | 2/2 | 80/76 |
| RPC response, 2 B | 69/65 | 74/70 | 19/18 | 2/2 | 84/80 |

For these six messages, B saves four immutable bytes and one Classic CAN frame
on each message. A one-frame Compact CAN velocity sample is available for the
separately qualified static Flow. The six workloads have equal standing in
this experiment. Deployment traffic frequencies determine aggregate savings.
[Literal PDUs and both CAN data-field totals](vectors.json)

## When the shorter prefix changes admission

Consider the 256-byte sample and a reader capped at 128 PDU bytes. With a
delimiter and no outer count, A's `H` and `P` become available after six
decoded PDU bytes. Checking `H <= cap - 4` followed by
`P <= cap - 4 - H` rejects the record then. B declares only its header
length. A generic framing reader can reject the same B record on decoded byte
129. It can keep at most 128 bytes and discard the rest until the next
delimiter. A reader with an endpoint-specific fixed schema could reject
earlier using that additional knowledge. Both layouts take zero PDU bytes to
reject when the enclosing binding has already supplied an oversized total.

Early rejection releases receive work and selects the discard path. The
receiver must still consume the stream to its next boundary. A plausible
prefix cannot establish CRC, authorization, acceptance or a completed
transaction. Endpoint decoding also checks unknown critical versus optional
items, binding, permitted kind and class, schema length, both generations and
the requesting generation on a response. Modelled link octets and prefix
inspection counts are reproducible software results. Product Flash, stack and
physical timing depend on the implementation and target.
