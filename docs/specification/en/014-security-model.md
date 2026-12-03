# 014 Trust boundaries, security associations and recovery

The product specifies trusted principals, permitted operations, required protection and failure policy for each Flow. M0 fixes association scope, replay state and release ordering. M1 compares encodings, suites, tag lengths and counter widths. M6 provides D1/D2 protection, security sessions, authorized snapshots and the optional Linux cryptographic and persistence port. [Identity](006-identity.md) · [M6 deployment](m6-assurance.md) · [中文](../014-security-model.md)

## Admission contract

| Deployment contract | Required facts and permitted use |
| --- | --- |
| Trusted static link | Deployment establishes physical isolation, a unique sender, a fixed flow and schema, and draining at rebinding. Link CRC detects accidental corruption. Admit only operations that explicitly accept this boundary. |
| Hop authentication | The receiver verifies the adjacent sending principal. The link mechanism covers mutable hop fields. After a router, this evidence establishes the final receiver's direct adjacency. |
| End-to-end protection | The endpoint binds the verified principal and expected recipient generation and validates the immutable semantics and payload. Select a standard suite providing authentication and confidentiality when secrecy is required. A forwarder updates only the hop envelope. |
| Managed deployment | Adds trusted credential distribution, rotation, revocation, audit and recovery to the selected protection. Discovery announcements yield candidates pending verification. |

An authorization rule matches at least the trusted principal, source and destination domain/node/endpoint, operation or flow, required protection and policy revision. Deny by default. The logical address identifies a route. The principal derives from a trusted binding or verified credential. If a shared credential identifies only a group, the authorized principal can only be that group. A requirement to distinguish publishers needs bindings and credentials that verify each sender individually. A Router may rate-limit ingress per link and neighbor. A cross-domain Gateway needs separate permissions to terminate upstream traffic, translate the content and originate a downstream operation. Declare identity, protection and completion separately for each leg. A flow requiring original end-to-end identity can use only paths that preserve it. The single-frame static Compact candidate has no end-to-end tag, so this flow fails admission on that path. [Addressing](004-addressing.md) · [Compact candidate](008-compact-encoding.md)

## Directional state

| State | Owner, unit and constraint |
| --- | --- |
| Association configuration | The endpoint borrows immutable local/peer principals and expected generations, direction, suite, underlying key handle, nonce domain or prefix, protection policy and validity interval. Each direction has a single writer. Inbound lookup can choose only configured associations. |
| TX counter lease | `[next, limit)` counts available nonces. The durable upper bound is `limit`. Tasks, interfaces, processes and key aliases sharing actual key material and an overlapping nonce domain share an allocator or receive provably disjoint ranges. |
| RX replay window | Per authenticated sending direction, maintain a trusted lower bound `floor`, highest accepted value `high`, an initialized flag and a bounded `W`-bit window with `W ≥ 1`. Bit zero represents `high`. |
| Permission and borrows | Current policy revision, association state, maximum outstanding crypto jobs and scratch space. The buffer, plaintext view and key handle each have a defined final user. |

**Sending.** Seal with a counter from a new range only after the persistent store confirms its upper bound atomically. Take and burn one counter before use. Failure, cancellation or process exit discards consumed counters. After restart, reserve again starting from the durable upper bound and abandon the old tail. Directions and senders sharing a key must also have disjoint nonce sets. On upper-bound overflow, storage failure or loss of state continuity, stop sealing until a fresh independent key/nonce domain or trusted recovery is available.

A reliable retry keeps its logical Message ID or Transaction ID and takes a fresh security counter when resealed. The receiver uses the logical identity to replay the business result. Sending a cached result also uses a fresh security envelope. A candidate suite must define nonce construction and authenticate every immutable field needed to interpret the message, including kind, communicating addresses, identities and references, policy-relevant optional metadata and payload. Authenticate visible metadata with the standard suite, and validate ciphertext and tag according to that suite. Validate and update hop fields separately. [Canonical candidate](007-canonical-encoding.md) · [Message semantics](005-message-semantics.md)

**Receiving.** Check lengths, kind and candidate association against local limits. A cheap precheck may discard obviously old ciphertext. Verify the tag, principal, direction and expected generation before committing replay state or exposing plaintext. First acceptance requires `c >= floor` and initializes `high=c` and bit zero. Once initialized, use the following rules.

| Authenticated counter `c` | Window operation |
| --- | --- |
| `c < floor`, or `c <= high` and `high−c >= W` | Discard as too old. |
| `c <= high` and bit `high−c` is set | Discard as a duplicate. |
| `c <= high` and the bit is clear | Set it and accept once. |
| `c > high` | Move old bits toward the older end by the difference. Clear the window directly for a difference of at least W. Set `high=c` and bit zero. |

Before handing accepted plaintext to the next layer, either commit the necessary replay state durably or ensure a restarted receiver keeps ingress closed until it has an independent new key or a trusted lower bound. To resume the same key, the recovered lower bound must exclude every counter that could already have been accepted, and the sender must continue at or above that bound. A failed tag leaves the window unchanged. An authenticated counter consumed by the replay layer can still be refused by authorization. Under later backpressure, retain bounded authenticated input or drop it and rely on a new counter on the next upper-layer attempt. A policy revision requires checking undelivered work again. An endpoint requiring revocable permission also rechecks before actuation. The product defines recovery of an already completed operation.

## Retirement, time and capacity

For rotation, the owner closes the old association to new work, withdraws ingress, settles or cancels outstanding work and waits for the final crypto driver and DMA access. It can then clear writable plaintext, key copies and temporary windows and release borrowed handles. Restore or isolate counters in both directions, verify generations and permission, then activate the new association atomically. Asynchronous completions carry the binding generation. Late completions can settle only the original job. Credentials and time policy have their own validity intervals. A credential requiring trusted time is valid only when the entire uncertainty interval falls within `[not_before, not_after)`. During holdover the lower bound must still be at or after the start, and the upper bound strictly before the end. Stop affected operations when this proof is unavailable. [Time model](013-time-model.md) · [Lifecycle](015-lifecycle.md)

Deployment caps the number of receive associations `A`, bits per window `W`, concurrent crypto jobs `K`, maximum PDU and scratch bytes. With a separate byte-rounded bitmap per direction, replay bitmaps take `A × ceil(W/8)` bytes. Budget association metadata, provider state, key handles, alignment and actual scratch per concurrent job separately. Unverified input cannot create an association or trigger unbounded allocation. Refuse or apply backpressure on exhaustion. CRC, authenticated receipt and device liveness each establish a different fact. The product owns the safety function, access policy and certification of emergency stop, braking and torque inhibition. [Resource model](011-resource-model.md)

## Acceptance cases

| Steps | Required observation |
| --- | --- |
| Reserve `[0,8)`, use only 0 and 1, then reset or rename the same key | The next lease in the same nonce domain starts at 8 or higher. A failed durable reservation produces zero ciphertexts using that range. |
| Window W=8, highest 10 with only 10 seen. Present counter 50 with a bad tag, then valid 9, 9 and 2 | Counter 50 leaves the window unchanged. The first 9 passes, the second is a duplicate, and 2 is too old. |
| A fresh valid security counter carries a transaction reference for an old requester or recipient generation | No fresh side effect or completion of a new transaction occurs. For a current matching in-window transaction an authorized retry only replays the existing result. |
| An authenticated flow loses its primary path. The only alternate is trusted cleartext Compact and discovery reports a new device with the same name | The flow remains denied. Route or principal changes require trusted configuration and readmission. |
| Write access is revoked, read remains authorized, an old write awaits delivery and a hardware operation has yet to complete | Refuse the undelivered write under the current policy. The read permission remains independent. The old buffer stays valid through the job's final access. |

Run `python3 docs/specification/vectors/check_contracts.py` to reproduce SECURITY-LEASE. The M6 Linux provider exercises lease recovery when a new process reopens durable counter state. M8 verifies power-loss persistence and drain on the target board. [Contract vectors](../vectors/contracts.json) · [Linux acceptance](m6-assurance.md)
