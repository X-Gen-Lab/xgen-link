# 验证、资源占用与交付边界

## 三种处理器执行同一端点

`examples/flagship/tiny_endpoint.c` 收取来自独立编码器的固定 RPC 字节，重复输入同一请求，核对两次回复的事务引用、载荷以及业务执行次数。配置为一个本地节点、一个接口、一个对端、一个历史槽、两个 64 字节网络包槽、8 字节最大业务载荷和回复、接收方停等。以下来自同一源码的 MinSizeRel 最终 ELF，链接器启用函数及数据节回收。

- ATmega328P，8 位，avr-gcc 7.3.0，simavr 1.6。GNU size 的 text/data/bss 分别为 19,336 / 84 / 536 B，Flash 为 19,420 B，静态 RAM 为 620 B。运行时查询 374 B，消息工作区 120 B。模拟器在本用例中观察到 502 B 栈。
- MSP430，16 位小内存模型，TI GNU 9.3.1，GNU 指令集模拟器。text/data/bss 分别为 19,634 / 346 / 574 B，静态数据与 BSS 共 920 B。运行时查询 379 B，消息工作区 122 B。链接器使用统一的仿真地址空间，镜像含主机 I/O，物理 Flash 占用需依据所选芯片重新链接。
- Cortex-M0，32 位，Arm GNU 14.3.1，QEMU micro:bit。text/data/bss 分别为 11,399 / 0 / 736 B，静态 RAM 为 736 B。运行时查询 461 B，消息工作区 168 B。逐条指令记录的最低 SP 为 0x20003c78，相对启动栈顶 0x20004000 深 904 B。

静态 RAM 包含示例实际预留的工作区，查询值已经包含在其中。栈观察覆盖本用例从执行到回复重放的路径，包含示例自己的调用及输出。产品应另外预算 IRQ 嵌套、驱动收发、DMA、RTOS 任务栈和应用工作区。512 B RAM 设备有独立的 ATtiny85 遥测部署，按需链接 Wire 与 SPI，使用固定地址和业务端口。用实际模拟引脚和 ADC 验证的该镜像占 3,022 B Flash、87 B 静态 RAM，所测路径栈深 174 B。

同一 AVR 镜像按 `avr-nm --print-size --size-sort --radix=d` 的链接符号计数，`xlink_messaging_receive` 为 2,626 B，网络接纳函数 `admit` 为 1,994 B，`xlink_runtime_poll` 为 1,426 B，`xlink_runtime_requirements` 为 1,000 B，`xlink_messaging_poll` 为 858 B。它们分别处理事务匹配与去重、路径与容量接纳、队列投递、工作区布局校验、在途事务与回复定时器。符号含各自被内联的代码，常量、共享调用和编译器对齐按链接器口径归属。裁掉某项功能的净收益需链接同一业务并比较两个镜像。

## 每增加一项能力的 RAM 成本

运行宿主示例 `xlink_capacity` 可在当前 ABI 重算。以下在 x86-64 Linux Full、8 B 对齐下测得，每项单独改变一个参数。驱动存储、借用配置表、堆管理和应用栈另计。

- Runtime 基准为 817 B，配置一个节点、一个 256 B 接口、一条静态路由、64 B 和 256 B 两类各一槽并开启转发。增加一个节点容量需要 104 B，增加一个接口的可变状态需要 1 B，增加一个 64 B 或 256 B 包槽分别需要 176 B 或 368 B。增加一条学习路由需要 16 B，一个组去重记录需要 20 B。接口配置和驱动各有自己的占用。
- 一个节点的 Messaging 基准为 472 B，配置两个 32 B 在途槽、两个 16 B 回复历史槽和一个对端。增加一个在途槽需要 72 B，两个槽的最大载荷从 32 B 升为 64 B 共增加 64 B。增加一个回复历史槽需要 48 B，两个历史的最大回复从 16 B 升为 32 B 共增加 32 B。增加一个对端需要 16 B。
- 对一个可容纳 256 B 完整报文的保护端点，收发安全上下文为 80 B，一个可变对端记录为 32 B，其中 16 B 用于计数高水位和 64 项重放窗口。发送与接收临时区分别为 252 B、236 B，合计一个对端 600 B、两个对端 632 B。每个对端另需 40 B 可借用的不可变配置，密钥与密码提供者另计。

## 复现方式

为每种架构使用独立的构建目录。把相应交叉编译器和模拟器放入 PATH。下面以 AVR 为例。Cortex-M0 改用 `cortex-m0.cmake` 与 `arm`，MSP430 改用 `msp430.cmake` 与 `msp430`。实际大小随工具链、链接脚本、日志后端和配置变化。

```sh
cmake -S . -B build/avr -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/avr.cmake -DCMAKE_BUILD_TYPE=MinSizeRel -DXLINK_PROFILE=tiny -DXLINK_BUILD_EXAMPLES=ON
cmake --build build/avr --target xlink_tiny_endpoint
python scripts/ci/firmware.py avr build/avr/examples/xlink_tiny_endpoint
avr-size build/avr/examples/xlink_tiny_endpoint
avr-nm --print-size --size-sort --radix=d build/avr/examples/xlink_tiny_endpoint
```

安装 simavr 开发头文件后，可独立重测 AVR 栈。Cortex-M0 可给 QEMU 增加 `-accel tcg,one-insn-per-tb=on -d cpu,nochain -D arm-trace.log`，提取 RAM 中最低的 R13。针对具体板卡需运行包含中断、抢占和产品回调的负载，并保留余量。

```sh
cc tests/integration/firmware/avr_stack.c -lsimavr -o build/avr/stack-observer
build/avr/stack-observer build/avr/examples/xlink_tiny_endpoint
```

## 集成验收

- 运行时、Wire、消息、安全、绑定、标准服务和安装 SDK 通过各自公开入口测试。独立链接的 Tiny 和 Full 进程轮流作为请求端和答复端，丢掉首个答复并使时钟回绕，验证同一事务重传、回复重放和完成次数。
- 三个运行时构成混合网络。远端请求经过 Classic CAN 分段、路由器与 COBS 串行链路，目标芯片同时完成本地双节点 RPC，明文和端到端保护均有用例。环路限制、备用路由、过期邻接与背压另有独立测试。
- Python 客户端与 C 端通过实际 UDP 交换报文。OTA 在第 53 字节确认后强制终止设备进程，再从持久状态续传、流式校验和选择映像。签名被篡改时保留原启动选择。
- FreeRTOS V11.2.0 的 POSIX 移植与 Zephyr 4.2.0 的 native_sim 各在真实内核上调度双节点示例。ROS 2 Jazzy 容器验证两个话题方向，TShark 4.4.19 读取包含正确、损坏和截断报文的 pcap。
- Full 使用 ASan 与 UBSan。9 个固定种子产生 9,216 个合法报文、9,216 组双帧分段输入和 576 个双运行时丢包、重复、乱序场景。Clang 19.1.7 对生产 Wire、COBS 和长度前缀解码器启用 libFuzzer、ASan 和 UBSan，限定最大输入 2,048 B，一次 11 秒运行执行 190,294 次，无断言或 sanitizer 失败。CI 包含四档原生构建、跨档位互通、独立 SDK 消费者和双语文档。
- 控制负载用例在同一发送 runtime 上装配三个节点，五个包槽中为紧急消息预留两个，日志节点配额为两个。模拟链路同一时刻持有一帧，每个 tick 最多接纳一帧，下一 tick 交付。两端每轮各做一个工作单位。已有的 96 B 后台块完成后，两条新控制指令拿到最早的两个发送机会，从入队起分别在第 2、3 tick 生效。调度突发上限为 3，第四个机会发最早的日志。另一条控制到达时年龄为 4，超过配置上限 3，业务没有执行。此结果可约束软件调度，对板上毫秒延迟的换算取决于最慢的不可抢占帧、驱动和实际时钟。

```sh
cmake --preset host
cmake --build --preset host
ctest --preset host --no-tests=error
./build/host/examples/xlink_network --secure
./build/host/examples/xlink_capacity
cmake --preset tiny
cmake --build --preset tiny
python tests/integration/test_profiles.py --full-peer build/host/tests/xlink_profile_peer --tiny-peer build/tiny/tests/xlink_profile_peer
```

## 板级验收

部署产品时，按真实总线速率、仲裁、负载、半双工换向和丢包率，测控制端到端最坏延迟与抖动。验证 CAN 收发器、BLE 连接间隔、LoRa 空中时间、SPI 片选、USB、DMA 撤回和缓冲复用。将 Flash 擦写、逐页断电、启动选择、防回滚和凭证配置纳入对应板卡及 Bootloader 的验收。上面的 CPU、内核、套接字和文件持久化结果分别覆盖其对应软件边界。
