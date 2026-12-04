# M7 · 异构机器人参考部署

一个 512 B SRAM 的叶节点发出速度样本，控制器采用后向 Linux 上报实际设定值。Linux 主机还可以向另一颗 MCU 写入配置，首份回复丢失时仍拿到同一笔操作的结果。两条路径都使用 SDK 的生产组件。每一段的输入和输出可以保存，便于定位数值、身份或路由从哪一跳开始发生变化。[四个参考部署的验收要求](001-requirements.md) · [English](en/m7-deployment.md)

![叶节点向控制器发送 Compact 速度样本，控制器通过 Linux 中继上报 Canonical 状态。主机经同一中继与配置 MCU 交换 RPC 请求与回复。](figures/m7-deployment.svg)

## 先在 Linux 上运行

准备 C11 编译器、CMake 3.21 或以上及 Python 3.10 或以上。从仓库根目录构建示例，再用一个独立目录保存本次运行的记录。

```sh
cmake -S . -B build/m7 -DXLINK_BUILD_EXAMPLES=ON
cmake --build build/m7 --parallel 4
python3 examples/robot/run.py --build build/m7 --output build/m7-native
```

默认运行输出以下两行，最后给出本次 `trace.json` 的路径。

```text
Linux adopted sequence 16909060: -100 mm/s, 45 mrad/s
Commissioning request, retry and matched response completed over loopback-udp
```

输出目录须为空或尚未创建。主机模式把所有角色编译为原生程序。使用 `--emulated` 时，三个 MCU 角色分别在 simavr 或 QEMU 执行，驱动邮箱通过文件交接实际字节。两种模式都运行 Linux 上的路由器、UDP 套接字和 RPC 客户端。原始文件保存一份 CAN 数据区或完整的 Canonical 记录。[部署入口](../../examples/robot/run.py) · [节点与端点地址表](../../examples/robot/topology.h)

| 查看哪个文件 | 可以核对什么 |
| --- | --- |
| `leaf.bin`、`status.bin`、`routed-status.bin` | 从八字节原始样本，到控制器采用后新生成的状态，再到经过一跳的主机输入。 |
| `request.bin`、`retry.bin` 和对应的 `routed-*.bin` | 客户端重试保留了原始请求身份。能将每个请求的端到端内容与逐跳信封分别比较。 |
| `reply.bin`、`routed-reply.bin`、`trace.json` | 端点实际生成的回复、主机收到的副本，以及本次部署的操作结果和各记录摘要。 |

## 从 8 个字节到控制器状态

| 交接点 | 实际值与责任 |
| --- | --- |
| 叶节点 → 受信单跳 | 扩展 CAN ID 为 `0x08000123`。数据区 `04 03 02 01 85 ff 2d 00` 包含序号 `0x01020304`、线速度 −123 mm/s 和角速度 +45 mrad/s。端点、Schema 和代次来自静态绑定。 |
| 控制器的采用回调 | 在业务读取时检查 T2 源龄。参考应用把线速度限制在 ±100 mm/s，角速度保持 +45 mrad/s。因此它采用的四字节值为 `9c ff 2d 00`。 |
| 控制器 → Linux | 控制器以自己的节点 `0x0102`、端点 `0x41` 发布一条 51 B Canonical SAMPLE。目的为 `0x0201/0x51`，代次 9 → 11。中继将跳数 2 减至 1，主机可以从状态和序号核对这一次采用。 |

Compact 单帧使用静态通道提供的时间证据。控制器的 T2 源龄从受信的采样至接收锚点的驻留上界起算，随后加上在本机队列里等候的时间。采用时源龄上界必须严格小于 5,000 µs。参考模型中，源处理 300 µs、供帧 200 µs 和信道 480 µs 使接收锚点的年龄上界为 980 µs。再计入交付 400 µs 和任务采用 1,000 µs，总界为 2,380 µs。控制器在另一次尝试中撤销已入队样本的路径，采用回调拒绝该值。[叶节点发布](../../examples/robot/leaf/leaf.c) · [控制器采用](../../examples/robot/controller/controller.c) · [T2 时间证据](013-time-model.md)

## 跨中继配置和重试

配置事务位于域 1。Linux 节点 `0x0201/0x51` 以代次 11 发出请求，配置 MCU 的 `0x0103/0x61` 以代次 13 接收。返回方向交换两端身份。请求为 71 B，回复为 74 B，分别带有 2 B 业务值。它们各经过一次静态路由，端点检查身份与事务关联。[Linux 客户端](../../examples/robot/config/client.c) · [MCU 服务端](../../examples/robot/config/server.c) · [可靠 RPC](m4-delivery.md)

1. Linux 客户端在同一进程中保有一个在途槽。请求的业务值是绝对设定 1,200，按小端 u16 编成 `b0 04`。ATmega644P 服务端为结果预留一项历史。
2. 服务端处理请求后丢弃首份回复。在保留期内，另一个新请求遇到满历史，原结果仍可重放。
3. 以原始请求身份重试，服务端返回历史里的应答。Linux 用这份应答完成原事务。服务端副作用计数与客户端完成计数应各为一。

本部署预先信任回环或受控虚拟总线上的邻接关系，按静态表授权三个方向。需要跨不可信网络验证来源时，M6 提供安全关联、独立密码计数和端点策略复核。[安全合同及受保护路径](m6-assurance.md)

RPC 使用显式的逻辑时钟。首发和重试分别在 0 和 10,000 µs 产生。两次服务端入口分别在 8,500 和 18,500 µs 调用，客户端在 27,000 µs 取得匹配结果，早于事务的 30,000 µs 截止。每次复制交接后，对端执行者在第 8,500 µs 的约定时刻接纳。该时刻约束软件调度，链路必须提前备好字节。

## 切换中继的设备侧链路

同一个中继依次处理配置请求、重试、回复和控制器的状态。主机侧使用 IPv4 回环 UDP。设备侧的主用与备用路径使用独立端口。首份请求排队后，测试注入主路关闭事件，排空并关闭主用 UDP 套接字。因驱动队列上界未知，备用路径第一次申请时被拒。核对完整单程的资源和时限后，才在代次 2 启用。发送方持有的首份请求仍在原截止内，于是再次交给中继。这一份经备用链路送到服务端。随后，首份**回复**被丢弃，M4 客户端才因缺少结果重试同一笔事务。观测点是软件的链路关闭通知、逐跳转发结果和客户端完成回调。[路由器源码](../../examples/robot/relay)

默认备用路径也是回环 UDP。若指定 `--vcan`，备用路径改用 Linux Classic CAN。M3 分段绑定在每帧的 8 B 数据区内放入 4 B 控制字段和至多 4 B 记录数据，在邻端重组后校验完整记录。可在独立网络命名空间运行，命名空间随命令退出释放。以下命令需要提供 vcan 的 Linux 内核、`iproute2` 和 `util-linux`。接口创建后以当前用户身份运行角色。

```sh
sudo modprobe vcan
sudo unshare --net sh -ec '
  ip link set lo up
  ip link add xl-m7 type vcan
  ip link set xl-m7 mtu 16 up
  exec setpriv --reuid="$SUDO_UID" --regid="$SUDO_GID" --init-groups sh -ec "
    python3 examples/robot/run.py --build build/m7 --vcan xl-m7 --output build/m7-vcan
    python3 tests/integration/deployment/evidence.py build/m7-vcan --link xl-m7
  "
'
```

设备侧为最多 96 B 的记录计算备用路径预算。假定只有一个已提交、不可越过的传输单元，无其他干扰，另计 CPU 与调度共 400 µs。按 100 µs 一份记录计算，UDP 的设备侧上界为 600 µs。Classic CAN 每帧按 160 µs 计，96 B 分成 24 帧，设备侧上界为 8,080 µs。模型再为主机侧收发和切换交接分配 400 µs。

单段模型有 10,000 µs 的截止。合成后，UDP 与 CAN 的数据就绪上界分别为 1,000 µs 和 8,480 µs，两者均赶上对端约定的 8,500 µs 接纳时刻。该接纳时刻又严格早于 M4 每程的 9,000 µs 失效边界。CAN 路径距离接纳时刻仅余 20 µs。若合成上界为 8,501 µs，即使尚未到租期边界，也因错过接纳时刻而保持关闭。驱动 FIFO 未知时同样拒绝。虚拟总线实际承载 68 个 Classic CAN 帧，分别为请求 18、事务重试 18、回复 19、状态 13。在新建的专用接口中，校验器用 Linux TX/RX 计数分别核对此总数，并保存 `can-counters.json`。Linux 等待套接字的 2 s 上限用于结束一次无进展的测试。[单跳预算与前提](010-qos.md)

## 各处故障如何收束

| 注入的条件 | 验收观察 |
| --- | --- |
| 叶节点缺少旧绑定已排空的证明，随后驱动返回忙 | 保持关闭直到满足重绑条件。忙时保留同一序号及载荷，成功后邮箱持有八字节副本。 |
| 控制器后台槽用尽，或撤下一个本地节点 | 诊断节点 `0x0105` 的单槽返回忙。将其停止、排空并解绑后，兄弟节点 `0x0104` 仍从独立槽收到控制反馈。模型 CAN 邮箱中，两份后台分段之间的下一帧可发送反馈 `0x04000124`。 |
| 驱动前方 FIFO 深度未知，或样本等到时限才采用 | 未证实的路径不能取得该时限合同。源龄上界等于 5,000 µs 时不执行采用。 |
| 中继主路失效，已有一份数据排队 | 旧代工作按原路径失败。备用路径重新校验资源和时限后启用，重试的记录重新经过准入。 |
| 服务端已执行配置，但客户端没收到首份回复 | 服务器保留事务身份和结果。重试获得同一结果，业务执行一次。 |

(m7-resources)=

## 复验固件资源与边界

安装 AVR GCC、AVR libc、simavr 及其开发头文件，以及 Arm 裸机 GCC、Newlib、QEMU Arm、Ninja 和 pkg-config。Linux 上以下命令会运行两份 AVR 固件和一份 Cortex-M0 固件，并使用 Linux 客户端核对结果。每个目标目录保存 ELF、链接映射和分目标资源数据。[Linux CI 环境](../../.github/workflows/ci.yml)

```sh
python3 examples/robot/run.py --build build/m7 --emulated --output build/m7-cpu
python3 tests/integration/deployment/evidence.py build/m7-cpu
```

| 固件与可用 SRAM | Flash | 静态 SRAM | 观测栈 | 剩余 SRAM |
| --- | ---: | ---: | ---: | ---: |
| ATtiny85 叶节点 · 512 B | 1,632 B | 45 B | 119 B | 348 B |
| ATmega644P 配置服务 · 4,096 B | 17,446 B | 310 B | 657 B | 3,129 B |
| Cortex-M0 控制器 · 16,384 B | 15,188 B | 0 B | 1,544 B | 14,840 B |

参考数据可下载逐目标的 JSON，包含编译器、链接范围和观测栈。[ATtiny85 数据](../../tests/integration/deployment/leaf/reference.json) · [ATmega644P 数据](../../tests/integration/deployment/config/reference.json) · [Cortex-M0 数据](../../tests/integration/deployment/controller/reference.json)

这次参考构建使用 AVR GCC 7.3、Arm GNU 14.3、`-Os`，关闭 LTO。AVR 的模拟器从成功执行后的 SRAM 邮箱取出发送字节。ATmega644P 交叉构建将本次已路由的请求与重试作为输入放入镜像。Cortex-M0 固件在运行时通过 semihosting 读取本次叶节点输出，写回控制器自己的状态。可在结果目录的 `leaf/leaf.json`、`config/config.json`、`controller/controller.json` 查看本次工具版本和栈观测。[叶节点测量](../../tests/integration/deployment/leaf/run.py) · [配置端测量](../../tests/integration/deployment/config/run.py) · [控制器测量](../../tests/integration/deployment/controller/run.py)

叶节点扣除假设的 128 B 应用预留后余 220 B，其中模型要求保留 144 B。配置服务扣除假设的 1,536 B 应用预留后余 1,593 B，其中模型要求保留 512 B。这些预留是部署算例。Cortex-M0 的运行时和测试缓冲都在执行者栈上，因此静态 SRAM 为 0 B，观测栈包含这些状态。扣除假设的 6,144 B 应用预留后余 8,696 B，其中模型要求保留 3,072 B。

在 FreeRTOS POSIX 或 Zephyr native_sim 示例的 CMake 配置中加 `-DXLINK_DEMO_ROBOT=ON`，分别由生产者任务或定时器把 8 B 复制给所有者，由其执行同一控制器。示例输出 `FreeRTOS reference controller PASS` 或 `Zephyr reference controller PASS`。上述 Cortex-M0 数字来自裸机镜像。RTOS 部署须另计内核和任务栈。[FreeRTOS 示例](../../examples/multi_node/freertos) · [Zephyr 示例](../../examples/multi_node/zephyr)

Flash 按镜像链接范围统计，静态 SRAM 来自目标 ELF，栈按固件执行过程中观测到的最深位置统计。应用预留应从扣除静态区和观测栈后的空间中再分配。Linux 的 UDP 提交、虚拟 CAN 的帧交换和模拟器的 CPU 执行可复验协议行为。CI 的 `reference-robot` 产物包含该次运行的 trace、原始字节、ELF、映射和账本，可与参考值对照。实际总线负载、驱动邮箱深度、嵌套 IRQ/DMA、时钟误差、物理断链检测和执行器响应留在 M8 产品台架测量。[资源合同](011-resource-model.md) · [控制与安全边界](014-security-model.md)
