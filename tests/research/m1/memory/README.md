# M1 target storage and representation costs

The ATtiny85 and Cortex-M0 execute the same C11 workloads. Four small applications isolate the cost of holding velocity samples for one or two nodes. Two more encode and decode the 4 B SAMPLE with the M1 reference codec. Each row describes a separately linked executable. [AVR raw evidence](avr.json) · [Cortex-M0 raw evidence](arm.json) · [M0 resource contract](../../../../docs/specification/en/011-resource-model.md)

## Storage under backpressure

One sample carries a 32-bit sequence, linear velocity in mm/s and angular velocity in mrad/s. Each admitted record owns a copy until returned. The first value is −123 mm/s and +45 mrad/s. The trial exercises duplicates, stale release, a full quota, retry with the original sequence, mutation of the caller's copy and admission for a sibling while the first node is full. With two nodes, both act as the first sender in turn. A separately compiled test driver checks every outcome and returns an error on the first failure. [Workload](trial.c) · [Storage implementation](layout.c)

The dedicated layout reserves two slots per node. The pool reserves capacity for one slot per node plus one shared surplus slot. A second simultaneous burst from the sibling can therefore be admitted by the dedicated layout and receives backpressure in the pool. Returning the surplus allows the sibling to take it while both nodes still hold their first record. Each node has its own 1,024-step sequence window within a fixed binding. All calls execute synchronously in one owner context with private slot indices.

| CPU | Layout | Slots | Flash span (B) | Static RAM (B) | Observed stack (B) | Remaining RAM (B) |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| ATtiny85 | Dedicated, 1 node | 2 | 810 | 22 | 37 | 453 |
| ATtiny85 | Pool, 1 node | 2 | 858 | 25 | 37 | 450 |
| ATtiny85 | Dedicated, 2 nodes | 4 | 1,246 | 44 | 59 | 409 |
| ATtiny85 | Pool, 2 nodes | 3 | 1,284 | 40 | 57 | 415 |
| Cortex-M0 | Dedicated, 1 node | 2 | 524 | 28 | 92 | 16,264 |
| Cortex-M0 | Pool, 1 node | 2 | 556 | 28 | 92 | 16,264 |
| Cortex-M0 | Dedicated, 2 nodes | 4 | 744 | 52 | 112 | 16,220 |
| Cortex-M0 | Pool, 2 nodes | 3 | 788 | 48 | 100 | 16,236 |

All static RAM in these four layouts belongs to the store. Flash and stack include the trial driver, startup and linked helper functions. For a single static producer, the dedicated path retains the same two records with the smaller code footprint on both compilers. For two producers, the shared surplus saves 4 B of static storage on each ABI and costs 38 B AVR or 44 B Arm image Flash on this workload. Select it only when the deployed bursts can share that slot. Simultaneous two-record guarantees on both nodes require four records.

The sample occupies 8 B on both targets. Its alignment is 1 B on AVR and 4 B on Arm. A cursor consisting of a 32-bit sequence and one valid byte occupies 5 B on AVR and 8 B on Arm. In the dual-node pool, cursor storage is 10/16 B, sample storage 24/24 B and pool metadata 6/6 B on AVR/Arm. Arm adds 2 B of tail padding. The checker extracts size and offsets from a section in the target object, verifies it is discarded at link time and independently reconstructs placement against the M0 alignment rules.

## Codec cost for the same sample

Each executable encodes two samples with different sequence values, performs a valid decode and then rejects a damaged CRC or a wrong Compact mapping for each. The previous result descriptor must survive the rejection. The measured first decode covers the entry and return of `m1_decode_trial`, including the observable result store. The raw files record whole-program execution separately. [Target codec workload](../codec/mcu.c)

| CPU | Representation | Flash span (B) | Static RAM (B) | Observed stack (B) | Remaining RAM (B) | First valid decode |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| ATtiny85 | Canonical | 3,612 | 161 | 173 | 178 | 11,120 simulated CPU cycles |
| ATtiny85 | Compact | 2,268 | 133 | 145 | 234 | 2,221 simulated CPU cycles |
| Cortex-M0 | Canonical | 2,208 | 128 | 304 | 15,952 | 4,103 executed instructions |
| Cortex-M0 | Compact | 1,416 | 96 | 208 | 16,080 | 491 executed instructions |

| Linked SRAM attribution (B) | AVR Canonical | AVR Compact | Arm Canonical | Arm Compact |
| --- | ---: | ---: | ---: | ---: |
| Logical message descriptor | 67 | 67 | 80 | 80 |
| Encoded PDU or Compact frame object | 46 | 12 | 46 | 12 |
| Static binding, channel and codec lookup table | 42 | 47 | 0 | 0 |
| Trial source payload and observation | 6 | 6 | 1 | 1 |
| Padding and linker gaps | 0 | 1 | 1 | 3 |
| **Total** | **161** | **133** | **128** | **96** |

A Compact frame object includes the four-byte identifier plus eight data bytes. On AVR the compiler places the read-only 37 B binding, the 10 B Compact channel or 5 B Canonical width table, and the 4 B application payload in initialized SRAM. The result marker uses 2 B on AVR and 1 B on Arm. Arm keeps the read-only inputs in Flash. These symbol totals are available in the per-image `sram_symbols` records. Provider, driver, DMA descriptors, stacks for IRQ nesting and a production application are absent from this workload.

The AVR representation and its configured storage already use 155 B Canonical or 126 B Compact when the fixture and linker gaps are excluded. The M0 512 B example targets 112 B for the entire communication path and 128 B for stack. Both prototypes exceed those two targets on the observed workload. Retaining the separate 128 B application allowance and 144 B reserve would exceed physical SRAM by 94 B Canonical or 38 B Compact given these complete ELF and observed stack footprints. The static-storage-only rows exercise a smaller subsystem and cannot certify a composed firmware. An M2 leaf needs measurement of a narrowed descriptor, target-appropriate binding storage and its actual drivers before admission. The 5 ms control deadline needs separate scheduling and board evidence.

## Reproduce and interpret the run

Run at the repository root with Python 3.10+ and a native C11 compiler. Select optional target runs explicitly. Missing cross compilers, simulators or target libraries cause a failed target run.

```sh
python3 tests/research/m1/memory/check.py
python3 tests/research/m1/memory/check.py --targets all --output build/m1-memory
```

The default command executes the four native storage cases, checks the archived source digest and verifies all twelve ABI, section and stack records. Target selection accepts `avr`, `arm` and `all`. With `--output`, each target directory retains all ELF images, link maps, object files and a new JSON record. With the recorded compiler, linker, simulator and target-library hashes, all recorded measurements must match exactly. On another toolchain the same workloads, execution bounds and ABI checks must pass. Its measured results are recorded separately. A reviewed update of the reference uses freshly generated records from both targets.

- **Common build.** GCC compiles separate translation units with `-std=c11 -Os -Wall -Wextra -Werror -ffunction-sections -fdata-sections -fno-lto`. The linker removes unused sections. The static-store dimensions are compile-time inputs. No allocator, OS, device communication or interrupt traffic participates.
- **ATtiny85.** The archive uses `-mmcu=attiny85`, Arduino AVR GCC 7.3.0 (Atmel 3.6.1, Arduino 7), binutils 2.26.20160125 and Debian simavr 1.6. The target CRT supplies reset and exit. The host observer requires the simavr development package and pkg-config. With a distribution toolchain, install `gcc-avr avr-libc libsimavr-dev simavr pkg-config`. The reference compiler archive SHA-256 is `bd8c37f6952a2130ac9ee32c53f6a660feb79bee8353c8e289eb60fdcefed91e`. [AVR compiler archive](https://downloads.arduino.cc/tools/avr-gcc-7.3.0-atmel3.6.1-arduino7-x86_64-pc-linux-gnu.tar.bz2)
- **Cortex-M0.** The archive uses `-mcpu=cortex-m0 -mthumb`, Arm GNU 14.3.Rel1, QEMU 10.0.13 micro:bit and the repository's semihosted startup and linker script. The image links with `-nostartfiles`. For a distribution toolchain install `gcc-arm-none-eabi libnewlib-arm-none-eabi qemu-system-arm`. The reference compiler archive SHA-256 is `8f6903f8ceb084d9227b9ef991490413014d991874a1e34074443c2a72b14dbd`. [Arm compiler archive](https://developer.arm.com/-/media/Files/downloads/gnu/14.3.rel1/binrel/arm-gnu-toolchain-14.3.rel1-x86_64-arm-none-eabi.tar.xz)

Flash span includes gaps through the end of the last loaded Flash section. Static RAM spans from the start of data memory to linked BSS end. Remaining RAM subtracts static span and the deepest stack seen during this workload from 512 or 16,384 B. The independent pool quota and descriptor measurements come from dedicated images, so whole executable sizes in different rows cannot be added together.

On AVR the observer samples each instruction from entry to `main` through return to the CRT and checks the RAM range and exit status. During a verified GCC stack-pointer update with IRQs disabled, an intermediate high/low register pair can straddle a page. The observer checks the completed SP before any instruction that can access the stack. The first-call measurement ends when return pops the call's saved PC. On Arm, QEMU logs each instruction from reset through the checked semihosted exit trap. The first-call measurement ends at the saved return address and entry SP. Instruction counts are target-specific. Neither metric includes bus arbitration, physical memory wait states, IRQ nesting or application installation. Board-level timing and product stack headroom are M8 measurements.
