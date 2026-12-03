# ATtiny85 的 512 B 遥测节点

ATtiny85 有 8 KiB Flash 和 512 B SRAM。这个固定地址的 SPI 叶节点接到采样指令后启动 ADC，在下一次完整交换中上报测量。可信单跳上的尽力 DATA 只链接 Wire 与 SPI，使用静态交换缓冲和传感器状态。需要可靠 RPC 的设备可从[单端口装配](porting.md)起步。

## 接线和交换时序

固件以 1 MHz CPU 和 VCC 参考电压运行。PB0 接主机 MOSI，PB1 接 MISO，PB2 接 SCK，PB3 接低有效 CS，PB4/ADC2 接模拟输入，主从共地。模拟输入范围为 GND 至 VCC，ADC 时钟为 125 kHz。每次 CS 有效期间，主机按 SPI 模式 0、高位先行收发各 34 字节。每个方向独立承载生产 SPI 信封，其中网络包上限 30 字节。空闲方向也必须发送有正确 CRC 的空信封。

参考主机在 1 MHz 下每个半时钟保持 128 µs，片选建立和末位保持各 128 µs，每次撤销 CS 后等待 40 ms 以留出采样、编码和错误处理时间。器件在空闲时释放 MISO，仅在 CS 有效且时钟低时开始一笔交换。完整交换结束后消耗本次发出的报文。不足或超过 272 位均丢弃输入并保留待发报文。主机通过下一次完整交换读出结果。当前观测覆盖上述时序，其他时钟、总线负载和中断配置应单独测定。

## 遥测端口

管理节点 1 向传感器节点 20 的端口 `0x0120` 发送单播 DATA。6 字节载荷依次为小端 32 位上报会话和小端 16 位 ADC 门限，合法会话为非零，门限取 0 至 1023。指令自身也需非零源会话、非零跳数、无标志和无扩展。管理节点在每次传感器重启后分配新的上报会话。改变上报会话会清零统计和序号。同一会话内每次通过校验的采样指令均取得一次新读数。

传感器从节点 20 向节点 1 的端口 `0x0121` 发送 DATA，使用获配的会话和 16 位递增序号。8 字节载荷是四个小端 16 位整数，依次为本次 ADC 计数、该会话最小值、该会话最大值、读数达到当次门限的累计次数。最后一项在 65535 饱和。主机同一时刻保有一个采样需求。如果总线时序丢失、CRC 校验失败或主机错过一次尽力上报，主机可发起新的采样。

## 实测资源与重现

| 本例的测量项 | 结果 | 取得方式与范围 |
| --- | --- | --- |
| Flash | 3,022 B | avr-gcc 7.3.0，MinSizeRel 最终 ELF |
| 静态 RAM | 87 B | GNU size 的 data 为 0 B，bss 为 87 B。SPI 双缓冲及游标占 72 B，传感器状态占 15 B。 |
| 观测栈 | 174 B | simavr 1.6 逐指令记录本测试路径的 SP |
| 静态 RAM 加观测栈 | 261 / 512 B | 本用例剩余 251 B。中断栈、驱动或应用变化需在目标板重测。 |

这个镜像的单一轮询路径只维护采样状态和收发交换区。路由、事务与 ACK、认证、OTA、堆和 ISR 均未链接进此用例。可在[资源与验证](qualification.md)中比较 ATmega328P 的可靠 RPC 镜像，并按自己的工作负载评估余量。

```sh
cmake -S . -B build/attiny85 -G Ninja \
  --toolchain cmake/toolchains/attiny85.cmake -DCMAKE_BUILD_TYPE=MinSizeRel \
  -DXLINK_PROFILE=tiny -DXLINK_BUILD_EXAMPLES=ON
cmake --build build/attiny85 --target xlink_tiny_telemetry
avr-size build/attiny85/examples/xlink_tiny_telemetry
cc -std=c11 -O2 -Iinclude tests/integration/firmware/attiny85_spi.c \
  src/codec/wire.c src/bindings/datagram.c -lsimavr -o build/attiny85/controller
build/attiny85/controller build/attiny85/examples/xlink_tiny_telemetry
```

主机观察器需要 simavr 开发头文件和库。它直接驱动仿真引脚，提供 5 V 参考与 1 V、4 V 两个输入，通过 MISO 收到 204 和 818 个 ADC 计数并验证门限累计值。它还检查地址、端口、可靠标志、报文及链路 CRC、截断、超长读写和新会话。通过条件依赖完整可解码的回传字节。电压精度、引脚边沿余量和产品最坏栈深仍需在所选电路和工作负载上测量。
