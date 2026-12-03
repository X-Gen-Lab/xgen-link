# 把一个 MCU 串口接入 XLink

终端板上的节点 10 和 11 可以共用一个 UART，主机用同一端口 `0x0001` 分别查询两者的设备信息。[第一次运行](quickstart.md)展示带路由板的拓扑，本章先复现这条路径，再用可执行的串口程序把主机直连终端。

## 选档位和工作区

这个终端应答单播 RPC，Tiny 已包含所需协议功能。下面列出在全新构建目录选择 `XLINK_PROFILE` 时的默认能力。库的生产者用相应的 `XLINK_HAS_*` 选项覆盖可选能力，再把生成的配置头和库一起安装。产品按节点单独选择实际启用的业务和容量。

| 能力 | Tiny | Standard | Advanced | Full |
| --- | --- | --- | --- | --- |
| Wire、尽力单播、可靠单播、RPC | ✓ | ✓ | ✓ | ✓ |
| 签名 OTA 服务机制¹ | ✓ | ✓ | ✓ | ✓ |
| 发布订阅、块流、链路分段、紧凑 CAN | — | ✓ | ✓ | ✓ |
| 转发、设备目录、端点认证加密 | — | — | ✓ | ✓ |
| 认证邻接与租期拓扑² | — | — | — | ✓ |
| 一致共享内存端口³ | — | — | — | ✓ |

✓ 表示默认编译，— 表示默认关闭。¹ 使用 OTA 需要产品提供存储、映像签名校验和激活后端。² 拓扑依赖转发与端点安全。³ 共享内存仅在支持始终无锁 32 位原子的原生 POSIX 构建上默认启用。POSIX 随 Unix 平台选择，SocketCAN 依赖 Linux 与 POSIX。OpenSSL 提供者默认用于启用了端点安全的 Advanced/Full 原生 Unix 构建。

示例接口的网络包 MTU 为 144 B。明文设备信息回复需要 66 B，即 18 B 固定头、8 B 事务引用、36 B 业务回复和 4 B CRC32C。端到端保护再增加 30 B。使用 {c:func}`xlink_stream_bound` 为 UART 的 COBS 信封计算发送容量，此例为 148 B，增量接收解码器需要 147 B。驱动接收环、DMA 描述符、Runtime 与 Messenger 的工作区分别预算。[Wire 字节布局](wire.md) · [目标上的内存测量](qualification.md)

迁移旧 XGL 板卡时，将产品构建切到 `xlink::xlink`，以同一套安装头和库重新装配驱动回调。在隔离链路上验证新端点与路由板，再共同切换生产链路。两代 Wire 都使用版本号 1，但固定头与校验格式不同。[Wire 迁移说明](wire.md)

## 装配串口、返回路由和本地节点

终端的接口号是 0，本端链路站号是 3，串口对面的路由板站号是 2。返回主机的路由匹配逻辑目的 1，经接口 0 发往链路下一跳 2。节点 10 与 11 共享这个串口，每个节点有自己的会话和 Messenger。板上时钟、UART 配置、收发驱动及存储由产品持有。

1. 为接口配置 `.id = 0`、`.max_packet = 144`、发送回调和端口上下文。为 COBS 解码器分配稳定的接收区，调用 {c:func}`xlink_stream_init`。初始化失败时先处理错误，再开放中断或接收入口。

2. 调用 {c:func}`xlink_runtime_requirements` 和 {c:func}`xlink_messaging_requirements` 查询目标 ABI 的尺寸及对齐。用对应的独占工作区初始化 Runtime 和 Messenger，将设备信息服务绑定到端口 `0x0001`。添加节点时注册 `xlink_messaging_receive`，使网络投递进入业务端点。在 {c:func}`xlink_executor_init` 的稳定列表中加入该 Messenger，才能一起推进它的定时工作。

3. 将一个完整网络包连同实际的上一跳交给 Runtime。以下是混合网络示例中的接收回调。对于该点对点串口，接收器传入已配置的邻居站号 2。

```{literalinclude} ../../examples/flagship/network.c
:language: c
:start-at: static xlink_status_t ingest(
:end-before: static xlink_status_t can_write(
```

## 把 DMA 完成与协议接纳分开

| 时机 | 谁持有数据 | 驱动和执行者的动作 |
| --- | --- | --- |
| 发送回调收到网络包 | Runtime 借出输入 | TX 槽忙则返回 `XLINK_BUSY`，消费 0 字节。否则将完整包编码进端口私有槽，记录待发送长度，返回 `XLINK_OK`。 |
| 外设发送与完成 | 端口持有编码槽 | 从私有槽提交 DMA，在硬件完成最后一次访问前保留槽。中断通知 owner，再由 owner 归还槽。RS-485 释放 DE 还要等待最后一个停止位。 |
| 收到一段串口字节 | 驱动持有接收环 | owner 向解码器提供已就绪字节，只按 `consumed` 推进环游标。遇到背压时保留输入后缀，稍后用后缀或零个新字节重试。 |
| 交付完整网络包 | 解码器借出数据 | 接收回调调用 `xlink_runtime_ingress`。成功后回调输入可复用，由 Runtime 持有已接纳的数据。业务回调在随后推进 Runtime 时执行。 |

示例中的发送回调同时服务 CAN 和串口。串口路径只有一个专属槽，`serial_size` 记录待发字节数。板上由 owner 在 DMA 空闲时提交一次，暂时繁忙时保留该槽，完成事件确认后清零。

```{literalinclude} ../../examples/flagship/network.c
:language: c
:start-at: static xlink_status_t submit(
:end-before: static xlink_status_t serial_step(
```

示例的 `serial_step()` 每次最多喂三个字节，并保存未消费的偏移。接入真实 UART 时由接收环提供这段输入。在 owner 上下文调用 {c:func}`xlink_stream_feed`，以单调毫秒和有限预算推进 {c:func}`xlink_executor_step`。驱动读写和半双工换向各有自己的预算，详见[执行者与唤醒](os.md)和[链路信封](bindings.md)。

## 复现交付，再转到实物验收

```sh
cmake --preset host
cmake --build --preset host
ctest --preset host -R '^(behavior[.](bindings|posix)|integration[.](heterogeneous-rpc|uart-pty))$' --no-tests=error
./build/host/examples/xlink_network
```

期望输出为 `remote=1 local=1 CAN frames=19 serial packets=2`。其中两份串行网络包是请求和回复。本地 RPC 直接在终端设备内排队交付。绑定测试另外将接收回调置忙，随后只用零个新字节重新投递，并逐字节验证 COBS 输入。[示例源码](https://github.com/X-Gen-Lab/xgen-link/blob/main/examples/flagship/network.c) · [绑定测试](https://github.com/X-Gen-Lab/xgen-link/blob/main/tests/behavior/test_bindings.c)

(uart-reference)=
## 用同一个入口从 PTY 切到外接串口

`integration.uart-pty` 创建两对 Linux 伪终端，用两个进程分别打开从端设备。测试程序在主端之间每次转发至多 7 B，字节经过内核 tty、生产 COBS 解码器、Runtime 和 Messenger。应答端先在同一 Runtime 内完成 10 → 11 的本地 RPC，然后主机 1 分别查询 10 和 11。两端停机，在原路径用新会话重启，再做一轮。另一次查询连接到静默对端，必须以超时失败退出。[串口程序](https://github.com/X-Gen-Lab/xgen-link/blob/main/examples/flagship/uart.c) · [PTY 验收](https://github.com/X-Gen-Lab/xgen-link/blob/main/tests/integration/test_uart.py)

将两只 USB–UART 接到 Linux 做电气环回时，分别选两只适配器的设备路径。在两个终端先启动应答端，看到本地查询结果后再启动查询端。接自有 MCU 时，在板上实现相同的两个节点和设备信息服务，只在主机运行 `query` 命令。

```sh
./build/host/examples/xlink_uart serve /dev/ttyUSB1 201
./build/host/examples/xlink_uart query /dev/ttyUSB0 301
```

| 首次接线 | 约定与可观察结果 |
| --- | --- |
| 物理连接 | 使用电平匹配的逻辑 UART，交叉 TX/RX 并共地。每个 tty 交给一个进程独占。 |
| 串口配置 | 两端均为 115200 bit/s、8 数据位、无奇偶校验、1 停止位，无软硬件流控。主机打开 raw 非阻塞 tty，完整 Wire 包上限为 144 B。 |
| 路由与服务 | 主机的节点 1 使用链路站 2，终端的节点 10 和 11 共享链路站 3。两端通过接口 0 选择对面站号。设备信息端口 `0x0001` 接受空请求，回复为 36 B。 |
| 应答与关停 | 参考应答端打印 `local node=11 session=201 instance=11`。主机依次打印 `remote node=10 session=201 instance=10` 和节点 11 的结果。按 Ctrl-C 关闭应答端。自有板返回自己配置的会话和实例号。 |

`SESSION` 是产品为该次启动分配的非零 32 位十进制数。参考部署以两端协同重启更换会话。若仅一端重启，仍在线的一端需要从可信配置取得新会话，再用 {c:func}`xlink_messaging_bind_peer` 更新关联。设备路径、波特率、两端会话及设备信息结果可以随板级运行记录留存。

`behavior.posix` 把两帧放在同一次 tty 读取中。第一帧受到背压时，适配器保存已解码的包和第二帧的字节。零预算重投第一帧后，再逐字节消费后缀。另一条测试在生产 RS-485 发送器下模拟延迟的 DMA 最后读取和线路空闲，实际把槽内字节写入 PTY。它在新一轮发送中注入上一次启动的完成事件，验证旧事件和重复通知都无法提前归还槽。[端口行为测试](https://github.com/X-Gen-Lab/xgen-link/blob/main/tests/behavior/test_posix.c)

参考程序收到 SIGINT 或 SIGTERM 后停止新输入和重试，推进 Runtime 里已排队的工作，把已接纳的串口帧写完，调用 `tcdrain()` 后恢复 termios 并关闭描述符。实板上用逻辑分析仪记录帧尾零字节、最后一个停止位和回复时序。使用 DMA 或 RS-485 时另外核对 DMA 最后读、IRQ 撤回、DE 释放和重启后的首帧。PTY 实测覆盖内核字节通路，电气波形、控制器排空和这些硬件事件需在选定板卡上采集。[板级验收与实测](qualification.md) · [公开接口](api.md)
