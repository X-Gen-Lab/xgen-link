# 管理服务与固件升级

每个逻辑节点可借用一份 `xlink_services_t`，把 `xlink_services_dispatch` 绑定到 Messaging 的 `default_service`，把 `xlink_services_observe` 绑定到 `on_message`。所有回调在节点 owner 的串行上下文运行。产品决定每个节点暴露的服务、持久化时机和权限。未安装服务授权回调时，节点只公开设备信息。

## 标准端口

下表中的整数使用小端序。RPC 请求与结果由 Wire 事务引用关联，失败原因透过 RESPONSE 的结果扩展返回。ANNOUNCE 和 HEARTBEAT 使用 EVENT。文件标识符和参数标识符在产品的 schema 中确定。

```text
Port    Operation         Request                             Response
0001    DEVICE_INFO       empty                               capability record [36]
0002    ANNOUNCE          event: capability record [36]
0003    HEARTBEAT         event: uptime_ms:u32, app:u8, health:u8
0004    ASSIGN            uid[16], instance:u16, lease_ms:u32  node:u16
0005    DIAGNOSTICS       empty                               heartbeat[6], faults:u32
0006    CLOCK_SAMPLE      t1_us:u32                           t1_us,t2_us,t3_us (u32)
0010    PARAMETER_GET     id:u16                              value:i32
0011    PARAMETER_SET     id:u16, value:i32                   empty
0020    LOG_RANGE         empty                               oldest:u32, next:u32
0021    LOG_READ          seq:u32                             time_ms:u32, level:u8, n:u8, text[n]
0022    LOG_EVENT         event: time_ms:u32, level:u8, n:u8, text[n]
0030    FILE_SIZE         id:u16                              size:u32
0031    FILE_READ         id:u16, offset:u32, size:u16        data[size]
0032    FILE_WRITE        id:u16, offset:u32, data[...]       empty
0040    ENTER_BOOT        empty                               empty
0041    UPDATE_BEGIN      transfer_id:u32, size:u32           empty
0042    UPDATE_WRITE      transfer_id:u32, offset:u32, data   empty
0043    UPDATE_PROGRESS   empty                               phase:u8, id:u32, total:u32, committed:u32
0044    UPDATE_FINISH     transfer_id:u32                     empty
0045    UPDATE_ACTIVATE   transfer_id:u32                     empty
0046    UPDATE_ABORT      transfer_id:u32                     empty
0047    UPDATE_RESULT     transfer_id:u32                     product outcome:u8
```

## 发现、能力与租约

设备信息固定 36 字节。偏移 0 至 15 为设备 UID，16 为逻辑实例号，18 为能力位，22 为固件版本，26 为可接收的最大应用载荷，28 为最大并行事务数，29 为角色位，30 为心跳周期毫秒数，34 和 35 为协议主次版本。能力位依次描述可靠、RPC、发布订阅、流、路由、发现、AEAD、OTA 和链路分片。配置应填写本节点实际提供的能力。链路封装、路径 MTU 和回程预算由部署独立约束。

`xlink_announcer_poll()` 每次最多发布一个到期的公告或心跳，使用节点的真实序号和出口。成功后返回下次相对等待毫秒数。发布背压保留到期状态。静态叶节点也可以只响应设备信息查询。动态地址分配由已入网的受信管理节点通过 ASSIGN 代办首次预配，或由产品直接调用 `xlink_directory_assign()` 后在链路外写入目标节点。

管理器按设备 UID 与逻辑实例号分配单播地址。同一身份的重复申请返回原活跃地址。地址或身份与活跃公告冲突时返回 DUPLICATE。心跳必须对应已公告的源与会话，时间按管理器本地单调毫秒计。经过 1.5 个心跳周期进入怀疑状态，经过 3 个周期释放在线资格。新 incarnation 在旧租约过期后可重新公告。维护循环调用 `xlink_directory_expire()`，间隔小于 2³¹ 毫秒。查询得到的目录视图借用至下次修改。

服务授权回调在目录或配置写入前运行。产品可以从基础设施维护的可信绑定取身份，对保护端口要求已验证的 `XLINK_F_SECURE`。发现成功后，可把受信的负载和事务上限应用到 `xlink_messaging_limit_peer()`。密钥、节点权限和下一跳授权由部署显式建立。

## 参数、诊断、日志、文件与时间

参数表定义 ID、存储、可写性和有符号 32 位边界。写入先校验范围，再调用可选持久化回调，成功后发布新值。诊断分别报告应用状态、健康和故障位。日志使用调用者提供的固定环，每项占 `6 + max_text` 字节。读取者先取得序号范围，再按序号取记录。覆盖前的序号返回 NOT_FOUND。实时观察者可订阅 LOG_EVENT。调用 `xlink_log_publish()` 按序号发布已留存的记录，默认优先级为 7，拥塞时仍可从历史日志读取。

文件服务按产品映射的整数 ID 和字节偏移操作。读写范围必须落在当前文件大小内，成功写入覆盖整个请求区间。产品的文件回调负责设备错误、耐久性与对象权限。时间采样使用请求的本地 t1、服务处理时的远端 t2 和 t3、请求方收到响应时的 t4。四个值均为微秒。估算返回远端减本地的偏移和扣除服务处理时间的往返延迟。设备分别处理硬件时间戳、时钟调节和采样质量。

## 可恢复升级

设备先接纳授权的 BEGIN，按块写入不活动槽，随后核验映像和发布者，再原子选择启动映像。transfer_id 绑定到这一份确切映像，由管理端分配非零值。块请求含 8 字节的 ID 与偏移，数据容量取实际路径和节点明文载荷上限的较小值再减 8。Tiny 可用单事务 RPC 完成全部过程。若 36 字节信息回复超出路径预算，管理端可预设目标载荷上限。

```text
EMPTY → WRITING → VERIFIED → SELECTED
          └────────┴──────→ ABORTED
```

持久 checkpoint 记录阶段、ID、总字节数和连续已写字节数。恢复后通过 PROGRESS 取得下一偏移。已提交范围内的重复块逐字节核对，匹配即成功。跳过偏移、部分重叠和内容冲突均拒绝。相同 ID 重新 BEGIN 接续原进度。已中止的操作使用新 ID 重启。

`prepare` 准备不活动区域，`write` 完成可耐受掉电的设备提交，`save` 原子发布 checkpoint。两者之间掉电时，平台须能安全重写相同偏移的相同字节。仅有整页擦除的 Flash 需要产品实现合适的页级恢复。FINISH 调用 `verify` 核对已存映像并持久化 VERIFIED 阶段。平台须保持已验证区域内容稳定直至选择。ACTIVATE 的 `select` 原子提交启动选择和 SELECTED 阶段。设备启动后的确认或回滚状态通过 `result` 查询。ENTER_BOOT 请求由产品在回复排空后执行切换。

## XLI1 签名映像

开放的主机验证实现使用 OpenSSL 流式 SHA-256 和 Ed25519。文件由有效负载和固定 112 字节的 trailer 组成。签名覆盖前 48 字节的 manifest，其中包含魔数、目标、版本、映像长度和有效负载摘要。签名公钥和最低可接受版本由设备配置。验证器逐段读取已存字节，检查目标、版本、防篡改摘要和发布者签名。传输范围中的大小包含 trailer。

```text
payload[N] | "XLI1" | target:LE32 | version:LE32 | N:LE32 | SHA256(payload)[32] | Ed25519(manifest)[64]
```

主机可通过 CLI 签名并分块传送。恢复时沿用同一文件和 transfer ID。新的发送端进程或节点使用新会话，产品先完成相应的可信身份切换。开启固件签名验证的升级服务仍按部署策略独立授权擦写请求。

```sh
xlinkctl ota-sign firmware.bin --out firmware.xli --key release.pem --target 0x1234 --version 7
xlinkctl ota-send firmware.xli --peer 127.0.0.1:7400 --node 1 --destination 2 --transfer-id 42 --activate
```

原生集成测试通过真实 UDP 与 C 端点传送第一个块，在确认后终止进程，重启后由 Python CLI 查询持久进度、续写并激活。第二个传输使用损坏的签名，检查上一个已选映像和选择记录。POSIX 测试用文件同步与同目录原子替换模拟持久介质；各平台通过自己的 Flash 端口验证掉电窗口和实际启动选择。
