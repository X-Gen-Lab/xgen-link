# Board qualification

The lab records the tested firmware, board settings, traffic and error bounds in a format-1 manifest. The verifier reads an exported event CSV and its associated raw data. It produces a report for the declared scenarios and memory regions. The product owner associates that report with the tested deployment. [Acceptance requirements](../../docs/specification/001-requirements.md) · [Budgets](../../docs/specification/010-qos.md) · [Stop order](../../docs/specification/015-lifecycle.md)

```sh
python3 tests/hil/qualify.py lab/manifest.json --evidence lab --output build/hil-report.json
```

Use `"mode": "physical"` for captured board observations. Keep the raw evidence, manifest, capture instrument and compiler diagnostics together. Every artifact reference uses a path relative to the evidence directory and the lowercase SHA-256 of the exact file. Check hashes after exporting the data. An invalid input produces a diagnostic and preserves any existing report.

## Manifest and resource capture

| Field | Acquisition |
| --- | --- |
| `format`, `mode`, `deployment`, `revision` | Format `1`, evidence source, deployed configuration name and full Git commit used for the firmware. |
| `boards` | For each participating device, give its `id`, `model`, board `revision`, `serial`, `clock_hz`, ELF `elf_machine` number, `toolchain` and `build_options`. Attach `elf`, `map`, and `resources` using objects with `file` and `sha256`. Provide `flash_capacity_bytes` and the planned memory `regions`. |
| `capture` | Name the `instrument`, the common `clock_reference` and the `load`. Record acquisition `first_us`, `last_us` and the conservative error `max_event_error_us` for each marker. Provide separate `raw`, `calibration` and `events` artifacts. The calibration describes timestamp resolution, synchronization, drift and acquisition effects. |
| `scenarios` | For each test, give a unique `id`, its `kind`, the product bounds and the required count `min_trials`. List every trial that the report should verify. |

Plan each board region with `name`, `capacity_bytes`, `application_reserved_bytes`, `margin_bytes` and the `stacks` assigned to the region. A planned stack has an `owner`, `reserved_bytes` and `additional_irq_bytes` for any coincident interrupts beyond those in the observed peak. The lab resource JSON contains `flash_bytes` and identically named `regions`. Each measurement gives `static_bytes`, `driver_extra_bytes`, `peak_dynamic_bytes` and `stacks` with `owner` and `observed_bytes`. Account for each byte once. A region can have no stacks when another region supplies them.

## Timestamp projection

Export the events from the bench with header `scenario,trial,time_us,event,board,value`. Record a common nondecreasing capture time in integer microseconds. The `trial` field groups events from one operation while allowing trials to interleave. The `board` field identifies the observer or uses `instrument` for external signal capture. Include every recorded completion and release so the verifier can detect duplicates. Provide the original signal capture, tracing output or driver logs referenced by this projection.

| Kind | Scenario fields | Events and acceptance |
| --- | --- | --- |
| `control` | `source`, `target`, `result` (`adopt` or `expire`), `lifespan_us`, `deadline_us` | Observe `sample`, `tx_submit`, `bus_start`, `bus_end`, `rx_anchor` and the final event named by `result`. Put the stable sample identity in the first and final values. The age upper bound includes the uncertainty of both timestamps. Adoption strictly precedes both limits. |
| `link` | `monitor`, `router`, `primary`, `backup`, prescribed `response`, and `detection_us`, `response_us`, `recovery_us` | Observe the physical `cut`, `detected`, physical `response`, `readmitted` and `recovered`. Cut and detection name the primary path. Readmission and recovery name the backup. The three bounds are relative to the cut. |
| `ownership` | `board`, `drain_us` | Observe `borrow`, `stop`, `irq_drained` and `last_access` in their actual order, `release`, `reuse`, then `old_completion_rejected`. Put the old ticket in the matching event values and the new ticket in `reuse`. IRQ drain and last access must precede the sole release even under clock uncertainty. |
| `rpc` | `client`, `server`, `deadline_us` | Observe `request`, `effect`, `first_reply`, `reply_lost`, `retry`, `cached_reply` and `completed`. Values identify the same request and payload in the first, effect and retry events. The reply events contain the same original response identity and result. |
| `security` | `sender`, `receiver`, public `key_namespace` and `prefix` | Observe `lease_committed`, `seal`, `accepted`, `power_cut`, `restarted`, `rx_closed`, `restore_floor`, `replay_rejected`, a new `lease_committed`, `seal`, `accepted`, `store_error` and `seal_rejected`. Use unsigned decimal counters and `FIRST:LIMIT` half-open lease bounds. Record the storage refusal as `storage`. Keep credential material out of the acquisition records. |

Use a single shared capture reference with its proved error enveloping all observation points. The conservatively observed upper bound complements the deployment analysis for queue, arbitration and task timing. Qualifying a different board, firmware, load or timing configuration requires the corresponding evidence.

## Exercise the evidence path

The fixture generator creates a complete manifest and six scenarios in a new or empty directory. Use it as an example of record geometry and resource attribution. The resulting report records `fixture-verified`.

```sh
python3 tests/hil/self_test.py --write-fixture build/hil-fixture
python3 tests/hil/qualify.py build/hil-fixture/manifest.json --evidence build/hil-fixture --output build/hil-fixture/report.json --fixture
python3 tests/hil/qualify.py --self-test
```
