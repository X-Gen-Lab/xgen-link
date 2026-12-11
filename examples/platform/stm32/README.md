# STM32 reference ports

The STM32F407 reference uses bxCAN mailbox 0 and RX FIFO 0. The STM32G474 reference uses one FDCAN TX FIFO element and a TX Event FIFO marker. Both use a normal-mode USART DMA adapter with an XLink-owned, caller-supplied TX slab. The product enables clocks, configures pins, filters and rates, selects DMA requests and owns IRQ priorities and recovery policy.

| Reference | Required peripheral configuration |
| --- | --- |
| F407 bxCAN | Reserve all three TX mailboxes for one owner. Route accepted extended data frames to RX FIFO 0. Select single-attempt transmission with `MCR.NART`. |
| G474 FDCAN | Reserve one controller's 848-byte message RAM slice. The first slice starts at `SRAMCAN_BASE`. Select single-attempt transmission with `CCCR.DAR`, blocking RX FIFO 0, and FD or BRS according to the board manifest. |
| F407 USART DMA | Configure an exclusive RX and TX stream in normal direct mode, octet increments and the channel assignment for the selected USART. Supply the stream's error/status and write-one-to-clear register masks. Use DMA-accessible SRAM. |
| G474 USART DMA | Configure an exclusive channel per direction, the matching DMAMUX requests, normal byte mode and the channel's IRQ masks. Use DMA-accessible SRAM. |
| USART line | Use 8N1, octet buffers and a bounded sender gap while the RX block is stopped or being read. Configure an external flow boundary if the sender can run through that gap. |

Use the declarations in `device.h` from the product port. Initialize the product's immutable descriptors before binding `xlink_stm32_can_t` and `xlink_stm32_uart_dma_t`. The normalized CAN frame and UART write contracts fit the existing CAN scheduler and UART framer without an intermediate heap or driver queue.

- CAN submission copies to the reserved mailbox. Only the owner reads terminal register evidence, verifies the FDCAN marker and reopens the transport's blocked lanes. Send completion, failed hardware attempt and stopped-path retirement have different results.
- The IRQ masks its NVIC source and signals the owner. The owner services the controller, acknowledges the evidence and rearms the source before waiting. On FreeRTOS use the syscall-safe IRQ priority and a dedicated task notification. On Zephyr give an owner semaphore. Bare metal uses a board-provided wake signal or source polling.
- UART TX retains its slab through DMA last access and physical UART completion. RX provides the consumed prefix only after DMA has stopped. The arm time is a conservative receive anchor. A board clock capture can provide a tighter first-octet bound through `first_octet_us`.
- Stop closes entry, fences old IRQ dispatch, withdraws DMA requests and checks hardware last access. Confirm physical serial drain or isolate the old line before storage reuse. Retire old route evidence before opening a newer CAN generation. Bus-off recovery and peer isolation remain explicit board work.

The F407 register order follows ST RM0090. The G474 register and message RAM order follow ST RM0440. The three Apache-2.0 CMSIS dependencies are pinned in [dependencies.json](dependencies.json).

## Compile and link evidence

Check out the pinned CMSIS repositories. Run from the root directory with GNU Arm Embedded and Newlib installed.

```sh
python3 examples/platform/stm32/check.py \
  --cmsis-core /path/to/CMSIS_5 \
  --cmsis-f4 /path/to/cmsis-device-f4 \
  --cmsis-g4 /path/to/cmsis-device-g4 \
  --output build/stm32
```

The probe links the complete provider surface, writes ELF and map files and archives compiler stack estimates. Its entry point only binds software objects. The contract tests inject mailbox contention, rearbitration, bus-off, RX backpressure, DMA last access and an isolated line. Board timing, peripheral clocks, transceivers and IRQ/USART/DMA signal order are part of [physical qualification](../../../tests/hil/README.md). [简体中文](README.zh.md)

## EmbedFire Jiaoyang F407 UART DMA bench

Use the STM32F407IGT6 Jiaoyang board, the onboard CH340 debug Type-C connector, and a J-Link in SWD mode. Sections 2.4.29–2.5.1 of the Jiaoyang hardware specification, revision 1.0.0, identify the J6/J7 jumpers that connect the CH340 to USART1. Disconnect the bench actuators. The image runs from DMA-accessible SRAM1 using the 16 MHz HSI. USART1 uses 115200 8N1 on PB6 TX and PB7 RX, with DMA2 channel 4 on stream 7 TX and stream 2 RX. One owner polls DMA. The host waits for each reply before sending more data.

Prepare the [pinned CMSIS checkouts](dependencies.json) in `build/dependencies/cmsis-core` and `build/dependencies/cmsis-f4`. Run the Windows bench command below. Omit `--port` and `--jlink` for a compile-only check. Bench mode uses [pySerial 3.5 (BSD)](https://pypi.org/project/pyserial/3.5/) on the host, with a wheel of about 90 kB.

```powershell
python -m pip install --no-deps --only-binary=:all: pyserial==3.5
python examples/platform/stm32/check_jiaoyang.py --output build/jiaoyang-bench `
  --port COM5 --jlink 'C:\Program Files\SEGGER\JLink_V876\JLink.exe'
```

Use a new output directory for each run. The tool saves the ELF, link map, serial bytes and SWD logs. The probe echoes ten records, rejects a record with a bad CRC, recovers valid framing, and stops an armed RX DMA stream after completing the USART transmission. Use `--echoes 500` for a longer run. In direct mode, TX `FEIF` can indicate an underrun while DMA catches up. The probe counts these events on completed transfers and still checks the DMA count, stream disable and USART `TC`. [STM32 RM0090](https://www.st.com/resource/en/reference_manual/dm00031020-stm32f405-415-stm32f407-417-stm32f427-437-and-stm32f429-439-advanced-arm-based-32-bit-mcus-stmicroelectronics.pdf#page=327)

The tool compares SHA-256 of all internal Flash before and after the probe, then resets into the original firmware. This run provides single-board UART and DMA evidence. Physical CAN, cross-board adoption deadlines and power-loss recovery belong to the [full bench qualification](../../../tests/hil/README.md).
