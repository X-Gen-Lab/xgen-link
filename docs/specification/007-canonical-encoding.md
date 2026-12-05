# 007 · Canonical 表示与逐跳信封

生产组件 `xlink::codec` 读写 M1 选定的 Canonical A。它处理完整逐跳信封，读写调用方提供的字段和缓冲。由 `xlink::endpoint_can` 接入业务 Flow 时，运行时另外核对部署清单、代次和接纳权限。[编解码接口](../../include/xlink/codec/canonical.h) · [端点适配](../../src/bindings/can/endpoint.c) · [M1 实验结果](m1-results.md)

[English](en/007-canonical-encoding.md)

**M0 合同。** 端点将逻辑 Message 编成不可变 PDU。Router 根据同域目的地址转发，逐跳信息归信封所有。Binding 将整个信封映射到链路记录，必要的分段只在该跳重组。业务 Stream 的偏移和提交进度归端点所有。[寻址](004-addressing.md) · [传输](009-transport.md)

**M1 编码基线。** M1 布局覆盖同域单播的 SAMPLE、REQUEST 和成功 RESPONSE，固定向量为独立实现提供逐字节比较的输入。M4 在同一表示中增加 EVENT、ACK、STREAM 和 RESPONSE 的业务状态。部署静态装配服务、Flow 与 Schema。C 接口返回的载荷视图借用原始信封，调用方在最后一次使用前保持输入有效且内容稳定。

## 不可变 PDU

所有多字节整数按小端解释，无填充。一个给出完整边界的输入记录包含 `header[H] || payload[P] || crc32c_le[4]`。接收时先检查部署上限，再从已确认的记录长度内读取各段。

| 字节偏移 | 编码 | A 候选含义 |
| --- | --- | --- |
| 0 | u8 | 高四位为 Canonical A 标记。完整类型编号为 `0xA1` SAMPLE、`0xA2` EVENT、`0xA3` REQUEST、`0xA4` RESPONSE、`0xA5` ACK、`0xA6` STREAM、`0xA7` GROUP_SAMPLE、`0xA8` GROUP_EVENT |
| 1 | u8 | flags，本候选发送零，收到任何非零值拒绝 |
| 2 | u8 | 声明的交通类别，0 Critical、1 Realtime、2 Transactional、3 Background。部署核对该 Flow 获准的类别 |
| 3 | u8 | `H`，从偏移 0 到负载开头，含固定头和全部 TLV |
| 4–5 | u16 | `P`，仅计业务负载字节，可为零 |
| 6–7 / 8–9 | 两个 u16 | 源单播 Node ID。目的类型按记录种类解释为 Node ID 或组号 |
| 10–11 / 12–13 | 两个 u16 | 源、目的 Endpoint ID |
| 14–15 | u16 | 双方共用的 Domain ID |
| 16 至 H 前 | TLV 序列 | 零段或多段，按消息类型检查必需项 |
| H 起 | P B，随后 4 B | 业务 Schema 定义的负载，随后为 CRC32C |

地址字段均为非零值。不同域或组目的使用相应合同和表示。固定头的位宽容许 `16 ≤ H ≤ 255`、`0 ≤ P ≤ 65535`，几何上限为 65,794 B。部署为每条路径设置更小的 PDU 上限。向量使用 128 B。在 16 位 `size_t` 目标上，先确认 `20 ≤ n ≤ max_pdu`，再检查 `16 ≤ H ≤ n−4` 和 `P == n−4−H`。尾随字节导致整条记录无效。接收长度只参与校验，不能决定无上限的内存分配。

业务载荷长度为 u16。纯 Codec 用 `size_t` 报告完整信封的长度，包含 5 B 逐跳开销。在能容纳该记录的宿主上，SAMPLE、REQUEST 和成功 RESPONSE 各自可以携带 65,535 B 载荷，只带必需 TLV 时完整信封分别占 65,582、65,604 和 65,607 B。超出目标 `SIZE_MAX` 时，`xlink_canonical_size` 返回 `XLINK_NO_SPACE`。M3 的 CAN 绑定另将**完整记录**限制为 65,535 B，因此三类业务的载荷分别最多为 65,488、65,466 和 65,463 B。部署可为具体通道再设更小上限。[C 编解码合同](../../include/xlink/codec/canonical.h)

CRC32C 覆盖从偏移 0 到负载末尾的全部字节，含可跳过的扩展。采用 Castagnoli，多项式反射值 `0x82F63B78`，寄存器起始值和最终异或值均为 `0xFFFFFFFF`，从每个字节的低位处理。ASCII `123456789` 的数值为 `0xE3069283`，尾部写为 `83 92 06 e3`。

## 扩展与端点接纳

每项为 `tag:u8, value_bytes:u8, value[value_bytes]`。tag 的高位指示端点必须理解该项，低七位为 1 至 127 的编号。各项按低七位严格递增，无填充。接收者检查 2 B 项头及整个值均落在 H 内。重复、乱序、编号零、已知项关键位被清除、已知项宽度错误均拒绝。未知可选项按长度跳过，未知关键项在端点拒绝。按剩余头容量最多遍历 119 项。

| tag | value 的小端布局 | 适用类型 |
| --- | --- | --- |
| `0x81` | 源 Generation:u64、目标 Generation:u64、Sample Sequence:u32 | SAMPLE 与 GROUP_SAMPLE 必需 |
| `0x82` | 源 Generation:u64、源 Message ID:u64、预期目标 Generation:u64 | EVENT、REQUEST、RESPONSE、ACK、STREAM 与 GROUP_EVENT 必需 |
| `0x83` | 请求者 Generation:u64、请求者 Transaction ID:u64 | REQUEST 与 RESPONSE 必需 |
| `0x84` | Outcome:u8。0 表示成功，1–255 由具体服务合同定义 | RESPONSE 必需 |
| `0x85` | 所引用的 Message ID:u64、阶段:u8（1 为 RECEIVED，2 为 DELIVERED） | ACK 必需 |
| `0x86` | Stream ID:u64、偏移:u32、边界:u32、操作:u8 | STREAM 必需 |

每种类型仅接纳表中对应的已知项。两端代次须为非零并与有效绑定一致。请求的事务代次等于源代次，回复的事务代次等于目标代次。回复来自应答端自己的消息身份。发起端还要检查源和目的地址与对应代次对调，事务键与在途记录相同，才允许完成。重试维持原逻辑身份。重新封装受保护消息时使用独立的新安全计数器。[消息合同](005-message-semantics.md) · [身份](006-identity.md)

结构、CRC、能力、身份、端点访问策略与时效校验通过后，端点才可接纳投递。失败不能创建事务、推进 SAMPLE 水位或执行服务。明文 Canonical A 的 CRC 检测偶发损坏，授权依据由可信部署提供。需要端到端保护的 Flow 使用下文的 D2 安全信封。静态 SAMPLE 实验映射采用本章 4 B Schema。试验 RPC 绑定 `0101/0050 → 0102/0051`，请求和成功回复均为 2 B，类别为 Transactional，回程方向对调。端点或类别不符、Schema 未唯一恢复或长度违反 Schema 都拒绝投递。[安全](014-security-model.md)

## M4 的投递字段

EVENT 只带 Message TLV。ACK 无负载，既携带自己的 Message ID，也引用原事件的消息号。RESPONSE 的状态字节由服务定义。M3 内核端点继续接纳成功应答，M4 投递路径接纳全部业务状态值。

| STREAM 操作 | 偏移 | 边界 | 负载 |
| --- | --- | --- | --- |
| 1 · OPEN | 经验证的恢复偏移 | 对象总长 | 无 |
| 2 · DATA | 本块首字节偏移 | 0 | 非空 |
| 3 · ACK | 下一个连续字节 | 已授权的绝对右边界 | 无 |
| 4 · FIN | 对象总长 | 0 | 无 |
| 5 · FIN_ACK | 对象总长 | 0 | 无 |
| 6 · ABORT | 0 | 0 | 无 |
| 7 · PROBE | 0 | 0 | 无 |

Codec 校验字节表示和字段形状。部署的信用、授权、代次和重试条件由接收端点校验，同一份端点合同也适用于本地复制邮箱。仅包含必需 TLV 时，EVENT 占 51 B 加负载，ACK 占 62 B，STREAM 占 70 B 加 DATA 字节。[M4 状态机与准入](m4-delivery.md)

公开 C 记录增加用于业务结果与流操作的字节。AVR 上的 `sizeof(xlink_canonical_record_t)` 从 57 B 增至 58 B。C 消费者使用对应的 SDK 头文件重新编译。M1 固定记录的线缆字节逐字节复验通过。

## M5 的组目的

`0xA7` GROUP_SAMPLE 沿用 Sample TLV，把目标代次解释为组部署代次。`0xA8` GROUP_EVENT 沿用 Message TLV。两者把目的字段解释为独立于 Node ID 的组号。仅有必需 TLV 时，完整信封占 47 B 或 51 B，另加业务载荷。业务目的范围、入口、组代次和去重时间由静态组 Flow 决定。组 EVENT 使用尽力交付。[组转发与资源](m5-network.md)

## M6 安全信封

逐跳前缀为 `hops:u8`。其后是 `scope:u8 || association:u32 LE || counter:u64 LE`，然后是可见 Canonical 头、加密的载荷与内层 CRC、16 B 标签、外层 CRC32C。完整信封比同内容的明文信封多 29 B。D1 的范围字节为 `0xD1`，D2 为 `0xD2`。关联数据包含安全描述符和可见头部，D1 还追加跳数字节。配置中的 nonce 前缀与 u64 计数按小端拼成 12 B nonce。

可见头使用可选 TLV `0x07` 携带 12 B 源时间值，依次为非零时钟代次 u32 和读数 µs u64。安全关联提供预期时钟域。目的端检查扩展的格式和代次，标签覆盖扩展字节。包含这一项的 4 B SAMPLE 信封为 94 B。M1 实验中的时标编号保留在固定实验向量中。[可路由信封接口](../../include/xlink/codec/protected.h) · [保护配置与验证](m6-assurance.md)

D2 中继保留安全描述符、可见头部、密文与标签，标签的最终确认由目的端完成。D1 在安全端点终止保护。端到端保护由路由配置明确准入，明文报文不能占用这条 Flow。

## Router 的修改范围

逐跳记录为 `remaining_hops:u8 || immutable_pdu || outer_crc32c_le:u32`。外层 CRC 覆盖前两段，PDU 自身的 CRC 保留。输入上限为 PDU 上限加 5 B，配置时先检查加法可表示。`xlink_canonical_inspect` 检查内外长度、CRC、可路由的固定头和 TLV 边界。Router 查表选择出口，再用 `xlink_canonical_forward` 处理与已校验输入字节相同的自有副本。无需解释的端到端扩展原样透传，包含目标端点必须理解的未知项。

- 目的在本地时可以用余量 0 投递，完整的端点检查仍然适用。
- 目的非本地且余量为 0，丢弃并记录耗尽。余量大于 0 时，输出余量减一，重新计算外层 CRC。对同一次出口背压重试，复用同一份已减一的信封。
- 跨信任域转换由 Gateway 终止并新建获准的操作。每跳的完整性及保密需求必须由实际 Binding 满足。物理重传、数据分段和 CRC 本身均不赋予发布者权限。

## 可复算的业务样本

域 1，`0101/0040 → 0102/0041`（节点和端点为十六进制），代次 7→9，序号 `0x01020304`。静态 Schema 中线速度为 −123 mm/s，角速度为 +45 mrad/s。这个 SAMPLE 占 46 B，分为 16 B 固定头、22 B Sample TLV、4 B 负载和 4 B 校验。

```text
a1 00 01 26 04 00 01 01 02 01 40 00 41 00 01 00
81 14 07 00 00 00 00 00 00 00 09 00 00 00 00 00 00 00 04 03 02 01
85 ff 2d 00
81 aa 86 f3
```

给它加余量 1 的信封，外层校验为 `0a 0a e3 22`。经一个 Router 后余量为 0，外层校验为 `56 0d eb 6d`，中间 46 B 相同。另有一对请求和回复，业务载荷各 2 B，PDU 各为 66、69 B。请求者事务 ID 为 64，请求和回复的 Message ID 分别为 32、136。

独立应用可从已安装的 SDK 只请求 Codec 组件。下面的 `capture` 是应用已有的 CMake 目标。

```cmake
find_package(XLink 3 CONFIG REQUIRED COMPONENTS codec)
target_link_libraries(capture PRIVATE xlink::codec)
```

运行 `python3 tests/vectors/check_encoding.py`。编码校验器输出还原后的逻辑描述，后续的在途匹配、时间判定和端点采用分别由[消息合同](005-message-semantics.md)和[时间合同](013-time-model.md)验收。固定样本同时覆盖损坏的内外 CRC、合法 CRC 下的截短 TLV、未知关键项的转发和端点拒绝、错误代次及回复关联。M1 对比了布局及目标成本，M3 用同一组记录检验单跳收发与当前独立编解码器。[已知答案向量](../../tests/vectors/encoding.json) · [Compact 与 Local](008-compact-encoding.md)
