# 从单个端点到混合网络

先确定本机要暴露几个逻辑地址、要接几条物理链路，以及每个节点最多同时等待几个回复。前两个决定 Runtime 的节点槽和接口，第三个决定各节点 Messenger 的事务槽。[运行示例](quickstart.md)后，可以用同一张配置表把读设备信息的调用迁移到自己的网络。

## 选择部署单位

| 场景 | 一种可落地的装配 |
| --- | --- |
| 单片机只有一个电池服务 | 给电池节点一个地址，用不同端口暴露状态、参数与升级。单接口叶节点显式配置直连或默认下一跳。 |
| 一块控制板上有两个独立寻址的电机 | 同一地址域内使用一个 Runtime、两个节点、一个总线接口。按节点分别预算服务表、事务和回复历史，按接口预算收发存储。 |
| 中继板只负责 CAN 与串行链路互通 | 一个开启转发的 Runtime、两个接口和双向路由即可。只在需要中继板自身响应管理请求时增加本地服务节点。 |
| 两个网络地址重叠或信任域不同 | 各自使用一个 Runtime。跨域网关应用终止原请求，检查权限，为下游创建独立操作。 |

按 MCU 实际存储和链路编译所需能力，再为每个对端配置载荷与并发上限。可靠 Tiny 端点可以只保留一个历史槽，并与对端约定停等。需要并行 RPC 的节点增配在途槽、对端记录与历史。Full 还可以启用可信拓扑计算。[档位和端口移植](porting.md) · [目标镜像与 RAM](qualification.md)。

## 装配与执行

1. **准备链路。** 每个接口填写本机 ID、完整网络包 MTU、整包发送回调及上下文。传输可以异步完成，驱动接纳后必须自行持有 DMA 使用的字节。半双工方向切换、发送排空和实际收发事件交给对应的端口所有者。[链路绑定](bindings.md)。
2. **装配共享网络。** 选定节点容量、接口、路由、包槽尺寸类别及反馈预留。用 {c:func}`xlink_runtime_requirements` 查询当前目标 ABI 的字节数与对齐，将独占存储交给 {c:func}`xlink_runtime_init`。
3. **绑定业务节点。** 初始化每个需要消息服务的 Messenger，配置对端、事务容量及服务表。配对的节点描述和消息配置使用相同的 ID 和非零会话。将发送出口指向 Runtime，将节点接收回调指向 `xlink_messaging_receive`，再通过 {c:func}`xlink_runtime_add_node` 登记节点。
4. **驱动执行。** {c:func}`xlink_executor_init` 借用一个 Runtime 和选定的 Messenger 列表。完整网络包由绑定提交给 {c:func}`xlink_runtime_ingress`。在单一所有者中用单调毫秒和预算调用 {c:func}`xlink_executor_step`，用驱动事件和下次协议期限确定唤醒时刻。服务目录、拓扑和驱动各自的计时工作也由所有者安排。[裸机与 RTOS](os.md)。
5. **停止与释放。** 停止接纳新工作，撤回 IRQ，排空 DMA、平台事件和正在执行的回调。摘除节点，结束执行器对 Messenger 列表的访问，再销毁消息、安全与 Runtime 状态并回收借用存储。[运行时生命周期](runtime.md)。

## 拓扑和介质

混合网络示例中，节点 1 向节点 10 的 `DEVICE_INFO` 端口提交 RPC。下表是示例实际使用的路由。接口号是本机索引，站号是所选链路上的下一跳，两者与最终节点地址可以不同。

| 从哪台设备发出 | 最终目标 | 出口与相邻站号 |
| --- | --- | --- |
| 主机 | 节点 10–11 | 接口 0，Classic CAN，站 2 |
| 中继 | 节点 10–11 | 接口 1，COBS 串行，站 3 |
| 终端板 | 节点 1 | 接口 0，COBS 串行，站 2 |
| 中继 | 节点 1 | 接口 0，Classic CAN，站 1 |

终端板上的节点 10 向同板节点 11 发起第二笔 RPC，Runtime 命中本地节点表，两个接口均无须发送。树型网络可以部署类似的精确或范围路由。组播需要显式分发树与有界去重，冗余拓扑可以启用[有租期的主备路由](topology.md)。[示例和路由配置](https://github.com/X-Gen-Lab/xgen-link/blob/main/examples/flagship/network.c)。

**Linux 静态路由示例。** 守护进程 `xlinkd` 在 Unix 数据报与 IPv4 UDP 之间按逻辑地址转发。先建立仅受信用户可写的套接字目录，再把下列两行写入 `routes.txt`。节点 1 的客户端绑定 `client.sock`，节点 20 的邻居监听 UDP 45892。

```text
1  unix  /run/xlink/client.sock
20 udp   127.0.0.1 45892
```

```sh
xlinkd 45891 /run/xlink/gateway.sock routes.txt 127.0.0.1
```

守护进程只接纳配置中的相邻端口。产品按节点、端口和信任域另外配置服务权限，或在自己的 Linux 事件循环中直接驱动进程内库。[端点安全策略](security.md)。

## 指令、反馈与大对象

| 业务需求 | 选择语义 | 产品验收点 |
| --- | --- | --- |
| 周期速度目标 | 单向消息，按源与会话检查新鲜度和有效期 | 在同步时间域内丢弃过期值，按业务策略进入失效安全状态 |
| 故障通知 | 可靠单播 | 目的端协议接纳后返回 ACK。设备故障状态由诊断读取 |
| 参数写入 | RPC | 根据端口合同判断处理结果或持久化是否完成 |
| 文件或 OTA | 有偏移的端到端块，升级端口按 RPC 确认 | 用持久检查点恢复，完成验签后才能选择映像 |

容量要分请求和回复两个方向计算。8 B 明文 DATA 占 30 B 网络包，端到端保护再增加 30 B。RPC 回复还包含 8 B 事务引用。每个方向同时满足节点上限、对端业务额度、工作区和每跳绑定的 MTU。半双工和慢速链路的排队与发送时间也要计入重试期限和接收历史保留期限。[Wire 字节布局](wire.md) · [可靠消息](messaging.md) · [OTA 操作指南](ota.md)。

(reference-deployment)=
## 在参考部署上验收路由与业务

主机节点 1 经 Classic CAN 到达中继，再经 UART/COBS 查询节点 10。节点 10 和 11 共用终端 Runtime，在主链退出期间仍可互相查询设备信息。参考条件为完整网络包 MTU 144 B、每次最多提交四个 CAN 帧、串行模型每次最多消费三个字节，事务首次重试间隔为 200 ms。

普通模式在相同的三个 Runtime 上完成一笔远程和一笔本地 RPC。下列两次试验在第一笔请求的五个 CAN 帧中丢失末帧，然后从同一个已接纳事务继续运行。备用配置在主机与中继之间另装一条 COBS 链路，两个方向各有一条较高代价的静态路由。

```sh
cmake --preset host
cmake --build --preset host --target xlink_network
./build/host/examples/xlink_network --outage
./build/host/examples/xlink_network --failover
```

| 出口配置 | 本地 RPC 完成 | 链路中断时的首笔远程 RPC | 恢复主链后的新 RPC |
| --- | --- | --- | --- |
| 仅主 CAN | 4 ms | 200 ms 返回 `XLINK_NOT_FOUND` | 439 ms 成功 |
| 主 CAN 加备用串行链路 | 4 ms | 200 ms 在备用出口接纳重试，266 ms 收到回复 | 439 ms 成功 |

表中时间是单调模型时钟的绝对毫秒。主 CAN 在 1 ms 断开，所有者在 4 ms 收到通知并撤回主出口。到 200 ms 才出现下一次远程尝试，等待来自发起方的重试定时器。400 ms 恢复主链后新发起的 RPC 在 439 ms 完成。两个配置都检查请求只完成一次、残缺 CAN 记录到期、主链恢复后双向再次发送。

要在 Linux 内核上复验原拓扑，在具备 vcan 的主机上使用私有网络命名空间。程序打开两个 CAN_RAW 套接字和一对原始 PTY。Linux 6.12.113 实测远程和本地 RPC 各完成一次。主机从 CAN 收到 14 帧，中继收到 5 帧，PTY 每个方向各送达一个网络包。连接外部端点的串口命令及站号见{ref}`串口台架 <uart-reference>`。

```sh
sudo modprobe vcan
sudo unshare --net -- sh -ec '
  ip link add xlink-ci type vcan
  ip link set xlink-ci up
  exec ./build/host/examples/xlink_network --linux xlink-ci
'
```

配套的独立验收覆盖{ref}`会话换代 <messaging-session>`、{ref}`共用 CAN 出口的控制时延 <classic-can-control-latency>`、[设备端的升级恢复](ota.md)和[三种固件工作负载的资源预算](qualification.md)。

接板前由产品给出板型和固件提交、CAN 波特率及占用、UART 参数、控制周期及允许时延、恢复时限、应用预留 RAM 和允许擦写的测试槽。用同一采集时钟记录物理断链、驱动上报、第一帧备用通信和首笔成功 RPC。将 GPIO 或分析仪时间与启动选择、读回数据及栈水位一起记录，才能给这块板作出验收结论。
