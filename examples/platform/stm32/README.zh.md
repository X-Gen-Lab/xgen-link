# STM32 参考端口

STM32F407 端口使用 bxCAN 邮箱 0 与接收 FIFO 0。STM32G474 端口使用单个 FDCAN 发送槽并校验硬件发送事件中的标记。两者使用正常模式 USART DMA 和调用方提供的固定发送缓冲。产品配置时钟、引脚、位时序、过滤器、DMA 请求和中断优先级，并负责故障恢复。

| 参考硬件 | 配置合同 |
| --- | --- |
| F407 bxCAN | 一个执行者独占发送邮箱。扩展数据帧进入 RX FIFO 0。置位 `MCR.NART` 使硬件每次提交只尝试一次。 |
| G474 FDCAN | 每个控制器独占其 848 B Message RAM，首个控制器的区域从 `SRAMCAN_BASE` 开始。置位 `CCCR.DAR`，使用阻塞模式 RX FIFO 0。FD 和 BRS 按部署配置。 |
| F407 USART DMA | 独占收发 stream，正常直连模式，字节宽度与地址递增。配置 USART 对应的 channel、DMA 状态和清除掩码。缓冲区放于 DMA 可访问 SRAM。 |
| G474 USART DMA | 独占收发 channel，设置对应 DMAMUX 请求，正常字节模式。缓冲区放于 DMA 可访问 SRAM。 |
| USART 线路 | 8N1。通过发送间隔或流控限制接收缓冲停止及消费期间进入的字节。 |

产品端口使用 `device.h` 的参考实现。先配置板级设备和固定描述符，再装配 `xlink_stm32_can_t` 与 `xlink_stm32_uart_dma_t`。

- CAN 提交同步复制到预留邮箱。执行者采集终态、核对 FDCAN 标记并唤醒被阻塞的发送通道。硬件发送完成、一次硬件尝试失败和有条件的停止分别报告。
- IRQ 先屏蔽对应来源，再唤醒执行者。执行者读取并确认完成证据，重新开启中断后再等待。FreeRTOS 使用独立任务通知及允许调用系统接口的中断优先级。Zephyr 使用二值信号量。
- UART 发送缓冲保留至 DMA 最后访问和 USART 发送完成。DMA 停止后才消费接收前缀。接收默认以 DMA 启动时刻作为保守到达界。板级捕获可提供更紧的首字节证据。
- 停止先关闭入口，隔离 IRQ，再撤回 DMA 请求。确认硬件完成或隔离旧线路后才释放存储。CAN 重开采用更新的 Generation，配合网络重新准入。

交叉链接使用 [固定 CMSIS 版本](dependencies.json)，归档 ELF、Map、编译器栈估计和报告。原生合同注入邮箱竞争、Bus-off、接收背压与 DMA 最后访问顺序。实际线路和时钟验证走 [实板验收](../../../tests/hil/README.md)。[English](README.md)

## 野火骄阳 F407 单板 UART DMA 验证

使用 STM32F407IGT6 骄阳板、板载 CH340 调试 Type-C 和 J-Link SWD。按骄阳硬件规格书 Rev 1.0.0 的第 2.4.29–2.5.1 节确认 J6/J7 跳帽将 USART1 接到 CH340，并将执行器脱离台架。镜像用 16 MHz HSI，只从 DMA 可访问的 SRAM1 运行。USART1 为 115200 8N1，PB6 发送、PB7 接收，DMA2 channel 4 的 stream 7 发送、stream 2 接收。单一执行者轮询 DMA，PC 等待每份回复后再发下一帧。

在 `build/dependencies/cmsis-core` 和 `build/dependencies/cmsis-f4` 准备 [固定 CMSIS 版本](dependencies.json)。以下是 Windows 实测入口。仅交叉构建时省略 `--port` 和 `--jlink`。实测工具使用 [pySerial 3.5（BSD）](https://pypi.org/project/pyserial/3.5/) 作为主机依赖，安装包约 90 kB。

```powershell
python -m pip install --no-deps --only-binary=:all: pyserial==3.5
python examples/platform/stm32/check_jiaoyang.py --output build/jiaoyang-bench `
  --port COM5 --jlink 'C:\Program Files\SEGGER\JLink_V876\JLink.exe'
```

输出目录必须是新目录。工具归档 ELF、链接 map、串口字节和 SWD 日志。通过条件包括正确回显 10 条记录、拒绝一条 CRC 损坏记录并继续收发，以及关闭一个已经启动的 RX DMA 并完成 USART 发送。用 `--echoes 500` 延长回显测试。DMA 直连模式下，TX 预取暂时跟不上可能置位 `FEIF`。本板记录最终完成的这类传输次数，并继续核对 DMA 计数、stream 关闭和 USART `TC`。 [STM32 RM0090](https://www.st.com/resource/en/reference_manual/dm00031020-stm32f405-415-stm32f407-417-stm32f427-437-and-stm32f429-439-advanced-arm-based-32-bit-mcus-stmicroelectronics.pdf#page=327)

整片内部 Flash 的 SHA-256 需前后一致，随后复位回原固件。此结果用于单板串口与 DMA 验证，物理 CAN、跨板采用期限和掉电恢复走 [完整台架验收](../../../tests/hil/README.md)。
