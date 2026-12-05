# Reliable windows and payload custody

Run the experiment from the repository root with Python 3.10 or later. The second command prints every admission and completion time in transaction order, observed slot counts, pressure events and buffer access boundaries. The gate compares observations with the checked-in literal answers. [Expected results](expected.json) · [RPC model](rpc.py) · [Buffer model](ownership.py)

```sh
python3 tests/research/m1/delivery/check.py
python3 tests/research/m1/delivery/check.py --json
```

## Reliable RPC window

Eight independent RPCs are ready at time zero on one trusted, statically bound endpoint pair. Each carries an eight-byte little-endian argument and an eight-byte result. Each direction can start one transmission per millisecond. Delivery takes 4 ms from that opportunity. A new operation takes 1 ms of service. A duplicate can replay a completed result at the next available reverse opportunity without repeating service. Each sampled trace uses at most one such opportunity per direction per tick. Results use simulated monotonic time.

An attempt retains its request bytes, message identity, transaction identity, generations and deadline. Retries are eligible at 12 and 24 ms after admission. The deadline is 36 ms. The receiver holds each completed history entry through the closed boundary at 30 ms from its first admission, allowing 24 ms of retry horizon and 6 ms maximum residence. A handler still in progress retains its reservation even beyond this boundary. Both window-four policies reserve the same eight history records as the stop-and-wait run.

| Sender admission | Clean batch / throughput | Loss batch / throughput | Peak live history, both trials | Largest issuance span on loss |
| --- | --- | --- | ---: | ---: |
| Stop-and-wait, W=1 | 72 ms / 111.11 RPC/s | 95 ms / 84.21 RPC/s | 4 slots / 244 B | 1 |
| Contiguous selective-repeat, W=4 | 21 ms / 380.95 RPC/s | 42 ms / 190.48 RPC/s | 8 slots / 488 B | 4 |
| Four independent pending credits | 21 ms / 380.95 RPC/s | 31 ms / 258.06 RPC/s | 8 slots / 488 B | 7 |

Throughput counts eight completions from first submission to last feedback. Every clean operation takes 9 ms from its own admission. In the loss trial, the link drops the first request for transaction 1, drops the first response for transaction 5 and duplicates the response for transaction 2 with two additional milliseconds in flight. The two affected operations take 21 and 20 ms respectively. All three policies spend ten request transmissions and nine server response transmissions for eight distinct service executions and eight completion callbacks. The extra copy of the response that the link delivers to the client consumes no server TX opportunity in this loss model.

The contiguous sender checks that the next issue index fits within four positions of the oldest pending issue. Independent credits open when any operation completes. Transaction 1 is delayed until 22 ms. The independent sender uses a free slot for transaction 5 at 11 ms, while the contiguous sender admits it at 22 ms. Both permit at most four live operations. The fixture has one flow and consecutive transaction IDs; grouping or constraining issue order across unrelated flows requires a separate local ordering contract.

The receiver packs 61 bytes per entry, measured by the little-endian record that the simulation reads and writes. Each contains a one-byte state, five 64-bit values (requester generation, expected responder generation, transaction, request message, response message), a four-byte admission tick, eight original request bytes and eight cached result bytes. The responder reserves 488 B of history in each eight-operation comparison. Addresses and schema come from the fixed binding. This subtotal excludes sender state, binding storage, service work, interpreter objects and any hardware or target ABI padding. The trial ends before the u32 model clock wraps.

With one history slot, two consecutive stop-and-wait RPCs illustrate backpressure. The first operation is admitted remotely at 4 ms and occupies the slot through 34 ms. The second arrives at 13 and 25 ms. Both attempts receive busy and preserve the first result. Its third attempt arrives at 37 ms and completes at the client at 42 ms. Additional checks hold an unfinished handler past its nominal window, compare a replay's bytes and message ID, inject conflicting request bytes, restart either endpoint, reuse a numeric transaction in a new generation and deliver a reply exactly at the deadline. Cancellation terminates the caller's wait once even if the remote effect already occurred.

**M1 decision.** Use one outstanding operation for a small endpoint with a throughput budget comparable to the measured stop-and-wait workload. Size receiver history from the admitted arrival envelope and retention interval independently of the sender window. Independent RPCs can use multiple credits when resources cover outstanding calls, retained results and feedback. Use a contiguous window when the consumer requires a bound on the span of outstanding sequence positions. The eight-RPC trace illustrates the cost of that bound. A durable business operation that must survive power loss still needs a product-owned durable identity or reconciliation mechanism. [M0 semantics](../../../../docs/specification/en/005-message-semantics.md) · [Identity and restart](../../../../docs/specification/en/006-identity.md)

## Payload custody

All three modes submit the same 64-byte `00 .. 3f` payload. One driver ticket at a time references the actual storage. The simulated driver reads all 64 bytes at the scheduled last-access event and checks CRC32 `0x100ece8c`. The producer attempts to overwrite its original allocation immediately after acceptance. COPY uses its independent inline bytes, BORROW leaves the original readable, and TRANSFER requires the new owner to return the handle to its pool. The previous donor must acquire a fresh pool handle before writing again.

| Mode | Protocol payload bytes copied per operation | Extra retained storage in this fixture | Earliest producer reuse when cancelled at 3 ms, last read at 9 ms | Earliest reuse when last read at 3 ms, feedback at 9 ms | Earliest reuse with reads at 3 and 10 ms, feedback at 12 ms |
| --- | ---: | --- | ---: | ---: | ---: |
| COPY | 64 | 64 B inline | 0 ms | 0 ms | 0 ms |
| BORROW | 0 | 4 B reference + 3 B pool metadata | 9 ms | 3 ms | 10 ms |
| TRANSFER | 0 | 4 B reference + 3 B pool metadata | 9 ms | 3 ms | 10 ms |

The table uses the actual sizes of the fixture's packed storage. Each mode also uses a 10 B common record (u32 local operation lease, u16 attempt and four one-byte flags). Each external reference has a u16 cell index and u16 pool epoch. The registry holds a u16 epoch and one ownership byte per cell. The 64-byte application allocation exists in every trial. External modes pin it until return. A caller retaining its own handle must budget that handle in its own state. Host interpreter and measurement logs sit outside these packed records. Copy counts measure application-to-protocol payload copies; the driver's required reads and the test observer's access do not contribute to that count. Reported delays describe how long a producer must retain storage under the scheduled driver, without a CPU memcpy-time estimate.

Cancellation permits a business callback before the device's last read. A final send can return storage before feedback. A retryable first send retains the bytes after its first device read; a subsequent final attempt reads the same bytes again. An occupied lane, busy driver, old attempt, stale operation ticket and duplicate end event each preserve the live operation and its ownership obligations. TRANSFER also checks access through the donor's old handle after the same cell has been reacquired.

**M1 decision.** COPY provides immediate producer reuse. Select BORROW for a producer that can keep an allocation readable and immutable through the last reader and all potential retries. TRANSFER suits an explicitly owned pool with a unique return and re-acquisition path. All three modes settle the same business result on the same schedule in this fixture. The device-specific last-access boundary and interrupt execution cost require a target driver. [M0 ownership](../../../../docs/specification/en/011-resource-model.md) · [Execution boundary](../../../../docs/specification/en/012-execution-model.md)
