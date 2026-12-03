# 管理服务与固件升级

设备的一个逻辑节点可以同时提供设备信息、参数和固件升级。主机向同一个 Node ID 发起 RPC，用端口选择操作。先运行[首次 RPC](quickstart.md)中的设备信息查询，再用本页核对请求与回复的字节布局。

产品为该节点装配 `xlink_services_t`，将 {c:func}`xlink_services_dispatch` 设为 Messenger 的 `default_service`。服务回调在该节点的单一执行上下文运行。未装配 `authorize` 时只允许查询设备信息。管理器接收公告和心跳时，将 {c:func}`xlink_services_observe` 接到事件分发处，并在写目录前授权。[RPC 与重复执行](messaging.md) · [服务 API](api.md)

(service-ports)=
## 标准端口

下表的端口号用十六进制表示，多字节整数使用小端序，字段按表内顺序传输。`∅` 表示零字节。RPC 栏给出成功时的业务载荷。终态错误放在 RESPONSE 的结果扩展里。EVENT 的回复栏用横线表示。请求方根据去重和恢复要求配置在途槽、回复缓存与超时。[Wire 格式](wire.md)

| 端口 | 操作 | 请求或事件载荷 | 成功回复 |
| --- | --- | --- | --- |
| `0x0001` | `DEVICE_INFO` | ∅ | `info[36]` |
| `0x0002` | `ANNOUNCE` · EVENT | `info[36]` | — |
| `0x0003` | `HEARTBEAT` · EVENT | `uptime_ms:u32, app:u8, health:u8` | — |
| `0x0004` | `ASSIGN` | `uid[16], instance:u16, lease_ms:u32` | `node:u16` |
| `0x0005` | `DIAGNOSTICS` | ∅ | `heartbeat[6], faults:u32` |
| `0x0006` | `CLOCK_SAMPLE` | `t1_us:u32` | `t1_us:u32, t2_us:u32, t3_us:u32` |
| `0x0007` | `TOPOLOGY` · EVENT | `version:u8, count:u8, revision:u32, lease_ms:u32, edge[count]` | — |
| `0x0010` | `PARAMETER_GET` | `id:u16` | `value:i32` |
| `0x0011` | `PARAMETER_SET` | `id:u16, value:i32` | ∅ |
| `0x0020` | `LOG_RANGE` | ∅ | `oldest:u32, next:u32` |
| `0x0021` | `LOG_READ` | `seq:u32` | `time_ms:u32, level:u8, n:u8, text[n]` |
| `0x0022` | `LOG_EVENT` · EVENT | `time_ms:u32, level:u8, n:u8, text[n]` | — |
| `0x0030` | `FILE_SIZE` | `id:u16` | `size:u32` |
| `0x0031` | `FILE_READ` | `id:u16, offset:u32, size:u16` | `data[size]` |
| `0x0032` | `FILE_WRITE` | `id:u16, offset:u32, data[1..]` | ∅ |
| `0x0040` | `ENTER_BOOT` | ∅ | ∅ |
| `0x0041` | `UPDATE_BEGIN` | `id:u32, total:u32` | ∅ |
| `0x0042` | `UPDATE_WRITE` | `id:u32, offset:u32, data[1..]` | ∅ |
| `0x0043` | `UPDATE_PROGRESS` | ∅ | `phase:u8, id:u32, total:u32, committed:u32` |
| `0x0044` | `UPDATE_FINISH` | `id:u32` | ∅ |
| `0x0045` | `UPDATE_ACTIVATE` | `id:u32` | ∅ |
| `0x0046` | `UPDATE_ABORT` | `id:u32` | ∅ |
| `0x0047` | `UPDATE_RESULT` | `id:u32` | `outcome:u8` |

`0x0007` 是可选拓扑控制端口。每条边由邻居 ID 和正代价两个 `u16` 组成。启用 `XLINK_HAS_TOPOLOGY` 的管理节点将已认证的单播事件交给 {c:func}`xlink_topology_observe`。其余标准端口的编号来自 `xlink/services.h`。文件 RPC 需要 `XLINK_HAS_STREAM`，更新 RPC 需要 `XLINK_HAS_OTA` 和对应存储后端。[拓扑快照与租期](topology.md) · [构建档位与端口装配](porting.md)

## 发现、能力与租约

| `info[36]` 的偏移 | 字段 | 在管理端的用途 |
| --- | --- | --- |
| 0–15、16–17 | `uid[16], instance:u16` | 识别物理设备上的逻辑实例 |
| 18–21、22–25 | `capabilities:u32, firmware:u32` | 读取声明的能力与固件版本 |
| 26–27、28、29 | `max_payload:u16, max_transactions:u8, roles:u8` | 配置该对端的业务载荷、并发上限及角色 |
| 30–33、34、35 | `heartbeat_ms:u32, major:u8, minor:u8` | 配置存活检测并判定协议版本 |

`capabilities` 的位 0 到 8 依次代表可靠消息、RPC、发布订阅、块流、路由、发现、端到端认证加密、OTA、链路分段。产品填写节点实际交付的能力。管理器采信公告后，可调用 {c:func}`xlink_messaging_limit_peer` 安装载荷和在途上限。往返路径还需分别满足接口 MTU 与回复空间。[链路绑定](bindings.md)

目录以 UID 和实例号分配单播地址。同一身份在有效期内再次申请会得到原地址。已有可信节点可用 ASSIGN 代办预配，管理端也可直接预留地址并通过产品渠道写入设备。维护程序应周期性调用 `xlink_directory_expire()`。查询结果借用到下次目录变更。

公告和心跳由 `xlink_announcer_poll()` 推进，每次至多发布一个到期事件。以心跳周期 100 ms 的已公告节点为例，最近一次接收到合法心跳后的 150 ms 进入可疑状态，到 300 ms 离线。心跳携带的应用状态、健康值与链路在线资格分别记录。重启后的新会话由管理端按可信关系接纳。[会话与权限](security.md)

## 参数、诊断、日志、文件与时间

| 操作 | 接纳与完成的边界 |
| --- | --- |
| 写参数 | 产品参数表声明 ID、可写性和有符号 32 位范围。先校验范围，再调用可选持久化回调，成功后才更新内存值 |
| 读诊断 | `DIAGNOSTICS` 同时报告 uptime、应用状态、健康和故障位。业务用自身定义解释各状态值 |
| 取日志 | `LOG_RANGE` 返回半开区间。按序号读取，已经覆盖的记录返回 `XLINK_NOT_FOUND`。固定环每槽占 `6 + max_text` 字节。发布一条实时日志默认用优先级 7 |
| 读写文件 | 产品把 `u16` ID 映射到对象。非空读写区间必须落在当前文件大小内。设备错误、访问权限与何时算写入持久介质由产品后端兑现 |
| 采样时钟 | t1、t4 来自请求方，t2、t3 来自响应方，单位均为微秒。{c:func}`xlink_clock_estimate` 算出远端减本地的偏移及扣除处理时间的往返延迟。应用决定是否调节时钟 |

## 可恢复升级

更新端口通过一系列有偏移的 RPC 写入不活动槽。每个请求使用一个业务事务，整个映像共享一个持久的 transfer ID。中断后以 `UPDATE_PROGRESS` 返回的 `committed` 继续。可直接在主机上复现一次“写入 53 B、重启、续传、验签、请求激活”。[完整升级与恢复教程](ota.md)

## XLI1 签名映像

XLI1 的映像总长度等于固件载荷字节数加 112 B。最后 112 B 由 48 B 描述和 64 B Ed25519 签名组成。描述含魔数、产品目标、版本、固件长度及 SHA-256。授权的更新服务先验证暂存区的真实字节，再请求平台选择启动映像。{ref}`签名与目标校验 <ota-image>` · [主机工具](ecosystem.md)
