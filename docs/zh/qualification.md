# 验证、资源占用与交付边界

一颗 512 B SRAM 的 MCU 可以上报传感器读数。给一个节点加上可靠 RPC，还需要为请求、回复重放和调度预留空间。先选接近产品的工作负载，再用最终 ELF、工作区查询和栈观测分别核算。

## 三种处理器执行同一端点

[Tiny RPC 示例](https://github.com/X-Gen-Lab/xgen-link/blob/28f5d0f/examples/flagship/tiny_endpoint.c)在 ATmega328P、MSP430 和 Cortex-M0 上接收两次相同的请求。服务回调执行一次，节点先发送结果，再从历史槽重放同一份回复。配置为一个节点、一个接口、一个对端、一个回复历史槽、两个 64 B 包槽和 8 B 请求及回复上限，服务端使用停等。另列的 [ATtiny85 遥测示例](tiny-leaf.md)使用 SPI 采样指令与尽力交付的 DATA，通过 Wire 和 SPI 绑定直接收发。

| 目标和工作负载 | 镜像大小（B） | 静态 RAM（B） | 观测栈（B） |
| --- | ---: | ---: | ---: |
| ATtiny85 · SPI 遥测 | 3,022 Flash | 87 | 174 |
| ATmega328P · RPC | 19,420 Flash | 620 | 502 |
| MSP430 · RPC | 19,634 `text` | 920 | 468 |
| Cortex-M0 · RPC | 11,399 Flash | 736 | 904 |

```{figure} figures/resource-sram.svg
:alt: 两行依次表示静态区、观测栈和其余 SRAM。ATtiny85 为 87、174、251 B，ATmega328P 为 620、502、926 B。

每条宽度代表该芯片的全部 SRAM。左段为静态区，斜纹段为本次执行观察到的栈，右段是供其他负载与余量分配的空间。
```

跨架构端点的比较基线为仓库提交 `213d953`。四个镜像按 Tiny、`MinSizeRel` 和链接时节回收重新构建。静态 RAM 按目标 GNU `size` 的 `data + bss` 统计，包含示例预留的工作区。

| 构建与执行环境 | 最终 ELF 的 `text / data / bss`（B） | Runtime / Messenger 工作区（B） |
| --- | --- | --- |
| ATtiny85 · avr-gcc 7.3.0 · simavr 1.6 | 3,022 / 0 / 87 | 直接使用 Wire + SPI |
| ATmega328P · avr-gcc 7.3.0 · simavr 1.6 | 19,336 / 84 / 536 | 374 / 120 |
| MSP430 · TI GCC 9.3.1.11 小内存模型 · GNU simulator 9.1 | 19,634 / 346 / 574 | 379 / 122 |
| Cortex-M0 · Arm GNU 14.3.1 · QEMU 10.0.13 micro:bit | 11,399 / 0 / 736 | 461 / 168 |

AVR 的 Flash 含代码和初始化数据的装载副本。MSP430 使用 GNU `-msim` 的统一地址空间与控制台，其 ELF 的 `text + data` 为 19,980 B。实际 Flash 容量需用所选器件的链接脚本计算。

**468 B 的 MSP430 栈是怎样量出来的？** 模拟器记录每一次写 SP。启动代码将 SP 设为 `0xffc0`，执行期间的最低值是 `0xfdec`，`main` 返回到 CRT 时 SP 恢复到 `0xffc0`。这次执行的 3,949 次写入均在链接静态区末尾 `0x5548` 和栈顶之间。观测包含应答、重放和控制台输出。最低 SP 出现在 Wire 的 `validate_extensions` 调用编译器右移例程时，468 B 包含当时整条调用链。

ATmega328P 从进入 `main` 到 `_exit` 逐指令观测，SP 从 SRAM 顶端 `0x08ff` 最深降至 `0x0709`。Cortex-M0 从复位向量执行至半主机退出，以每条指令的 R13 取样，栈顶 `0x20004000`，最低 `0x20003c78`。这些深度对应已执行路径。中断嵌套、RTOS 抢占和驱动负载在实板上测量，执行时间上界（WCET）需要时钟和最坏路径的独立分析。

同一 ATmega328P RPC 镜像中，`avr-nm` 将 2,626 B 归入 `xlink_messaging_receive`，1,994 B 归入接纳函数 `admit`，1,426 B 归入 `xlink_runtime_poll`，1,000 B 归入 `xlink_runtime_requirements`，858 B 归入 `xlink_messaging_poll`。符号大小包含内联代码。评估裁剪的 Flash 收益时，用相同工具链、业务入口和链接参数分别构建两个配置，再比较最终镜像。

**在同一 Cortex-M0 上选择部署角色。** 以下三个独立 ELF 共用一次 Tiny 加 `XLINK_HAS_ROUTING=ON` 的构建、64 B 包上限、同一个启动与链接脚本、Arm GNU 14.3.1 的 `-Os` 和 QEMU micro:bit。每个入口链接所用的代码。这组镜像的 `data` 均为 0 B。

| 部署工作量 | Flash（B） | 静态 RAM（B） | 观测栈（B） | 静态 RAM 加观测栈（B） |
| --- | ---: | ---: | ---: | ---: |
| SPI 遥测叶节点 | 1,835 | 68 | 248 | 316 |
| 停等可靠 RPC 端点 | 11,483 | 736 | 904 | 1,640 |
| 双接口静态路由板 | 9,068 | 648 | 456 | 1,104 |

同一源码在 Ubuntu 24.04 CI 上使用 Arm GNU 13.2.1 和 QEMU 8.2.2 复测。按表中顺序，三个镜像的 Flash / 观测栈分别为 1,747 / 240 B、11,375 / 904 B 和 8,940 / 452 B。三项静态 RAM 与表中一致。产品预算应记录实际工具链版本。运行附件 `resources-arm` 包含 ELF、链接映射和栈记录。[CI 测量记录](https://github.com/X-Gen-Lab/xgen-link/actions/runs/47028019715/job/143985693822)

叶节点将固定样本编码为 8 B 遥测载荷，逐字节核对 68 B SPI 记录。静态区是发送缓冲，Runtime 和 Messenger 工作区均为 0 B。ATtiny85 的引脚、真实 ADC 指令和收发路径用上表的独立镜像测量。可靠端点通过一次业务处理和一次回复重放，工作区实需 461 B Runtime 和 168 B Messenger。相同端点在默认 Tiny 配置中占用 11,399 B Flash，编译允许路由后的同一入口增加 84 B。

路由板将分两次到达的 UART COBS 请求转发到 SPI，再把 SPI 回复送回 UART。首次 SPI 发送返回 `BUSY`，同一毫秒不重发，下一毫秒重试成功。两个出口逐字节核对独立样本，包括跳数只减一和逐跳 CRC。两条静态路由共享两个 64 B 包槽，Runtime 实需 398 B、预留 400 B。另有 67 B COBS 接收区、两个 68 B 出口缓冲和解析器状态。镜像含启动、测试样本和结果输出。实板 UART/SPI 驱动、DMA、IRQ 和业务任务另行预算。

## 每增加一项能力的 RAM 成本

运行 [`xlink_capacity`](https://github.com/X-Gen-Lab/xgen-link/blob/28f5d0f/examples/flagship/capacity.c) 可以区分每个 Runtime 共享的容量、每个节点独占的事务容量以及可选安全状态。下面是 x86-64 Linux Full、8 B 指针和 8 B 工作区对齐时的结果。每行只改同一基准的一个参数。

**共享 Runtime 基准为 817 B。** 它为一个节点预留容量，借用一个 MTU 为 256 B 的接口和一条静态路由，开启转发，64 B 和 256 B 两类包槽各一个。

| 改变什么 | 工作区增量（B） |
| --- | ---: |
| 多一个本地节点槽 | 104 |
| 多一个接口的可变状态 | 1 |
| 多一个 64 B / 256 B 包槽 | 176 / 368 |
| 多一条学习路由 / 多一条组报文去重记录 | 16 / 20 |

**每节点 Messenger 基准为 472 B。** 它包含两个各保留 32 B 载荷的在途槽、两个各保留 16 B 回复的历史槽和一个对端。可靠发起方保留原始载荷用于重传，接收方保留回复用于重放。[可靠交付](messaging.md)给出了在途和历史槽的寿命。

| 改变什么 | 工作区增量（B） |
| --- | ---: |
| 在途槽从两个增到三个 | 72 |
| 两个在途槽的载荷上限从 32 B 增到 64 B | 64 |
| 回复历史槽从两个增到三个 | 48 |
| 两个历史槽的回复上限从 16 B 增到 32 B | 32 |
| 对端从一个增到两个 | 16 |

例如，在同一接口上加入第二个相同配置的可靠节点，保留原有共享包槽，工作区字节数之和由 `817 + 472 = 1,289 B` 增至 `921 + 2 × 472 = 1,865 B`。将每个工作区分别对齐，再另计配置表、驱动、任务栈和安全状态。用目标 ABI 的 {c:func}`xlink_runtime_requirements` 和 {c:func}`xlink_messaging_requirements` 核算最终配置。

**端到端保护。** 完整网络包上限为 256 B 时，每端点的安全上下文、TX 临时区和 RX 临时区分别为 80、252、236 B，共 568 B。每个可信对端另占 32 B 可变状态，其中 16 B 用于已接收计数器高水位和 64 项重放窗口。一个对端合计 600 B，两个为 632 B。每个对端另有 40 B 可借用的只读配置。密钥、密码提供者和计数器持久化由部署单独预算。[安全状态与重启](security.md)

## 复现方式

在仓库根目录运行以下命令。宿主环境要求和两条 RPC 的预期输出见[第一次运行](quickstart.md)。先查看工作区的字节数和对齐，再选择实际需要验证的交付路径。

```sh
cmake --preset host
cmake --build --preset host
./build/host/examples/xlink_capacity
ctest --preset host -R '^behavior\.(wire|control_load|classic_can_load)$|^integration\.(installed-sdk|signed-ota-cli|heterogeneous-rpc|protected-multihop|uart-pty|single-route-recovery|alternate-route-rpc)$' --no-tests=error --output-on-failure
```

对同一个 Tiny RPC 端点，分别使用 AVR GCC 与 simavr 开发包、TI MSP430 GCC 9.3.1.11 含 GNU simulator、Arm GNU 工具链与 QEMU micro:bit。将已安装工具加入 `PATH` 后从仓库根目录运行。`--stack` 用对应的 `size` 读取最终 ELF，先验证业务成功，再检查观测期间的 SP 与链接静态区及栈顶的位置。

```sh
for cpu in avr msp430 cortex-m0; do
  cmake -S . -B "build/$cpu" -G Ninja --toolchain "cmake/toolchains/$cpu.cmake" \
    -DCMAKE_BUILD_TYPE=MinSizeRel -DXLINK_PROFILE=tiny -DXLINK_BUILD_EXAMPLES=ON
  cmake --build "build/$cpu" --target xlink_tiny_endpoint
  sim=$cpu
  if [ "$cpu" = cortex-m0 ]; then sim=arm; fi
  python3 scripts/ci/firmware.py "$sim" "build/$cpu/examples/xlink_tiny_endpoint" --stack
done
avr-nm --print-size --size-sort --radix=d build/avr/examples/xlink_tiny_endpoint
```

以下单次构建用于逐项比较三种工作量。保留当次的 `*.map`、ELF、编译器版本和每个镜像的观测输出。Cortex-M0 的跟踪要求 QEMU 支持 `tcg,one-insn-per-tb=on`。ATtiny85 的引脚及 ADC 命令见[遥测端点](tiny-leaf.md)。[固件观测源码](https://github.com/X-Gen-Lab/xgen-link/tree/main/tests/integration/firmware)

```sh
cmake -S . -B build/roles -G Ninja --toolchain cmake/toolchains/cortex-m0.cmake \
  -DCMAKE_BUILD_TYPE=MinSizeRel -DXLINK_PROFILE=tiny -DXLINK_HAS_ROUTING=ON \
  -DXLINK_BUILD_EXAMPLES=ON
cmake --build build/roles --target xlink_leaf_probe xlink_tiny_endpoint xlink_router_probe
for image in xlink_leaf_probe xlink_tiny_endpoint xlink_router_probe; do
  python3 scripts/ci/firmware.py arm "build/roles/examples/$image" --stack
done
```

## 集成验收

| 读者任务 | 通过时观察到什么 |
| --- | --- |
| 按 [Wire 布局](wire.md)实现解码 | [`behavior.wire`](https://github.com/X-Gen-Lab/xgen-link/blob/28f5d0f/tests/behavior/test_wire.c) 逐字节匹配独立的 25 B 固定向量，解出含零字节的载荷，并核对边界输入。 |
| 安装 SDK 后接入一个项目 | `integration.installed-sdk` 将安装目录移位，由独立消费者编译和运行 C11、C++17 程序，并检查缺失组件的拒绝结果。 |
| 通过中继访问远端节点 | `integration.heterogeneous-rpc` 与 `integration.protected-multihop` 在宿主上分别执行明文与受保护的 Classic CAN → COBS 远端 RPC，并完成同芯片模型上的本地 RPC。 |
| 通过串口访问同一芯片的两个节点 | `integration.uart-pty` 通过两个实际 PTY 以 115200 8N1 通信，转发器每次最多搬运 7 B。两轮启动共完成四次远程和两次本地查询，静默对端触发超时，关闭后恢复原终端设置。{ref}`串口台架 <uart-reference>` |
| 撤回主路并恢复通信 | `integration.single-route-recovery` 在模型 200 ms 返回 `XLINK_NOT_FOUND`。`integration.alternate-route-rpc` 在同一时刻将重试交给备用出口，266 ms 收到回复。两种配置的本地 RPC 均在 4 ms 完成，恢复主链后的新 RPC 均在 439 ms 成功。{ref}`参考部署 <reference-deployment>` |
| 在拥塞总线上交付控制指令 | `behavior.classic_can_load` 使用生产 Classic CAN 绑定。第一条控制在 tick 2 入队。96 B 日志一次发送时，接收端在 tick 36 判定该指令过期。日志分成三个 32 B 块时，同一指令在 tick 22 执行。{ref}`混合负载时序 <classic-can-control-latency>` |
| 在 [OTA](ota.md) 中断后恢复 | `integration.signed-ota-cli` 保留 UDP 首块 53 B 后重启、续传、验签及激活用例，错误签名须保留原启动选择。另在 BEGIN、WRITE、FINISH、ACTIVATE、ABORT 提交检查点前后分别终止设备进程，共十个位置。重启后读回偏移、暂存字节和启动选择，再重发丢失回复的操作。{ref}`检查点验收矩阵 <ota-checkpoints>` |

复核跨档位丢包时，分别构建 Tiny 和 Full 两个可执行文件。测试交换请求端与应答端的角色，每个方向发送两次 RPC，丢掉首个回复，让毫秒时钟回绕。预期每个方向各有一次重传、一次重复回复和两次完成。

同一命令还让 Tiny 和 Full 分别作发起方，在每个方向跨过两次会话换代。每端接纳 131,064 次本地采样，三代合计完成五次 RPC，丢失的两份回复从缓存重放，十二个迟到的旧请求、回复或遥测被拒绝。换代期间同一 Runtime 上的第二个节点仍成功交付四次。{ref}`会话与序号寿命 <messaging-session>`

```sh
cmake --preset tiny
cmake --build --preset tiny --target xlink_profile_peer
python tests/integration/test_profiles.py --full-peer build/host/tests/xlink_profile_peer --tiny-peer build/tiny/tests/xlink_profile_peer
```

**控制指令在拥塞期间何时生效？** [`behavior.control_load`](https://github.com/X-Gen-Lab/xgen-link/blob/28f5d0f/tests/behavior/test_control_load.c) 用五个共享包槽承载三种发送方，其中两个槽为紧急流量保留。日志节点配额为两条，调度突发上限为三。链路一次持有一帧，每 tick 接纳一帧并在下一 tick 交付，两端每次轮询各做一个工作单位。

一块已发送的 96 B 后台载荷先占用链路。它传完后，两条新指令获得最早的两个发送机会，分别在入队后第 2、3 tick 执行。第 4 个发送机会用于最早的日志。第三条控制指令到达时年龄为 4，超过上限 3，接收端丢弃。实板时间取决于总线仲裁、最长不可抢占帧和业务调度。

其他已记录的软件验证包括 FreeRTOS V11.2.0 POSIX 端口和 Zephyr 4.2.0 native_sim 的双节点调度、ROS 2 Jazzy 的双向话题及 TShark 4.4.19 对有效、损坏和截断报文的区分。Full 配置可运行 ASan 与 UBSan。宿主的 `xlink_properties` 分别以种子 1 至 9 运行，合计执行 9,216 个报文、9,216 组流输入和 576 个双运行时调度场景。Clang 19.1.7 的一次 11 秒 libFuzzer 记录在 2,048 B 输入上限下完成 190,294 次执行。相关平台和工具入口见[操作系统](os.md)和[主机工具](ecosystem.md)。

## 板级验收

把板卡版本、驱动与 Bootloader 版本、构建配置、时钟和负载与测量值一起保存。为当前产品规定可接受的时限、可用 SRAM 余量和升级恢复结果。[接口移植指南](porting.md)给出了所有权与停止顺序。

| 板上验证项 | 在目标系统保留的证据 |
| --- | --- |
| 实时控制 | 在规定的总线负载、丢包率与仲裁条件下，测量业务提交到设备生效的最大观测延迟和抖动。记录最长帧、半双工换向与采样边界。 |
| 资源与停机 | 在中断嵌套、DMA 收发和 RTOS 抢占下测栈水位。跟踪缓冲区的最后一次硬件访问及 IRQ 撤回，核对停机后复用时刻。 |
| 链路时序 | 按实际选用的链路观测 CAN 仲裁、BLE 连接间隔、LoRa 空中时间、SPI 片选或 USB 完成，记录满载下的背压。 |
| 固件与身份恢复 | 在擦除、写页、保存检查点和启动选择的边界切断供电。核对重启后的映像、已提交偏移、防回滚策略及持久凭证状态。 |
