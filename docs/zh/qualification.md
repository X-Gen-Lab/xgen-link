# 验证、资源占用与交付边界

一颗 512 B SRAM 的 MCU 可以上报传感器读数。给一个节点加上可靠 RPC，还需要为请求、回复重放和调度预留空间。先选接近产品的工作负载，再用最终 ELF、工作区查询和栈观测分别核算。

## 三种处理器执行同一端点

[Tiny RPC 示例](https://github.com/X-Gen-Lab/xgen-link/blob/28f5d0f/examples/flagship/tiny_endpoint.c)在 ATmega328P、MSP430 和 Cortex-M0 上接收两次相同的请求。服务回调执行一次，节点先发送结果，再从历史槽重放同一份回复。配置为一个节点、一个接口、一个对端、一个回复历史槽、两个 64 B 包槽和 8 B 请求及回复上限，服务端使用停等。另列的 [ATtiny85 遥测示例](tiny-leaf.md)使用 SPI 采样指令与尽力交付的 DATA，通过 Wire 和 SPI 绑定直接收发。

| 目标和工作负载 | 镜像大小（B） | 静态 RAM（B） | 观测栈（B） |
| --- | ---: | ---: | ---: |
| ATtiny85 · SPI 遥测 | 3,022 Flash | 87 | 174 |
| ATmega328P · RPC | 19,420 Flash | 620 | 502 |
| MSP430 · RPC | 19,634 `text` | 920 | 未测 |
| Cortex-M0 · RPC | 11,399 Flash | 736 | 904 |

```{figure} figures/resource-sram.svg
:alt: 两行依次表示静态区、观测栈和其余 SRAM。ATtiny85 为 87、174、251 B，ATmega328P 为 620、502、926 B。

每条宽度代表该芯片的全部 SRAM。左段为静态区，斜纹段为本次执行观察到的栈，右段是供其他负载与余量分配的空间。
```

参考源码为 `28f5d0f`，使用 Tiny、MinSizeRel 和链接时节回收。更换工具链后，可在下表对应的执行环境复核镜像。静态 RAM 取 `data + bss`，已包含示例实际预留的工作区。

| 构建与执行环境 | 最终 ELF 的 `text / data / bss`（B） | Runtime / Messenger 工作区（B） |
| --- | --- | --- |
| ATtiny85 · avr-gcc 7.3.0 · simavr 1.6 | 3,022 / 0 / 87 | 直接使用 Wire + SPI |
| ATmega328P · avr-gcc 7.3.0 · simavr 1.6 | 19,336 / 84 / 536 | 374 / 120 |
| MSP430 · TI GNU 9.3.1 小内存模型 · GNU 指令集模拟器 | 19,634 / 346 / 574 | 379 / 122 |
| Cortex-M0 · Arm GNU 14.3.1 · QEMU micro:bit | 11,399 / 0 / 736 | 461 / 168 |

AVR 的 Flash 包含代码与初始化数据的装载副本。MSP430 的统一仿真地址空间含主机 I/O，部署时按所选芯片重新链接并读取 Flash 区段。Cortex-M0 从栈顶 `0x20004000` 到最低 SP `0x20003c78` 共 904 B。栈观测包含示例回调和输出。板上的中断嵌套、任务栈和实际驱动需在产品负载下另测。

同一 ATmega328P RPC 镜像中，`avr-nm` 将 2,626 B 归入 `xlink_messaging_receive`，1,994 B 归入接纳函数 `admit`，1,426 B 归入 `xlink_runtime_poll`，1,000 B 归入 `xlink_runtime_requirements`，858 B 归入 `xlink_messaging_poll`。符号大小包含内联代码。评估裁剪的 Flash 收益时，用相同工具链、业务入口和链接参数分别构建两个配置，再比较最终镜像。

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
ctest --preset host -R '^behavior\.(wire|control_load)$|^integration\.(installed-sdk|signed-ota-cli|heterogeneous-rpc|protected-multihop)$' --no-tests=error --output-on-failure
```

下列 AVR 命令使用独立构建目录，需安装 `avr-gcc`、`avr-libc`、AVR binutils、simavr 及其开发头文件。`size` 读取最终 ELF，`nm` 按十进制列出带内联代码的符号，观测程序记录执行期间的最低 SP。

```sh
cmake -S . -B build/avr -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/avr.cmake -DCMAKE_BUILD_TYPE=MinSizeRel -DXLINK_PROFILE=tiny -DXLINK_BUILD_EXAMPLES=ON
cmake --build build/avr --target xlink_tiny_endpoint
python scripts/ci/firmware.py avr build/avr/examples/xlink_tiny_endpoint
avr-size build/avr/examples/xlink_tiny_endpoint
avr-nm --print-size --size-sort --radix=d build/avr/examples/xlink_tiny_endpoint
cc tests/integration/firmware/avr_stack.c -lsimavr -o build/avr/stack-observer
build/avr/stack-observer build/avr/examples/xlink_tiny_endpoint
```

MSP430 和 Cortex-M0 使用独立构建目录、各自的工具链以及对应的 `firmware.py` 目标。参数分别为 `msp430` 和 `arm`。对 Cortex-M0，可在 QEMU 的 micro:bit 命令中加入 `-accel tcg,one-insn-per-tb=on -d cpu,nochain -D arm-trace.log`，从指令记录中提取 RAM 内最低的 R13。ATtiny85 的引脚和 ADC 验证使用[遥测端点的复现命令](tiny-leaf.md)。

## 集成验收

| 读者任务 | 通过时观察到什么 |
| --- | --- |
| 按 [Wire 布局](wire.md)实现解码 | [`behavior.wire`](https://github.com/X-Gen-Lab/xgen-link/blob/28f5d0f/tests/behavior/test_wire.c) 逐字节匹配独立的 25 B 固定向量，解出含零字节的载荷，并核对边界输入。 |
| 安装 SDK 后接入一个项目 | `integration.installed-sdk` 将安装目录移位，由独立消费者编译和运行 C11、C++17 程序，并检查缺失组件的拒绝结果。 |
| 通过中继访问远端节点 | `integration.heterogeneous-rpc` 与 `integration.protected-multihop` 在宿主上分别执行明文与受保护的 Classic CAN → COBS 远端 RPC，并完成同芯片模型上的本地 RPC。 |
| 在 [OTA](ota.md) 中断后恢复 | [`integration.signed-ota-cli`](https://github.com/X-Gen-Lab/xgen-link/blob/28f5d0f/tests/integration/test_ota_cli.py) 通过 UDP 写入并确认 53 B 后终止 C 进程。重启后按持久进度续传、验签和激活。另一份映像签名损坏时保留原来的启动选择。 |

复核跨档位丢包时，分别构建 Tiny 和 Full 两个可执行文件。测试交换请求端与应答端的角色，每个方向发送两次 RPC，丢掉首个回复，让毫秒时钟回绕。预期每个方向各有一次重传、一次重复回复和两次完成。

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
