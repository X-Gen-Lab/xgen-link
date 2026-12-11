# Board qualification

The lab records the tested firmware, board settings, traffic and error bounds in a format-1 manifest. The verifier reads an exported event CSV and its associated raw data. It produces a report for the declared scenarios and memory regions. SDK 4 release evidence also binds the exact compiled deployment, planned limits and device inventory. [Acceptance requirements](../../docs/specification/001-requirements.md) · [Budgets](../../docs/specification/010-qos.md) · [Stop order](../../docs/specification/015-lifecycle.md)

## Prepare the reference bench

The reference configuration has an STM32F407 Discovery and a Nucleo STM32G474RE. Fit external CAN transceivers, termination for the selected physical topology and a separately instrumented UART path. The primary bus uses Classic CAN so the bxCAN and FDCAN providers share one mode. Separate CAN FD rate and frame-size experiments use FD-capable peers. The 512 B AVR leaf in the M7 reference path needs an external CAN controller and transceiver when added to the capture. [Reference board facts](reference/boards.yaml) · [Reference deployment](reference/deployment.yaml)

Reserve channels for source capture, mailbox, CAN, UART DMA and final control adoption. Project all markers onto the calibrated instrument clock. Capture bus faults and power loss with the bench instrument and keep each original waveform. Application code owns the physical output, IRQ masks, DMA and reset behavior. Update the provisional firmware, bus and load limits for the measured setup before sealing a product run. [Reference scenarios](reference/scenarios.json)

```sh
python3 tools/config/xlink_config.py tests/hil/reference/deployment.yaml --output build/bench
python3 tests/hil/acquire.py init --deployment build/bench --revision "$(git rev-parse HEAD)" \
  --scenarios tests/hil/reference/scenarios.json --output lab
```

The initializer hashes the compiled artifacts and writes `settings.example.json` and an event CSV header. Copy the settings template to `lab/settings.json`. Fill in the physical board identifiers, stack reserves, calibrated error and captures. The exact example uses MCU family values `stm32f4` and `stm32g4`. Link providers and product callbacks are bound in the board image. The compiler output and a successful target compile describe the admission model and target layout. Physical samples determine the qualification result.

`capture-stream` can copy a configured character device to a new raw file. Configure the serial line and reference clock first. Use a bench analyzer export for timestamps and physical waveform evidence.

```sh
python3 tests/hil/acquire.py capture-stream --device /dev/ttyUSB0 \
  --output lab/capture/serial.bin --seconds 10
python3 tests/hil/acquire.py seal --lab lab --settings lab/settings.json
```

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
| `qualification_plan` | Relative path and digest of the generated plan. SDK 4 also verifies the adjacent compiled reports, `compiled_board` and `mcu_family` for each measured MCU, the compiled scenario kinds and the named Flow bounds. Samples, loaded samples and RPC identify their compiled `flow`. |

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
| `bus-off` | `board`, compiled CAN `link`, `detection_us`, `recovery_us` | Observe `active`, `fault_injected`, `bus_off`, `mailboxes_fenced`, `isolation_confirmed`, `controller_restarted`, `new_binding`, `old_completion_rejected` and `recovered`. Use old/new decimal generations on the controller markers, except `bus_off`. The instrument and `bus_off` use the link name. Fencing and isolation precede restart. |
| `reboot` | `board`, `recovery_us` | Observe `old_binding`, physical `power_cut`, `restarted`, `new_binding`, `old_on_bus`, `old_generation_rejected`, `current_on_bus` and `adopt`. Use the original and advanced decimal generations on their corresponding observations. |
| `overload` | `source`, `target`, compiled `link` and `flow`, `lifespan_us`, `deadline_us`, `min_load_permille`, `min_windows`, `max_window_us`, `min_observation_us`, `min_samples` | Bracket the trial with instrument `load_on` and `load_off` values naming the link. Each contiguous `load_window` ends at its event timestamp and carries the calibrated lower bound on bus busy time in decimal microseconds. The final window ends at `load_off`. Interleave control `sample` and `adopt` pairs by stable identity and record positive `background_rejected` counts. |

Use a single shared capture reference with its proved error enveloping all observation points. The conservatively observed upper bound complements the deployment analysis for queue, arbitration and task timing. Qualifying a different board, firmware, load or timing configuration requires the corresponding evidence.

## Independent review of a format-3 product acquisition

Keep the candidate build invocation and recorded inputs with the actual release
ELF and Map. Each device in this STM32 bench contract has one firmware role.
Set the same starting `scenario` for all boards and declare the address of
each SRAM region as `start_address`. Retain the generated string
`XLINK_FABRIC_BOARD_OBSERVATION(commit, role)` in programmed read-only
storage and emit that value from the running image during capture. The commit
and role arguments are C string literals. Preserve the object when linking
with section garbage collection.

Attach `flash_readback` as bytes read from the device beginning at
`0x08000000` through the highest programmed byte in the ELF. The verifier
checks each ELF load segment against the readback, including the reset entry,
and measures the Flash and SRAM spans. Attach a `boot_observation` JSON
record with `serial`, `role`, `scenario`, `identity`, `firmware_sha256`
and `capture_raw_sha256`. Attach a separate `build_provenance` JSON record
with `revision`, `role`, `scenario`, `system_ir_sha256`,
`firmware_sha256`, `map_sha256` and `build_invocation`.

An independent assessor compares the candidate source, generated role,
release build, device and running image. The assessor uses the raw waveform,
calibration and projection method to confirm the complete events CSV and
checks the linked resources against the Map and bench watermarks. Retain any
additional instrument exports or derivation logs as manifest attachments.
After sealing, the assessor signs a separate JSON statement containing
`format` (1), `purpose` (`xlink-independent-physical-review`),
`manifest_sha256`, `revision`, `deployment_manifest_sha256`,
`raw_sha256`, `calibration_sha256`, `events_sha256`, `reviewer`,
`projection_method` and `board_observation_method`. The `confirmed`
array contains the six scopes below.

* `physical-boards`
* `candidate-firmware-build-provenance`
* `running-firmware`
* `flash-readback`
* `link-map-and-memory`
* `raw-calibration-and-event-projection`

Sign the exact statement bytes with the authorized assessor's SHA-256
RSA or ECDSA signature. At verification, the release authority supplies the
assessor's trusted public key from outside the capture directory. A sealed,
structurally valid format-3 acquisition without an independent signature
reports `physical-independent-review-required`. The SDK 5 product gate
requires the signed format-3 result. [SDK 5 release commands](../../docs/qualification/en/sdk5.md)

## Exercise the evidence path

The fixture generator creates a complete manifest and six scenarios in a new or empty directory. Use it as an example of record geometry and resource attribution. The resulting report records `fixture-verified`.

```sh
python3 tests/hil/self_test.py --write-fixture build/hil-fixture
python3 tests/hil/qualify.py build/hil-fixture/manifest.json --evidence build/hil-fixture --output build/hil-fixture/report.json --fixture
python3 tests/hil/qualify.py --self-test
```

## Verify software endurance and release evidence

Build `xlink_fault_campaign` with the SDK tests. Run the campaign continuously with no process restarts. The runner records real monotonic and boot-clock progress, counters, memory residency and descriptors. It closes the worker and seals the journal only after the selected interval. The default is 72 hours. Shorter runs produce `smoke` evidence and the physical gate stays independent.

```sh
python3 tests/qualification/soak.py run --campaign build/host/tests/xlink_fault_campaign \
  --deployment build/bench/manifest.json --revision "$(git rev-parse HEAD)" --output build/soak
python3 tests/qualification/soak.py verify build/soak
python3 tests/qualification/release.py --deployment build/bench --revision "$(git rev-parse HEAD)" \
  --ctest build/host/ctest.xml --abi build/abi --fuzz-log build/fuzz/fuzz.log \
  --robot build/m7-deployment --soak build/soak --output build/release-evidence.json
```

Use `--hil-manifest lab/manifest.json --hil-evidence lab` after collecting physical evidence. The release audit checks the raw data for the same revision and compiled plan. `--require-software` covers the software gates. `--strict` also requires the sealed endurance journal and board data. Missing gates remain pending in the report. [SDK 3 fixture digests](../qualification/sdk3-baseline.json)
