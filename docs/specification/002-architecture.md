# 002 · 模块合同与能力装配

一个实例只有一个执行者。它从静态部署表取得逻辑身份、资源上限和可用出口。应用提交 Flow 和业务值，执行者选择本地投递或一条已经准入的网络路径。改变部署位置时，消息类型、端点结果和有效期保持同一份合同。

```text
应用 / Schema ──提交──► Messaging ──逻辑消息──► Network
                          ▲                       ├── Local 有界队列 ─► 目的端点
                          │                       └── 路由及表示选择
                          │                                  │
                   目的端点的反馈                  Codec ⇄ Transport ⇄ Link Driver
                                                             │
静态表或受信控制面 ──校验 + 一次安装──► Runtime             下一跳
```

图中的 Codec 由收发路径按需调用。它读取字节、上下文或逻辑字段，编码时不能修改代次、预约事务或调用驱动。Platform 与 OS 将时间、存储、完成事件和传输能力交给实例。核心不拥有系统线程。

## 模块之间传递什么

| 模块 | 输入与唯一拥有的状态 | 输出与可观察失败 |
| --- | --- | --- |
| 应用接口与 Schema | Flow 句柄、具名语义操作、借用或移交的数据。Schema 拥有字段类型、范围、单位、编码上限和版本 | 校验后提交给 Messaging。字段或长度错误在接纳前返回，调用者仍拥有输入 |
| Messaging | SAMPLE 新旧游标、事件历史、RPC 在途和回复、Stream 信用。每份状态有节点、代次和 Flow 或事务作用域 | 发出不可变逻辑消息，交付结果按阶段通知。下层忙时保留已接纳工作的身份及原期限 |
| Network | 已生效的域、节点、端点绑定，路由表及允许的下一跳 | 本地排队或返回出接口、邻站和逐跳寿命。无路由、策略拒绝和过期分别可见 |
| Codec | 已选表示、不可变逻辑字段、明确容量的输出或只读输入 | 成功给出精确长度及可恢复的元数据。任何缺失的必需字段或无法承载的保障拒绝处理 |
| Transport 与 Binding | 每 Channel 的额度、队列和 TX/RX 进度。Binding 解释物理帧、MTU、仲裁和可调度边界 | 接纳一个有限记录，报告背压、下一次可服务时刻和最后访问。完整重组后才向上提交 PDU |
| Platform Provider | 单调时钟与误差、驱动/IRQ/DMA、密钥、持久化和执行唤醒各由相应 provider 持有 | 明确的完成或错误事件。设备特定的撤回、排空、缓存一致性和重启由端口兑现 |
| Runtime 与控制面 | Runtime 拥有部署快照、共享容量与执行预算。可选管理者拥有候选配置、发现信息和策略 | 校验能力、权限、地址与资源后一次安装新配置。失败时保留先前的有效快照，受影响 Flow 可暂停 |

这些边界描述职责。8 位静态端点可直接调用固定 Schema 和 Compact 编码器，借用常量 Flow 表；链接产物中可没有通用路由器、事务池或任务。纯转发器可仅持有 Network 和绑定状态。部署对每一项启用的能力核算 RAM 与执行时间。

## 能力组合与装配合同

| 能力 | 必备前提 | 引入的可变状态或成本 |
| --- | --- | --- |
| 本地 SAMPLE | 已注册目标、受限队列、代次与顺序依据 | 每个被跟踪 Flow 的游标和至多合同数量的待采用值 |
| 受信 Compact SAMPLE | 双端静态映射一致，能排除旧帧，Schema 和码长可表达需求 | 每流序号与绑定代次，链路记录或驱动邮箱 |
| 可靠事件与 RPC | 有界时钟、对端身份、重试与反馈路径，能承载相应身份的表示 | 发起方在途槽，对端历史、响应存储与反馈预留；停等可只设一个窗口 |
| Stream | 受信会话、偏移范围、窗口、信用和关闭合同 | 每条流的收发进度及有限未确认字节。声明可续传时增加持久进度与对象身份 |
| 路由 | 至少一个可转发的入出绑定、可恢复的逻辑目标、跳数和路径全部能力 | 路由/邻居状态、每跳队列；组转发按部署另外分配有界去重状态 |
| 准时交付 | 所有相关 CPU、邮箱、信道、接收及任务采用时间有界 | 每个已准入 Flow 的资源配额和调度状态，时间等级满足年龄合同 |
| 端到端安全 | 可携带验证材料的表示、受信对端和权限、独立密码计数与密钥存储 | 安全关联、防重放状态、认证开销。需要时加密和解密由 provider 完成 |
| 发现、管理、诊断 | 显式启用的控制面及其权限与额度 | 受限工作队列、租约或计数器。静态部署可完全依赖只读表 |

装配顺序为解析部署、校验两端 Schema 和能力交集、核对每跳 MTU/信任/时间、预留配额、安装后激活。每个 Flow 必须确定源和目的地址、语义、表示、最大业务长度、所有权、时间与安全要求、流量及拥塞行为。缺少硬性前提就返回带 Flow 与失败条件的拒绝结果；路由重选须再次校验。部署描述和工具生成的数据是候选配置，校验后的不可变表才可供数据面读取。

### 部署描述到静态配置

部署描述输入节点、端点、接口、链路与 Flow 清单，每条 Flow 引用一个带版本的 Schema、资源额度、流量包络、时钟与信任假设。端点按负载选用固定布局、TLV、CBOR、Protobuf 或原始字节。生成器可以输出只读 C 装配表、Schema 编解码器、Linux 映射和每条信道的预算明细。地址或 CAN 通道冲突、两端 Schema 不同、缺少可靠反馈路径、有效载荷大于路径 MTU 且无法分段、资源或时限不能准入时，必须标出对应条目并拒绝生成可激活配置。目标 ABI 的链接结果、栈观测和板级参数由部署者回填；Micro Leaf 只需编译生成的常量。

## 三条业务路径与交付阶段

1. **同芯片取样（M2 已交付）。** 提交者按 COPY 合同提供数据，成功接纳后即可复用原缓冲。执行者在稍后的步骤中投递，接收端按原始年龄确认可采用；同一调用栈不会进入另一个节点。
2. **远端配置 RPC（M4）。** Messaging 先预留在途槽和原请求身份。Codec 生成不可变 PDU，Network 在 M5 的静态表中选择下一跳，Transport 为每跳单独调度帧。返回方向独立准入。丢失回复时，接收端在有效历史内重放原业务结果。无资源时按反馈阶段区分拒绝与已接纳工作。
3. **跨域代理（M5）。** 网关终止入站合同，按受信部署授权后为下游建立新的请求和身份关联。原目的端能得知代理声明的业务成败。普通中继只修改逐跳信封，不能把下一跳成功解释为端到端执行完成。

## 当前源码、依赖与安装组件

SDK 2.4 提供可移植组件、Linux SocketCAN 和可选 Linux 安全端口。M2–M5 覆盖本地样本、CAN 单跳、可靠交付与 Stream、静态路由、组播和受权跨域 RPC。M6 交付时间区间、D1/D2 保护、授权快照和采用复核。下表列出安装包组件。[组件选择](../../cmake/XLinkConfig.cmake.in)

| 执行的操作 | 状态与职责 | 源码入口 |
| --- | --- | --- |
| 提交本地 Flow、撤下一节点 | `xlink::kernel` 校验静态部署，拥有节点、代次和本地槽的状态转换，通过后续步进投递 | [本地运行时](../../src/runtime/kernel.c) · [地址分区](../../src/runtime/partition.c) |
| 独立编码或校验一份记录 | `xlink::codec` 只处理字段、输入长度与调用方缓冲。Canonical A 校验信封和 PDU 的 CRC，Compact 解释序号与 4 B 载荷。解码载荷借用输入 | [Canonical](../../src/codec/canonical/record.c) · [Compact](../../src/codec/compact/sample.c) |
| 把一条远端记录接入本地 Flow | `xlink::endpoint` 的运行时端点适配器查找静态绑定，核对代次、权限与时效，调用 Codec，在入站接纳时将载荷复制进本地槽 | [端点适配](../../src/runtime/endpoint.c) · [公开接口](../../include/xlink/runtime/endpoint.h) |
| 在帧边界调度、重组、计算阻塞 | `xlink::transport` 管理通道额度、TX 游标、RX 槽和驱动借用。它只需知道记录的地址和字节数 | [TX](../../src/transport/tx.c) · [RX](../../src/transport/rx.c) · [预算](../../src/transport/budget.c) |
| 交接一帧 CAN 数据 | `xlink::transport` 的 CAN 绑定解释扩展 ID、合法 DLC、分段头和末帧填充。`xlink::endpoint` 的固定发布者核对受信绑定后将一个 Compact 样本交给同步复制端口 | [CAN 帧](../../src/bindings/can/frame.c) · [固定发布者](../../src/bindings/can/publisher.c) |
| 接纳可靠事件、RPC 或有界流 | `xlink::messaging` 管理待定操作、接收历史、绝对信用和本地复制邮箱 | [可靠投递](m4-delivery.md) |
| 在 CAN 上收发可靠消息 | `xlink::messaging_can` 将投递服务接到已装配的 CAN 通道，向原始传输提交 Canonical 记录 | [CAN 装配](m4-delivery.md) |
| 为同域记录选择下一跳或本地端点 | `xlink::network` 管理路由和组表、去重历史、跳数与转发槽 | [路由实现](../../src/network/router.c) |
| 连接 CAN 路由通道 | `xlink::network_can` 校验入站映射并在下一个通道接纳副本 | [路由器 CAN 适配](../../src/network/can.c) |
| 代理跨域 RPC | `xlink::gateway` 独立验证两端绑定与授权，保留有限的事务关联和回复预算 | [网关实现](../../src/network/gateway.c) |
| 在 Linux 上收发 CAN 帧 | `xlink::socketcan_transport` 将帧映射为非阻塞 CAN_RAW 读写。产品拥有文件描述符及其停止顺序 | [Linux 端口](../../ports/linux/socketcan.c) |
| 换算源时间与不确定度 | `xlink::time` 持有时钟映射、计算 T1–T4 时间证据 | [时钟接口](../../include/xlink/time/clock.h) |
| 为记录签封并验证安全方向 | `xlink::security` 管理计数租约和重放窗口，获取密码提供者及可信恢复证据 | [关联接口](../../include/xlink/security/session.h) |
| 发布完整的已准入快照 | `xlink::management` 验证版本与租期并持有独立发现候选 | [快照接口](../../include/xlink/management/snapshot.h) |
| 按当前策略采用受保护记录 | `xlink::assurance` 组合已认证身份、源龄和授权，在回调前复核，并管理单槽队列及工作区 | [接纳与采用](../../include/xlink/security/assurance.h) |
| 在 Linux 封装并恢复计数 | 可选的 `xlink::security_linux` 提供 OpenSSL 3 密码和耐久文件存储 | [提供者接口](../../include/xlink/ports/linux/security.h) |

安装包允许分别请求 `kernel`、`codec`、`transport`。这三个目标各自独立。`endpoint` 链接三者，`socketcan_transport` 仅链接 `transport`。要制作只提供本地内核、原始传输和可用系统端口的 SDK，可在新构建目录设置 `-DXLINK_BUILD_TRANSPORT=ON -DXLINK_BUILD_CODEC=OFF`。CI 把 SDK 安装到新前缀，用独立 C 和 C++ 工程逐个请求组件，检查实际导入目标、编译并运行应用。[安装包验收](../../tests/integration/install.cmake) · [组件隔离检查](../../tests/integration/consumer/CMakeLists.txt)

每个安装组件从 `<xlink/base/status.h>` 取得操作结果。运行时端点和 CAN 发布者共用 `<xlink/base/requirements.h>` 的信任与时钟要求。[状态定义](../../include/xlink/base/status.h) · [端点要求](../../include/xlink/base/requirements.h)

原设计第 48 节按职责组织源码，第 49 节规定依赖方向。当前由 `runtime` 一处实现本地节点生命周期与投递，按 TX、RX、预算组织单跳状态，在 `ports/linux` 实现 CAN_RAW 系统调用。FreeRTOS 与 Zephyr 的任务在 `examples/multi_node` 中装配本地内核。合同、跨组件和输入解析分别从独立测试入口复验。[多节点部署](../../examples/multi_node) · [实时控制示例](../../examples/realtime_control) · [合同测试](../../tests/contract) · [集成验证](../../tests/integration) · [解析器模糊测试](../../tests/fuzz/codec_fuzz.c)

在同芯片的两个节点间发送样本时，应用只需包含 `<xlink/runtime/kernel.h>` 并链接 `xlink::kernel`。离线工具读取一份 CAN 上重组的 Canonical 记录时，只需链接 `xlink::codec`。只有实际接入远端节点的运行时才查找 Flow、判定代次和安排下一次回调。[本地示例](../../examples/multi_node/main.c) · [纯编解码合同](../../tests/contract/test_codec.c) · [端点集成验收](../../tests/integration/test_transport_endpoint.py)

`messaging` 链接 Codec，`messaging_can` 链接 Messaging 和原始 Transport。`network` 依赖 Codec，`network_can` 组合 Network 与原始 Transport，`gateway` 依赖 Messaging。M6 的 `management` 依赖 Time，`security` 依赖 Codec，`assurance` 组合 Security 和 Management。M7 的参考应用在 `examples/robot/` 装配这些组件，示范固定叶节点、控制执行者、配置服务和 Linux 中继分别持有哪些状态，以及角色间传递的字节。M8 用实板核对硬件最后访问、控制时限以及嵌套中断下的余量。[M7 角色与路径](m7-deployment.md) · [里程碑与验收](README.md)
