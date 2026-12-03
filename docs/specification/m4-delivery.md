# M4 · 可靠事件、RPC 与有界 Stream

M4 把确认、去重、重传和字节流信用放在端点。一个执行者维护本地节点的待定操作、接收历史和发送计时。业务输入静态绑定到目标节点、端点和双方代次。使用可靠模式的前提是前向和反馈路径都已准入，并能给出旧记录的最长驻留时间。[消息语义](005-message-semantics.md) · [身份和代次](006-identity.md)

## 选择完成条件

| 应用操作 | 等待的阶段 | 完成的证据 |
| --- | --- | --- |
| 告警事件入队 | `RECEIVED` | 对端通过合同核对完整消息，保留载荷副本和接收历史。 |
| 告警事件交给处理器 | `DELIVERED` | 业务入口已接纳。临时忙时，接收者保留原记录，等待下次处理机会。 |
| 设置设备参数 | `COMPLETED` | 应答方的 RESPONSE 关联原事务，携带业务状态码及结果。产品定义何种状态码表示耐久提交。 |
| 分块写入有限对象 | Stream `FIN_ACK` | 接收端完成连续前缀和结束处理，随后确认末端。产品定义校验和写入持久存储的完成条件。 |

M3 CAN 帧发送完成以驱动的逐跳合同为准。M4 等待的是目的端点的反馈。一次本地等待超时或取消后，业务可以通过已知操作键查询对端最终状态。[驱动完成与期限](m3-transport.md) · [反馈定义](005-message-semantics.md)

## 一次请求，丢失一份回复

```text
发起端                    前向和反馈路径              服务端
  提交事务 0 ────── REQUEST (消息 0) ───────────────► 保留请求与结果缓冲
                                                    执行业务一次
  继续等待              RESPONSE ◄───── × ───────── 缓存业务结果
  到重试点 ──────── REQUEST (同一消息 0) ───────────► 匹配历史中的事务 0
  结算一次 ◄───────────── 原 RESPONSE ────────────── 重放缓存结果
```

发送者重用原请求字节、Message ID、Transaction ID 和本地绝对期限。一次 COPY 被传输接纳后才计入发送尝试，同时设定该副本的有界传输期限。背压时等待重试时刻。达到重试跨度或次数上限后，原绝对期限之前的有效反馈仍可结算。服务端先保留比较原请求及缓存结果所需的空间，再交给业务。处理中重复包只命中原记录。已完成的重复请求在历史窗口内得到同一份响应。接收入口安排缓存反馈后返回 `XLINK_DUPLICATE`。同一事务键上的内容发生变化时，接收者报告冲突并保留原结果。[状态转移](005-message-semantics.md)

设 `R_retry` 为从首次发送到最后一次允许重试的跨度，`D_max` 为前向记录的最大驻留时间。接收历史至少覆盖第一次收到消息后的闭区间 `R_retry + D_max`，直到其右端点之后才可以回收。业务处理、等待反馈空间和运行时停顿还可能延长占槽。历史数量及每条请求和回复的字节上限需要一起分配。满载的新事务应等待空位，已接纳的历史仍可回放。[闭区间与资源核算](005-message-semantics.md)

## 停等 Stream 逐块推进

假设最大窗口 4 B，接收端确认到 `next=2` 后宣告 `limit=6`。发起端最多提交一块，读取精确偏移和绝对额度。重复的 `limit=6` 仍然只允许字节区间 `[2,6)`，一直到后续 ACK 推进。接收端只把 `offset=next` 的新块交给存储。重复块和乱序块会触发位置反馈，已有的连续前缀保持不变。最后一个块累计确认以后，发起端才能发 FIN。接收端完成结束操作后缓存 FIN_ACK，以覆盖可能丢失的确认。待机计时只随有效进展刷新。在最后一次成功复制后的反馈等待结束时，发起端若仍未收到反馈则超时。每份传输副本也有独立的驻留上限。

| 收发方向 | 帧中位置 | 接收者的动作 |
| --- | --- | --- |
| OPEN → | 恢复偏移和对象总长 | 核对会话和静态装配，发布初始位置与边界。 |
| DATA → | 本块绝对偏移 | 验证块长、连续前缀和额度，再按配置写入。 |
| ← ACK | `next`、`limit` | 增加已确认前缀，根据绝对额度决定下一块。 |
| FIN → / ← FIN_ACK | 对象总长 | 核对连续前缀已覆盖末端，完成业务校验或提交。 |
| PROBE → / ← ACK | 两个位置字段为 0 | 额度或确认丢失时查询当前位置。 |
| ABORT ↔ | 两个位置字段为 0 | 终止当前流，进入相应生命周期状态。 |

跨重启时由产品校验内容身份、持久检查点和授权，再用新代次及持久偏移重新装配。举例，前一代已接纳 5 B，产品确认只有前 2 B 耐久。双方在新代从偏移 2 重新授信并写入。接收历史、存储读回和设备断电保持由部署分别核算。[持久检查点](005-message-semantics.md) · [停止顺序](015-lifecycle.md)

## Canonical A 的开销

完整记录包括 16 B 固定 PDU 头、按编号排列的 TLV、负载、4 B PDU CRC 和 5 B 逐跳信封。下表假定只使用必需 TLV。CAN 的 DLC、分段、帧头及总线时间单独预算。[逐字段布局](007-canonical-encoding.md) · [一跳收发](m3-transport.md)

| 种类 | 完整记录的固定开销 | 业务负载 |
| --- | ---: | --- |
| EVENT | 51 B | 由 Flow 限定。 |
| REQUEST | 69 B | 由服务合同限定。 |
| RESPONSE | 72 B | 可携带该结果的业务字节。 |
| ACK | 62 B | 无。 |
| STREAM | 70 B | 仅 DATA 携带业务字节。 |

受信静态部署核对对端地址、端点、代次、方向、消息种类和负载合同。CRC 用于检测偶发损坏。端到端认证、密钥和时间同步由 M6 交付，多跳选路由 M5 交付。[安全模型](014-security-model.md) · [里程碑](README.md)

## 装配同一套端点

```cmake
find_package(XLink 2.1 CONFIG REQUIRED COMPONENTS messaging)
target_link_libraries(device PRIVATE xlink::messaging)
```

同芯片有两个方向的通信时，给两个 `xlink_messaging_local_t` 邮箱各自提供复制区，用 `xlink_messaging_local_send` 提交，并在主循环稍后用 `xlink_messaging_local_step` 投递。两个节点分别持有自己的消息号分配器，一个节点的 EVENT、RPC、ACK、RESPONSE 和 Stream 共用该节点的分配器。所有调用都在同一个所有者内串行化。应用在回调返回前复制需要继续使用的数据。[本地邮箱与身份](../../include/xlink/messaging/port.h)

CAN 版本请求 `messaging_can` 组件。部署为前向和反馈路径分别配置允许的 CAN 通道、记录长度、流量类别、最大驻留时间及容量。发送适配器把 Canonical 编入独立暂存区，再将记录以 COPY 入 TX。暂存区只需存一份记录，并与在途缓冲分离。接收适配器从 RX 拿到借用记录后核对接口、通道和传输代次，读取当前时刻再解码。目的端根据静态身份和端点合同接纳消息。端点或邮箱返回 `XLINK_BUSY` 时，原截止与工作身份仍有效。若底层已经接纳，产品负责等最后一次驱动访问再复用其缓冲。[CAN 适配器](../../include/xlink/messaging/can.h) · [最后访问合同](015-lifecycle.md)

`xlink_delivery_submit` 接纳本地副本。`xlink_delivery_step` 按预算尝试发送、接纳业务或结算终态，`xlink_delivery_ingress` 接入已验证的记录。休眠前用 `xlink_delivery_next` 或 `xlink_stream_next` 查询最近唤醒点，底层收包或驱动完成也可唤醒所有者。RPC 处理器按合同接纳后，应用在后续执行步骤用对应历史令牌调用 `xlink_delivery_resolve`。历史令牌的本地 `generation` 和 `id` 一起防止迟到的应用结果结算到另一代。换代由产品验证并调用 `xlink_delivery_rebind_peer`，该对端尚有运行中的 RPC 时须先结算。发起方使用 `xlink_delivery_cancel` 主动结束等待，停止入口并完成运行中 RPC 后可 `xlink_delivery_close`。[事件与 RPC API](../../docs/zh/api.md#api-messaging)

`xlink_stream_init` 实例绑定一个方向、Stream ID 和双方代次。每端为 `max_block` 预留一块存储，接收端保留最近完整块用于字节比较。`xlink_stream_grant` 仅在已允许的窗口内推进绝对信用。`xlink_stream_progress` 返回已接收或已确认的前缀和当前状态。`xlink_stream_cancel` 立即终止本地状态，并尝试有界通知。`xlink_stream_deinit` 在终态历史截止之后释放上下文。若产品要求对任意久远的重复字节做比较，须为该合同另外提供存储证明和端点策略。[Stream API](../../include/xlink/messaging/stream.h)

### 静态存储怎么核算

可靠发起端按 `待定槽数 × (描述符 + 最大请求字节数)` 预留。接收端按 `历史槽数 × (描述符 + 最大请求字节数 + 最大结果字节数)` 预留。分别计入共享节点分配器、双端 Flow 描述、对端代次表和状态对象。单个停等流每端另加一个上下文及 `max_block` 字节。经过 CAN 时，编码暂存、原始传输的收发槽和驱动工作区按一跳装配另行计算。相同程序在 AVR、16 位 MCU 和 Arm 上的对齐与指针宽度不同，预算使用目标链接与实际执行的栈，驱动和应用余量再单独保留。[资源模型](011-resource-model.md) · [M3 工作区](m3-transport.md)

## 重放一次丢失的回复

```sh
cmake -S . -B build/m4 -DXLINK_BUILD_TESTS=ON
cmake --build build/m4
./build/m4/examples/xlink_messaging_demo
./build/m4/examples/xlink_messaging_can_demo
./build/m4/examples/xlink_messaging_can_demo fd
./build/m4/tests/xlink_messaging_stream_can
ctest --test-dir build/m4 -R '(delivery|stream|messaging)' --output-on-failure
```

三次 RPC 运行均打印 `rpc calls=1 completions=1 result=42 recovered_reply=1`。本地版通过两个有界邮箱通信。CAN 版每个方向运行生产端点适配器、实际 TX 分段和 RX 重组，在收件入口丢弃重组后的第一份完整回复。Classic 与 FD 均将重试的原请求交给接收历史，业务处理器只执行一次。借助相同的应用入口可以比较本地和远端的结算语义。CAN FD 流夹具传输 4 B 并丢掉第一份 FIN_ACK，输出 `stream bytes=4 writes=2 commits=1 recovered_finish=1`。[示例入口](../../examples/reliable_rpc/main.c) · [CAN 夹具](../../examples/reliable_rpc/can_link.c) · [独立事件与事务合同](../../tests/contract/test_delivery.c) · [Stream 合同](../../tests/contract/test_stream.c)

Linux 启用支持 CAN FD 的虚拟接口 `xlink-ci` 后，可依次运行 `xlink_messaging_can_demo classic xlink-ci`、`xlink_messaging_can_demo fd xlink-ci` 和 `xlink_messaging_can_demo event xlink-ci`。两个 CAN_RAW 端点已在 Classic 和 FD 上复验丢失的 RPC 回复，FD 可靠事件首份 ACK 丢失后仍只触发一次业务接纳与一次完成。

## 目标固件资源

RPC 镜像包含两个端点执行者、双向本地复制邮箱、一个待定槽和一个历史槽，请求和回复各含 2 B 负载。Stream 镜像传送一个 4 B 对象，两侧各用一个 2 B 块缓冲，测试丢失 DATA ACK 与 FIN_ACK。两种夹具调用生产 API。链接映射确认两种工作负载分别链接各自状态机，未引入本地采样内核、CAN 驱动或堆分配。

| 目标与工作负载 | Flash | 静态 RAM | 观测栈 | 剩余 RAM |
| --- | ---: | ---: | ---: | ---: |
| ATmega328P · RPC | 15,954 B | 511 B | 218 B | 1,319 B |
| ATmega328P · Stream | 13,252 B | 508 B | 165 B | 1,375 B |
| Cortex-M0 · RPC | 6,888 B | 488 B | 440 B | 15,456 B |
| Cortex-M0 · Stream | 5,528 B | 416 B | 256 B | 15,712 B |
| ATtiny85 · RPC | 超出 6,434 B | — | — | — |
| ATtiny85 · Stream | 超出 3,590 B | — | — | — |

表中每个镜像包含两个端点和本地测试传输。剩余 RAM 已扣除静态数据及本次执行观测栈。MSP430 也运行了两种镜像。数据来自指令级模拟，IRQ 与 DMA 所有权、物理时延和掉电后的持久性由 M8 台架验收。[ATmega328P](../../tests/integration/messaging/atmega328p.json) · [Cortex-M0](../../tests/integration/messaging/cortex-m0.json) · [ATtiny85](../../tests/integration/messaging/attiny85.json)

```sh
python3 tests/integration/messaging/measure.py all --output build/m4-messaging
```

[测量入口与输出格式](../../tests/integration/messaging/measure.py) · [RPC 目标夹具](../../tests/integration/messaging/reliable.c) · [Stream 目标夹具](../../tests/integration/messaging/stream.c)
