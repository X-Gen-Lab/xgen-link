# ATtiny85 的 512 B 遥测节点

ATtiny85 有 8 KiB Flash、512 B SRAM。单节点、单主机、一个模拟输入的设备可以直接调用公开的 Wire v1 编解码器和 SPI 绑定。样例在轮询主循环中接收采样指令，异步启动 ADC，随后通过 MISO 发布采样和统计。固定资源包括两个 34 字节全双工交换缓冲区和一份传感器状态。这个镜像使用尽力交付 DATA，适用于单跳、受信的板内或板间链路。

## 接线和交换时序

固件以 1 MHz CPU 和 VCC 参考电压运行。PB0 接主机 MOSI，PB1 接 MISO，PB2 接 SCK，PB3 接低有效 CS，PB4/ADC2 接模拟输入，主从共地。模拟输入范围为 GND 至 VCC，ADC 时钟为 125 kHz。每次 CS 有效期间，主机按 SPI 模式 0、高位先行收发各 34 字节。每个方向独立承载生产 SPI 信封，其中网络包上限 30 字节。空闲方向也必须发送有正确 CRC 的空信封。

参考主机在 1 MHz 下每个半时钟保持 128 µs，片选建立和末位保持各 128 µs，每次撤销 CS 后等待 40 ms 以留出采样、编码和错误处理时间。器件在空闲时释放 MISO，仅在 CS 有效且时钟低时开始一笔交换。完整交换结束后消耗本次发出的报文。不足或超过 272 位均丢弃输入并保留待发报文。主机通过下一次完整交换读出结果。当前观测覆盖上述时序，其他时钟、总线负载和中断配置应单独测定。

## 遥测端口

管理节点 1 向传感器节点 20 的端口 `0x0120` 发送单播 DATA。6 字节载荷依次为小端 32 位上报会话和小端 16 位 ADC 门限，合法会话为非零，门限取 0 至 1023。指令自身也需非零源会话、非零跳数、无标志和无扩展。管理节点在每次传感器重启后分配新的上报会话。改变上报会话会清零统计和序号。同一会话内每次通过校验的采样指令均取得一次新读数。

传感器从节点 20 向节点 1 的端口 `0x0121` 发送 DATA，使用获配的会话和 16 位递增序号。8 字节载荷是四个小端 16 位整数，依次为本次 ADC 计数、该会话最小值、该会话最大值、读数达到当次门限的累计次数。最后一项在 65535 饱和。主机同一时刻保有一个采样需求。如果总线时序丢失、CRC 校验失败或主机错过一次尽力上报，主机可发起新的采样。

## 实测资源与重现

avr-gcc 7.3.0 的 MinSizeRel 最终 ELF 使用 3022 B Flash。GNU size 的 text / data / bss 为 3022 / 0 / 87 B。静态 RAM 中，SPI 交换与游标占 72 B，传感器状态占 15 B。simavr 1.6 从复位开始逐指令观察栈指针，测得最深 174 B。此次路径静态区加栈共 261 B，占 512 B 的 51.0%，剩余 251 B。镜像使用单一轮询执行上下文，省去通用 Runtime、路由表、事务与 ACK、认证、OTA、堆和中断服务。需要可靠 RPC 的目标可运行独立的 Tiny RPC 样例。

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
