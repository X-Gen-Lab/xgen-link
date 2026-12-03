# 裸机、FreeRTOS 和 Zephyr 执行者

同一套 C 接口可以在主循环、任务或线程中运行。每个 Runtime 和挂接的 Messenger 由一个 owner 串行推进。{c:func}`xlink_executor_step` 轮转这些对象，每访问一次消耗一个工作预算，空轮询也计入预算。{c:func}`xlink_executor_deadline` 给出距下一次协议工作的相对毫秒数，owner 取它与驱动、应用截止时间的最小值后等待。

| 执行环境 | 谁推进协议 | 外部事件怎样进入 |
| --- | --- | --- |
| 裸机 | 前台主循环 | ISR 或 DMA 只发布就绪事件，主循环消费队列 |
| FreeRTOS | 通信任务 | 其他任务或允许的 FromISR 入口投递有界队列 |
| Zephyr | 示例的 main 线程 | 内核定时器以 `K_NO_WAIT` 投递，由线程消费 |
| Linux | 进程事件循环 | 合并描述符就绪和协议截止时间 |

8/16 位芯片读取由中断更新的多字节时钟时，需要一致快照。同一部署使用一套单调毫秒时钟，有效比较间隔小于 2³¹ ms。驱动回调耗时、IRQ 延迟和 DMA 持有时间各自计入板级预算。[接入 MCU 端口](porting.md) · [任务和节点的状态归属](architecture.md)

## 同芯片两个节点的内核实例

`examples/os/owner.c` 为两个内核复用同一份 C11 部署。一个 runtime 通过调用者工作区承载节点 10 和 11，两个方向分别投递一条消息。owner 先推进最多四个协议工作单位，再按最早协议或应用截止时间从内核邮箱等待下一条事件。业务使用静态队列，示例在一秒内完成双向交付并销毁 runtime。两个节点的回调都在 owner 中串行执行。

FreeRTOS 的两个任务通过静态队列通信。低优先级任务复制两次事件，高优先级 owner 是唯一调用协议 API 的任务。应用使用 1 kHz tick，模拟器使用 GCC_POSIX port 和 V11.2.0 的静态内存内核配置。板上 IRQ 若需唤醒 owner，应当使用该端口允许的 FromISR 队列或通知操作，并满足内核调用所要求的中断优先级。

Zephyr 使用 main 线程作为 owner，内核定时器在时钟中断上下文向有界消息队列提交事件。回调使用 `K_NO_WAIT`，owner 使用 `k_uptime_get_32()` 和有限等待。native_sim/native/64 可执行程序在检查两条交付后返回状态。移植到具体板卡时，驱动中断可沿用同一事件边界，外设收包、发送排空及协议回调均由其 owner 驱动。

## 在 Linux 上复现

FreeRTOS 需要 Git、CMake、Ninja、C 编译器和 pthread。将命令中的依赖目录换成本地已准备的 checkout。

```sh
git clone --branch V11.2.0 --depth 1 https://github.com/FreeRTOS/FreeRTOS-Kernel.git /tmp/xlink-freertos
cmake -S examples/os/freertos -B build/freertos-sim -G Ninja -DFREERTOS_KERNEL_PATH=/tmp/xlink-freertos
cmake --build build/freertos-sim
build/freertos-sim/xlink_freertos
```

Zephyr native_sim 使用 Linux 主机工具链、CMake、Ninja、DTC、gperf 以及 Zephyr 的 Python 基础依赖。

```sh
git clone --branch v4.2.0 --depth 1 https://github.com/zephyrproject-rtos/zephyr.git /tmp/xlink-zephyr
python3 -m venv /tmp/xlink-zephyr-env
. /tmp/xlink-zephyr-env/bin/activate
pip install -r /tmp/xlink-zephyr/scripts/requirements-base.txt
export ZEPHYR_BASE=/tmp/xlink-zephyr
export ZEPHYR_TOOLCHAIN_VARIANT=host
cmake -S examples/os/zephyr -B build/zephyr-sim -G Ninja -DBOARD=native_sim/native/64
cmake --build build/zephyr-sim
build/zephyr-sim/zephyr/zephyr.exe
```

这两个程序检验真实内核的任务调度或定时器、等待唤醒、队列寿命和本机多节点协议交付。POSIX 模拟器的宿主线程和 native_sim 的模拟时钟各自有独立的执行成本。板级中断屏蔽、驱动最坏执行时间、任务栈高水位和控制周期抖动须由实际板级测试给出。

## 8 位、16 位和 32 位固件回归

CI 的 targets 矩阵用同一份 Tiny RPC 应答固件分别在 simavr 的 ATmega328P、GNU 模拟器的 16 位 MSP430 small model 和 QEMU 的 Cortex-M0 上运行。每项交叉链接后打印目标工具的 ELF section size，并检查程序通过真实收发入口重放请求后的结果标记。MSP430 和 Cortex-M0 同时要求模拟器成功退出。ATmega328P 的 UART 测试在读到完成标记后主动停止模拟器。模拟得到的运行结果及链接规模分别对应本次工具链与固件配置。

MSP430 的 GitHub 工作流从 TI 下载 Linux x86-64 GCC 9.3.1.11，在解包前校验 TI 同一下载条目公布的 SHA-256。已取得同一发行归档时可通过 `MSP430_TOOLCHAIN_ARCHIVE` 走相同的离线摘要校验。具体归档 URL、摘要及三个目标各自的工具链配置记录在 `.github/workflows/ci.yml` 和 `cmake/toolchains/`。本地已安装相同工具链的调用者，将 `msp430-elf-gcc` 和 `msp430-elf-run` 加入 PATH 后可直接执行以下命令。[TI MSP430 编译工具](https://www.ti.com/tool/MSP430-GCC-OPENSOURCE)

```sh
cmake -S . -B build/msp430 -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/msp430.cmake -DCMAKE_BUILD_TYPE=MinSizeRel -DXLINK_PROFILE=tiny -DXLINK_BUILD_EXAMPLES=ON
cmake --build build/msp430 --target xlink_tiny_endpoint
msp430-elf-size build/msp430/examples/xlink_tiny_endpoint
python3 scripts/ci/firmware.py msp430 build/msp430/examples/xlink_tiny_endpoint
```
