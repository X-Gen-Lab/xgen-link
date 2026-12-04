# M6 · 可信时间、安全关联与配置

一条速度样本从源节点生成，经路由器送到目标端点。设备先验证来源，再用时钟映射估计源龄，最后按当前策略交付。接纳和采用分别检查权限及年龄。各模块使用调用方提供的状态和缓冲，可按部署独立裁剪。[模块边界](002-architecture.md) · [消息语义](005-message-semantics.md) · [English](en/m6-assurance.md)

![源端封装、逐跳转发、接收认证与采用时复核](figures/m6-assurance.svg)

## 同一份记录的两段寿命

1. 发送方向绑定实际密钥对应的稳定命名空间、nonce 前缀和安全关联。先持久预留计数区间，再取出一个计数并调用密码提供者。发送失败或上层取消仍消耗该计数。可靠重试保留业务身份，另取计数封装。
2. D2 经过已装配的受信路由时保留关联、计数、可见头部、密文和标签。路由器递减跳数并重算外层 CRC。端点核对配置所允许的身份、双端代次和保护范围。标签及绑定验证通过后，才推进重放窗口。
3. 接收执行者用已认证的源戳和本地观测构造保守年龄区间。策略核对当前授权及凭据期限。进入应用队列的记录由应用复制或独立持有。采用时以同一份身份及源戳复核权限和年龄。撤销或过期会阻止尚未发生的采用。[编码合同](007-canonical-encoding.md) · [信任模型](014-security-model.md) · [时间合同](013-time-model.md)

| 记录 | 含 4 B SAMPLE 的完整信封 | 适用条件 |
| --- | ---: | --- |
| 受信明文 Canonical A | 51 B | 产品静态准入该链路与发布方。 |
| D1 逐跳保护 | 80 B | 邻站终止关联。跳数纳入认证。 |
| D2 端到端保护 | 80 B | 对端验证业务方向。中继在配置的信任边界内递减跳数。 |
| 带源戳的 D2 | 94 B | 目的端按绑定的时钟域核对代次，并计算保守年龄。 |

D1 和 D2 都使用 ChaCha20-Poly1305。nonce 为 `prefix:u32 LE || counter:u64 LE`。安全描述符和可见 Canonical 头进入关联数据，D1 再纳入跳数字节。业务负载与内层 CRC 加密，标签占 16 B。链路可观察头部和关联号。要求端到端保护的路由拒绝明文与 Compact 输入。M6 的保护转发覆盖单播。[受保护格式](007-canonical-encoding.md) · [路由配置](m5-network.md)

## 从时钟证据到可采用窗口

四时间戳把两端单调时钟建立为偏移区间。更窄的单向延迟界需要独立证据。部署同时提供量化误差和相对漂移，保持期间按漂移率向外扩张误差。代次错误、时钟回退、失锁超出保持窗口或换算溢出时，停止依赖该映射的接纳。

| 能力 | M6 接口兑现的证据 |
| --- | --- |
| T1 | 换算窄计数器差值，要求两次观测的真实间隔小于半区。 |
| T2 | 将生产到锚点的已声明驻留上界与后续本地经过时间相加。 |
| T3 | 通过映射和已认证源戳计算源龄区间，检查年龄及凭据窗口。 |
| T4 | 计算在声明的误差、门控及驱动抖动下可预约的有效时段。 |

四戳 `[10000,12800,12820,11020]` µs 的保守往返偏移为 `[1800,2800]` µs。若另外证明前向延迟在 `[700,900]` µs、反向在 `[100,300]` µs，偏移可收窄到 `[1900,2100]` µs。目标读数 26,850 µs 对源戳 20,000 µs 得到 `[4750,4950]` µs，满足 5,000 µs 时限。采用、门控和安全动作归产品执行者。[算法与精度](013-time-model.md) · [速率和时隙](010-qos.md)

## 谁能改变配置

数据平面读取完整的已发布计划。控制面验证发布者、候选版本与期限，再检查身份冲突、地址、Flow、Schema、路径和配置容量。产品验证回调为具体路由、密码关联和资源预算提供证据。全部成功后才安装一个快照。验证或持久确认失败时，上一个完整版本可按自己的期限使用。

发现信息进入有限的候选表。产品独立核验节点、分配权限并安装受权快照。没有管理者时，预先装配并明确选择静态策略的 Flow 继续工作。受管理 Flow 的配置过期时关闭该策略下的接纳。要求跨重启保持更新顺序的部署提供可信恢复下界或单调存储。[配置边界](002-architecture.md) · [部署原则](../adr/README.md)

## 在 Linux 上复验计数恢复

启用 `XLINK_BUILD_SECURITY_LINUX` 后，SDK 提供 OpenSSL 3 ChaCha20-Poly1305 和 Linux 文件计数器。部署提供已打开且可信的私有目录，首次显式初始化实际密钥和前缀的计数状态。文件由进程间锁保护，写入先同步临时文件，再原子替换并同步目录。已确认的持久上界独立于业务关联号。重启后从持久上界继续，舍弃上一租约未用的尾部。

接收方向重启后保持关闭。产品提供能够排除旧密文的可信下界，或在独立密钥域启用新关联。文件系统须兑现锁、原子替换和同步语义。产品恢复过程须排除退役存储快照。文件校验负责发现结构损坏。产品确认最后访问后释放端口及密钥材料。[Linux 提供者](../../include/xlink/ports/linux/security.h) · [轮换与排空](015-lifecycle.md)

```sh
cmake -S . -B build/m6 -DXLINK_BUILD_SECURITY_LINUX=ON -DXLINK_BUILD_EXAMPLES=ON -DXLINK_BUILD_TESTS=ON
cmake --build build/m6
./build/m6/examples/xlink_trusted_sample
ctest --test-dir build/m6 --no-tests=error --output-on-failure
```

```text
sample adopted=1 replay_rejected=1 expired=1 revoked=1 resumed_counter=8
```

示例把 4 B SAMPLE 编成 94 B D2 信封，路由器将跳数从 1 减至 0。首次样本可以采用，重放被拒绝。有有效标签、源龄上界恰为 5,000 µs 的样本也被拒绝。另一条样本通过接纳后在采用前撤销权限，应用回调仍保持一次。计数器重开持久文件后从 8 继续。示例使用已预置的两份管理快照，管理版本水位记录在内存；持久计数另通过真实文件恢复。[示例源码](../../examples/trusted_sample/main.c)

```cmake
find_package(XLink 2.3 CONFIG REQUIRED COMPONENTS assurance security_linux)
target_link_libraries(device PRIVATE xlink::assurance xlink::security_linux)
```

(m6-resources)=

## 目标固件资源

策略夹具运行 T3 四戳换算、严格年龄与凭据边界，以及两份受管理快照的安装与撤销。保护接纳夹具组合 D2 编解码、会话、管理、时间和单槽采用复核。后者为明文记录、受保护信封、解封装工作区和应用样本分别预留 51 B、94 B、65 B 和 4 B。[策略夹具](../../tests/integration/assurance/policy.c) · [保护接纳夹具](../../tests/integration/assurance/protected.c)

| 目标与工作负载 | Flash | 静态 SRAM | 观测栈 | 剩余 SRAM |
| --- | ---: | ---: | ---: | ---: |
| ATmega328P · 时间与管理 | 13,104 B | 468 B | 327 B | 1,253 B |
| ATmega328P · 保护接纳 | 29,976 B | 967 B | 767 B | 314 B |
| Cortex-M0 · 时间与管理 | 5,728 B | 112 B | 416 B | 15,856 B |
| Cortex-M0 · 保护接纳 | 12,880 B | 534 B | 1,016 B | 14,834 B |
| ATtiny85 · 时间与管理 | 超出 3,456 B | — | — | — |
| ATtiny85 · 保护接纳 | 超出 18,910 B | — | — | — |

剩余 SRAM 扣除静态区和观测栈。两个夹具都在 MSP430 仿真运行。MCU 夹具用测试提供者核对密码、授权和存储的调用边界，保护夹具使用内存租约。表中大小用于计算可移植模块及其缓冲开销，产品须另行计入实际密码、计数持久化、应用和中断开销。OpenSSL 和文件提供者按上述 Linux 验收独立运行。[ATmega328P](../../tests/integration/assurance/atmega328p.json) · [Cortex-M0](../../tests/integration/assurance/cortex-m0.json) · [ATtiny85](../../tests/integration/assurance/attiny85.json)

```sh
python3 tests/integration/assurance/measure.py all --output build/m6-assurance
```

`all` 需要 AVR、Arm 和 MSP430 的交叉工具链及模拟器。[测量入口](../../tests/integration/assurance/measure.py)

M7 的机器人参考部署使用可信静态绑定和 T2 驻留证据。M8 使用台架核对实际时钟误差、物理时延、掉电持久性、密码驱动及 DMA 的最后访问。[M7 参考部署](m7-deployment.md) · [里程碑](README.md) · [公开 C 接口](../zh/api.md#api-assurance)
