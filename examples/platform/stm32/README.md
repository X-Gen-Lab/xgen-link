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
