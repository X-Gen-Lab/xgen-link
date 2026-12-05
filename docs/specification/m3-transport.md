# M3 · CAN 单跳传输与实时预算

一份 74 B 后台回复刚开始发送，51 B 的控制样本就已经就绪。两者共享 Classic CAN，哪个先交付取决于发送器能在哪个帧边界重新选择，以及接收器是否留有独立的重组空间。`xlink::can` 实现这个单跳合同。要把收到的记录交付给具体节点，`xlink::endpoint_can` 负责将它接入已授权的本地 Flow。[English](en/m3-transport.md) · [传输接口](../zh/api.md#api-can) · [端点接口](../zh/api.md#api-endpoint) · [M0 单跳合同](009-transport.md)

![在假设每帧 160 微秒的 Classic CAN 模型中，单上下文按序发 19 个后台帧和 13 个控制帧。双上下文发出第一个后台帧后让控制样本先完成，再发剩余 18 个后台帧。](figures/m3-timeline.svg)

## 从源码运行

在仓库根目录构建示例和主机测试。库需要 C11 编译器和 CMake 3.21 或以上。下列验收还使用 Python 3.10 或以上和 C++17 安装包消费者。默认构建包含本地内核、独立 Codec、单跳传输和端点接入。Linux 另含 SocketCAN 端口。[调度示例](../../examples/can/main.c) · [安装包配置](../../cmake/XLinkConfig.cmake.in)

```sh
cmake -S . -B build/transport -DXLINK_BUILD_EXAMPLES=ON -DXLINK_BUILD_TESTS=ON
cmake --build build/transport
./build/transport/examples/xlink_transport_schedule
ctest --test-dir build/transport --output-on-failure --no-tests=error
cmake --install build/transport --prefix "$PWD/build/transport-sdk"
```

示例把两份长度固定的记录交给生产发送器，复制邮箱每接纳一帧就推进模型时钟。输出中 B 表示后台帧，C 表示控制帧。最后一行由独立的 Compact 准入计算生成。

```text
contexts=1 frames=BBBBBBBBBBBBBBBBBBBCCCCCCCCCCCCC control_latency_us=4960
contexts=2 frames=BCCCCCCCCCCCCCBBBBBBBBBBBBBBBBBB control_latency_us=2080
compact channel_us=480 adoption_us=2380 slack_us=2620
```

把 `CMAKE_PREFIX_PATH` 设为安装目录。需要把记录交付给具名 Flow 的应用按下例链接 `endpoint`。只做帧调度和重组的驱动或工具可单独请求 `transport`，只读写协议字节可单独请求 `codec`，同芯片分发可单独请求 `kernel`。[源码依赖](002-architecture.md) · [M2 本地交付](m2-kernel.md)

```cmake
find_package(XLink 3 CONFIG REQUIRED COMPONENTS endpoint_can)
target_link_libraries(app PRIVATE xlink::endpoint_can)
```

## 两种上线路径

| 静态通道 | 帧中携带的内容 | 接收端的交付条件 |
| --- | --- | --- |
| Compact 控制样本 | 一张扩展 ID 的 Classic CAN 数据帧。8 B 数据区装下小端 u32 序号和 4 B 速度值，3 位优先级与 26 位映射键来自部署 | 受信清单恢复源、目标、Schema 和代次。部署证明时效与旧帧驻留。M2 端点在实际接纳时更新 SAMPLE 序号游标 |
| Canonical A | 逐跳记录在 Classic CAN 或 CAN FD 上发送。每段 4 B 头依次是首末标志、u8 transfer ID、小端 u16 首段总长或续段字节偏移。Classic/FD 每段最多承载 4/60 B 记录 | 每个活动接收通道拥有自己的槽。偏移顺序、长度、末段以及 FD 的合法 DLC 和零填充均须有效，完整记录通过端点校验后再进入本地队列 |

以控制、请求和回复的固定记录为例，在经典 CAN 上，51、71、74 B 分别占 13、18、19 帧。在 CAN FD 上分别为 1、2、2 帧。记录长度包含逐跳信封，数据区的 DLC 字节包含尾部填充。各值均可与 M1 的逐字节记录对照。[分段与 DLC 向量](../../tests/research/m1/transport/vectors.json) · [Canonical 编码基线](007-canonical-encoding.md) · [紧凑映射](008-compact-encoding.md)

节点清单末尾的 `peer_count` 项是受信远端引用。出站 Flow 从本地源发往已声明的远端，`xlink_transport_endpoint_encode` 生成完整记录。入站单跳记录经过 `xlink_transport_endpoint_accept` 校验并由 `xlink_kernel_ingress` 复制到本地目的节点的槽。稍后 `xlink_kernel_step` 才调用端点。需要源龄时，清单要给出原始采样到首帧接纳的已证上界，重组与重试继续消耗剩余寿命。要求端到端鉴别或线上源时标的 Flow 将被当前明文表示拒绝。[端点接口](../../include/xlink/bindings/can/endpoint.h) · [Canonical 编解码接口](../../include/xlink/codec/canonical.h) · [节点代次](006-identity.md)

只有一个固定遥测发布者的微小设备，可用 `xlink_transport_compact_publish`。它在受信的静态绑定上核对两端代次与 4 B SAMPLE 形状，将 8 B Classic 帧交给同步复制端口。发送队列深度为零。若驱动忙，所有权留在生产者，可用原序号和原始样本重试。发布频率、停止入口和驱动队列排空由产品负责。这一路径适用于免时钟、尽力发送的遥测。[单帧发布端](../../include/xlink/bindings/can/publisher.h)

## 一帧发完以后谁持有字节

每个接口由一个执行者拥有收发状态。发送清单为每通道提供一个槽，`max_active` 限制接口上的活动记录数。发送器在每帧边界从可服务的通道中选择最小的扩展 CAN ID。驱动可写事件通过 `xlink_transport_tx_writable` 唤醒通道，异步最后访问通过 `xlink_transport_tx_complete` 归还借用。每次 `xlink_transport_tx_step` 把驱动交接尝试、到期处理或释放通知各算一个工作项。事件循环登记唤醒后再用 `xlink_transport_tx_next` 检查就绪状态，避免事件落在检查和睡眠之间。[发送接口](../../include/xlink/bindings/can/tx.h)

| 边界 | 调用方可以观察到什么 |
| --- | --- |
| 提交整份记录 | 已激活通道须满足每方向的记录长度、并发额度、到达速率和寿命。COPY 在接纳时保存完整字节。生产者 BORROW 期间，原存储维持只读，直到约定完成通知 |
| 驱动忙 | 驱动没有消费该帧。保留记录、字节与光标。执行者收到可写事件后继续。其他可用通道仍能获得服务 |
| 驱动接纳 | 驱动完成复制后，传输层可以复用帧缓冲。异步借用时，接口保留帧缓冲至匹配的本地接口、绑定代次及票据序号报告最后访问。取消会关闭后续发送，驱动仍持有的字节继续有效 |
| 完整记录遇到接收端背压 | 检查 `consumed`。已将末帧复制入完整槽时，即使端点返回 BUSY，驱动也可交回该帧。执行者重试同一份完整记录，沿用最初截止时刻。在槽接纳前被拒绝的输入仍由驱动持有 |
| 停止或换代 | 先关闭新入口，排空旧发布者、驱动读取、完成通知和回调。两端确认映射、排空屏障与最大驻留时间后才能复用隐式通道身份。若该通道观测到的旧帧晚于声称的最后释放时刻加驻留上界，接收端拒绝该隔离证明 |

接收端通过 `xlink_transport_rx_feed` 输入物理帧，上层重新可写时通过 `xlink_transport_rx_service` 重试。`xlink_transport_rx_next` 给出最早仍占槽通道的 CAN ID 和原到期时刻，即使再无新帧，执行者也能在到时回收半包或完整记录。每一段按所在通道区分 u8 transfer ID。同一传输内重复的已接收前缀保留进度和原截止时刻。错位或冲突只终止受影响的记录。短序号的可用窗口必须严格小于半区 128，在途旧帧驻留和接收静默期间可发生的最大发起数必须落在窗口内。重组超时时刻取等即到期。[接收接口](../../include/xlink/bindings/can/rx.h) · [执行与唤醒](012-execution-model.md) · [停止与排空](015-lifecycle.md)

## 两个时延数字回答不同的问题

**控制记录何时传完。** 图中 B 是后台回复，C 是控制样本。第一帧占用 0–160 µs，C 在 160 µs 释放。每帧按 160 µs 计，允许一个复制邮箱，假设无其他流量、无错误重发、帧之间无供帧空隙。单上下文要等 19 个后台帧全部发送，C 在 5,120 µs 完成，从自身释放算是 4,960 µs。双上下文在第一帧后选择 C，13 帧到 2,240 µs 完成，释放至完成为 2,080 µs。两条路径都发送 32 帧。[M1 调度实验](../../tests/research/m1/transport)

双上下文按记录总长同时占用 74 + 51 = 125 B，每个方向最多两个在途描述符。单上下文相应为 74 B 和一个描述符。在双上下文轨迹上，接收端实际追加字节的峰值仍是 74 B。生产清单给每个接收通道分配独立静态槽，单独把 `max_active` 降为 1 只会限制同时接纳的记录数。决定常驻 SRAM 时，还需计入清单内已装配的缓冲、状态、驱动和对齐。[固定输入与高水位](../../tests/research/m1/transport/vectors.json)

**控制任务最晚何时采用。** 另一份准入计算使用 100 Hz、4 B 的 Compact 控制样本，1 Mbit/s 下单帧预算 160 µs，截止和寿命均为 5,000 µs。有一个可阻塞的低优先级帧，一个周期 20,000 µs、突发 1、抖动 0 的高优先级流。信道上界从 320 µs 迭代到 480 µs 并收敛。再计入源处理 300、供帧 200、目的接收与投递 400、任务采用 1,000 µs，得到端点接纳 1,380 µs、采用 2,380 µs、余量 2,620 µs。配置缺少一项必要上界时，本次预算返回未证实。推算时延恰好等于截止也会被拒绝。[M0 准入算法](010-qos.md) · [预算的独立输入](../../tests/vectors/budgets.json) · [生产预算接口](../../include/xlink/transport/budget.h)

`xlink_transport_admit` 适用于单个在途作业，要求截止间隔不大于业务周期。输入应包括无法越过的 FIFO 帧数与单帧成本、已有积压上界，以及每个高优先级流的周期、突发、抖动和成本。记录每次重新仲裁都要再次计入阻塞和干扰。缺少 FIFO 上界时传入空的依据指针，返回 `XLINK_UNSUPPORTED`。已知前方没有帧则可填零。达到截止返回 `XLINK_TIMEOUT`，64 轮内无法证明收敛返回 `XLINK_EXHAUSTED`。仅成功时写入输出。[C 语言验收用例](../../tests/contract/test_transport_budget.c)

## 复验范围

主机互操作测试将六份 M1 固定 Canonical 记录与生产收发路径双向对照，并覆盖 Classic 和 FD 从 1 B 到 65,535 B 的记录边界。比较对象包含每一帧的全部字节及物理 DLC。独立编解码测试只链接 Codec，核对字段、字节和错误返回。端点集成测试另外检查静态 Flow、两端代次与定时接纳。安装包验收在各自独立的 C/C++ 工程中请求原始传输、端点和 Linux 端口，核对组件的实际依赖。[安装包测试](../../tests/integration/install.cmake) · [编解码合同](../../tests/contract/test_codec.c) · [帧向量](../../tests/integration/test_transport_vectors.py) · [端点向量](../../tests/integration/test_transport_endpoint.py)

Linux 上的单跳帧收发工具可只请求 `socketcan_transport`，它通过 `can` 使用帧绑定。要经 SocketCAN 接入本地节点，应用同时请求 `COMPONENTS endpoint_can socketcan_transport`，向应用链接 `xlink::endpoint_can` 和 `xlink::socketcan_transport`。适配器借用调用方已配置的 CAN_RAW 文件描述符，读写均非阻塞。常规测试以 Unix 数据报 socketpair 核对 Linux 帧 ABI。具备现成 `vcan0` 的 Linux 环境可执行下列测试，经两个 CAN_RAW socket 发送和接收 Classic 与 FD 帧。启用 FD 的 vcan MTU 为 72 B。在 Linux 6.12.113 的 vcan 上，两套本地内核收发一个 256 B SAMPLE，需 76 个 Classic 帧或 6 个 FD 帧，4 B Compact 样本则需一个 Classic 帧。成功写入表示 Linux 内核接管该数据报的副本。[可复现的 CI 网络命名空间](../../.github/workflows/ci.yml) · [SocketCAN 夹具](../../tests/integration/transport_socketcan.c) · [Linux 适配器](../../include/xlink/ports/linux/socketcan.h)

```sh
./build/transport/tests/xlink_transport_socketcan vcan0
```

## 固件资源占用

目标测试将 M1 的两份完整记录经生产发射器送入接收器，以同一份有界负载分别链接 Classic 与 FD 镜像。模拟驱动与 MCU 模拟器能观察帧选择、接收重组、Flash、静态 SRAM 和已执行路径的栈。Classic 的后台/控制帧分别占 150/103 个 DLC 数据字节，FD 占 84/64 B。FD 的后台首帧先追加 60 B，再同时保存完整控制记录 51 B，实际追加高水位为 111 B。该次 FD 控制只占一个调度机会，耗时取决于实际仲裁和数据波特率。换用 FD 时，组帧临时区与驱动复制邮箱各从 8 B 增到 64 B。每个镜像的 ABI、工具链、构建输入和链接符号都在原始记录中。[交错收发固件](../../tests/resources/transport/interleaved.c) · [AVR 测量](../../tests/resources/transport/avr.json) · [Cortex-M0 测量](../../tests/resources/transport/arm.json) · [测量入口](../../tests/resources/transport/measure.py)

另用 TI MSP430 GCC 9.3.1.11 构建 Classic 双通道、FD 双通道和 Compact 接收镜像。三份 ELF 均已在 GNU MSP430 16 位模拟器中运行并正常退出，CI 保留 ELF 和 map。下表的栈读数来自 AVR 和 Cortex-M0 的栈指针观测。[跨 ABI 的 CI 作业](../../.github/workflows/ci.yml)

复建下表目标需 Ninja、AVR GCC 和 avr-libc、simavr 开发包、Arm GNU 裸机工具链及带 micro:bit 机器模型的 QEMU。命令保留成功链接的 ELF 和 map、模拟器观测及目标 JSON。

```sh
python3 tests/resources/transport/measure.py all --output build/m3-transport
```

| 独立镜像 | Flash（B） | 静态 SRAM（B） | 观测栈（B） | 扣除静态区和观测栈后 SRAM（B） |
| --- | ---: | ---: | ---: | ---: |
| ATtiny85 · Compact 发布 | 1,466 | 58 | 118 | 336 |
| ATtiny85 · Compact 直交接收 | 7,916 | 187 | 237 | 88 |
| ATmega328P · 双 Classic 通道 | 15,338 | 816 | 191 | 1,041 |
| ATmega328P · 双 FD 通道 | 15,334 | 928 | 191 | 929 |
| ATmega328P · Compact 接收 | 15,338 | 253 | 294 | 1,501 |
| Cortex-M0 · 双 Classic 通道 | 8,980 | 664 | 332 | 15,388 |
| Cortex-M0 · 双 FD 通道 | 8,988 | 776 | 332 | 15,276 |
| Cortex-M0 · Compact 接收 | 9,072 | 172 | 496 | 15,716 |

历史上用相同工具链和负载对比 SDK 2.0，SDK 2.1 的 Canonical 记录大小检查支持更多类型。它使 ATtiny85 直交接收增加 80 B Flash，ATmega328P 和 Cortex-M0 的完整 Compact 接收分别增加 86 B 和 72 B Flash。三个接收镜像的静态 SRAM 与观测栈保持原值。上表来自 SDK 3.0 的复建。[SDK 2.0 测量](https://github.com/X-Gen-Lab/xgen-link/blob/5b006bcf9bb7b502c87fd691eeb4e4de95696d88/docs/specification/m3-transport.md)

**512 B 叶节点。** 发布镜像计入驱动的 8 B 邮箱，验证陈旧代次被拒、忙后用原序号重试、复用输入后邮箱仍有正确帧。观测栈距离 128 B 栈分配只有 10 B。余下 336 B，扣除应用预留 128 B 和余量 144 B 后还有 64 B。直交接收镜像校验规范化的输入帧，交给 Compact 端点并运行延迟的 M2 回调，余下 88 B，达不到这组预留。完整 RX 状态机和 Compact 端点一起链接时，超出 ATtiny85 的 8 KiB Flash 上限 5,236 B。这些镜像采用 `-Os -fno-lto -mcall-prologues`。[发布固件](../../tests/resources/transport/publisher.c) · [接收固件](../../tests/resources/transport/compact.c)

**16 KiB Cortex-M0。** 按 M0 参考分配再保留 6,144 B 应用和 3,072 B 余量，扣除观测栈后，双通道 Classic/FD 镜像分别还余 6,172/6,060 B。夹具覆盖选定代码和模拟驱动，叠加其他节点、业务回调和中断嵌套须重新核算。2 KiB ATmega328P 表中列出可供产品继续分配的实测剩余值。[M0 资源分配](011-resource-model.md)

产品在 M8 接入实际控制器和收发器，测量邮箱优先级、IRQ/DMA 最后访问、错误重发、实际源龄、控制任务抖动与最坏时延。按所选硬件、负载和时钟重做准入。M3 的服务完成边界止于单跳，端到端可靠交付与多跳选路分别进入 M4 和 M5。[里程碑](README.md)
