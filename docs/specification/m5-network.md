# M5 · 多跳路由、组播与跨域 RPC

N1 在 Classic CAN 上发出一笔配置 RPC，两台路由器把完整 Canonical A 信封依次交给 CAN FD 的下一跳。终点收到的请求仍引用 N1 的原事务。若目标位于另一逻辑域，调用者改为访问当前域中受权的网关端点。网关在下游域分配新的事务并保存两段之间的关联。[路由合同](004-addressing.md) · [C API](../zh/api.md#api-network) · [English](en/m5-network.md)

![同域请求经 Classic CAN 和两段 CAN FD 到达服务端，经过两台路由器时余量从 2 降至 0。跨域网关连接两个独立 RPC。](figures/m5-path.svg)

## 装配同域路由

1. 为实例声明唯一的 Domain ID、所拥有的节点和其当前代次。已撤回的节点仍属于本机。命中本机地址后，由目标端点接纳，未知端点、旧代次和暂时撤回都不会落入默认路由。
2. 把每个入站 CAN 记录映射到确定的接口、相邻站与链路代次。Flow 匹配类型、交通类别、双端地址和允许的入口。配置为每条 Flow 提供完整记录上限、最长排队时间和已校核的前向与反馈路径。默认拒绝未声明的来源、路径和外域记录。
3. 在仍有效的候选中按精确节点、较窄区间、默认项排序。范围同样窄时先取低代价、再取小稳定项号。到期租约、关闭的链路、原入口相邻站以及容量不足的出口不能入选。同接口改走另一邻站须显式启用共享总线。
4. 为每条承诺的并发记录预留 COPY 槽。下一跳暂忙时保留原副本、既定出口、序号及绝对截止时间。已接纳工作在出口关闭、代次替换或期限到达时按原路径结束。后续请求或按业务语义发起的新尝试可使用其他已准入路径。

固定表由单一执行者安装和读取。发送回调返回成功表示下一跳接纳了副本，驱动票据、终点接纳和 RPC 结果各自按其合同报告。生产者在配置中计入每跳队列、代理服务和时钟误差，并用最坏情况重新校核路径。[Router 接口](../../include/xlink/network/router.h) · [多跳时限核算](010-qos.md) · [M4 端到端完成](m4-delivery.md)

### 中继只编辑逐跳字段

Canonical 检查器核对内外层 CRC、长度和有序扩展边界，再取出固定地址和身份。余量大于 0 才能中继，余量 0 仍可接纳本地目的。中继把余量减一并更新外层 CRC，中间的 PDU 按原字节复制。未知关键扩展可以通过同域中继，终点按端点合同拒绝不支持的语义。丢失回复后发出的单播重试可以到达服务端去重历史。[Canonical A 编码](007-canonical-encoding.md)

## 组播及其内存上限

Canonical A 用 `0xA7` 表示组 SAMPLE，用 `0xA8` 表示尽力组 EVENT。目的字段此时查组目录，目标代次为组部署代次。组地址与单播是两个独立命名空间。组接纳回调收到的目的字段仍为组号，由产品选择该成员的业务处理。[组格式](007-canonical-encoding.md) · [组目录合同](004-addressing.md)

组 Flow 配置合法上游和固定分支，可以包含本地成员与不同出口。收到新身份时先为本次分发的全部分支预留 COPY 槽及一条去重历史，再发布工作。本地分支进入组接纳回调。组播历史按源节点、源代次、组、种类和消息身份识别副本。SAMPLE 还按 Flow 作用域解释序号。保留时间含右端点，部署以旧记录的最长驻留为下界。分支或历史暂无容量时拒绝新工作，已有分支和历史继续有效。每个分支独立进入后续发送和故障处理。[Router 行为验收](../../tests/contract/test_router.c)

## 网关授权一项操作

上游先向本域网关端点发送 REQUEST。网关把已安装的上游端点、下游端点与各自 Messaging 绑定核对后，要求产品准入回调授权这笔操作，并提供网关本地时钟中的上游绝对截止时间。两域使用不同的节点状态和身份分配器。新建的下游操作从其剩余预算中为上游回复预留时间。

```text
下游截止 = min(当前时刻 + 下游最长预算, 上游截止 − 上游回复预留)
```

一笔代理占用一个有界关联及其结果缓冲。网关将下游结果复制进关联，在后续步进时交给上游 M4 历史。上游重复请求复用这份缓存，源标识和业务结果按本域合同返回。跨域图在装配时为每个代理入口声明正整数层级，下一段如果仍到达代理，则层级须严格下降。各参与实例安装完整的边清单，装配拒绝自环、反向边构成的环及重复入口的层级冲突。[网关接口与状态码](../../include/xlink/network/gateway.h) · [网关行为验收](../../tests/contract/test_gateway.c)

| 结果码 | 网关结果 |
| --- | --- |
| `0xF0` / `0xF1` | 下游超时 / 下游取消 |
| `0xF2` / `0xF3` | 下游不可达 / 下游执行链路错误 |
| `0xF4` / `0xF5` | 下游结果违反代理容量或格式合同 / 到达上游回复预留边界 |

代理转发经双方准入的业务载荷与业务结果码，`0xF0` 至 `0xF5` 留给网关结果。产品提供受信部署、跨域权限和共用 Schema。要求端到端身份持续的业务需使用保留该合同的路径。M6 提供安全关联、凭据时效检查与带租期的快照。[M6 可信服务](m6-assurance.md) · [信任边界](014-security-model.md)

## 构建与验收

```sh
cmake -S . -B build/m5 -DXLINK_BUILD_EXAMPLES=ON -DXLINK_BUILD_TESTS=ON
cmake --build build/m5
./build/m5/examples/xlink_routed_rpc
./build/m5/examples/xlink_gateway_rpc
ctest --test-dir build/m5 --no-tests=error --output-on-failure
```

```text
hops=2->1->0 routers=2 calls=1 completions=1 result=42 replay=1
```

```text
domains=1->2 downstream_transactions=1 calls=1 completions=1 result=42
```

多跳示例先经 Classic CAN 到第一台路由器，再经两段 CAN FD 到终点。第一台路由器遇到一次出口背压，源端遇到一次回复丢失。两次转发把逐跳余量从 2 降到 0，服务端只执行一次。同一 RPC 的返回方向也穿过两台路由器。跨域示例在两个本地邮箱链路之间代理请求，丢弃首份上游回复后重放上游结果。[多跳示例](../../examples/routing/main.c) · [跨域示例](../../examples/routing/gateway/main.c)

在 Linux 测试构建中，可用三条独立的虚拟 CAN 链路运行同一夹具。创建并启用 `xlink-ci`、`xlink-mid`、`xlink-last`。首条链路使用 Classic CAN 的 MTU 16，其余两条使用 CAN FD 的 MTU 72。将接口名传给示例，逐跳通过 CAN_RAW 套接字交换帧。此路径在 Linux `vcan` 复验通过，跳数与结果同上。

```sh
./build/m5/examples/xlink_routed_rpc xlink-ci xlink-mid xlink-last
```

已安装的 CMake 工程可按部署只请求路由内核、CAN 适配器或 RPC 网关。纯路由器从 Codec 获得可路由的字段。网关可通过部署提供的本地邮箱或指定传输收发记录。[组件依赖](002-architecture.md)

```cmake
find_package(XLink 3 CONFIG REQUIRED COMPONENTS network_can gateway)
target_link_libraries(device PRIVATE xlink::network_can xlink::gateway)
```

同一执行者驱动路由和绑定。CAN 适配器交入 M3 RX 已重组的完整记录，向下一段 M3 TX 提交独立副本。产品在释放状态前关停入口、处理链路代次并排空驱动最后一次访问。[CAN 适配器](../../include/xlink/bindings/can/network.h) · [停止与排空](015-lifecycle.md)

(m5-resources)=

## 目标固件资源

路由夹具预留两个 51 B COPY 槽和一条组播去重项。它验证单播出口忙时保留同一转发副本，以及组报文原子接纳本地成员和远程分支。网关夹具为两个 M4 端分配一项在途、一项历史和一项关联，请求与回复均为 2 B。它验证同一上游请求只新建一项下游事务，丢回复时重放结果。[路由夹具](../../tests/resources/network/router.c) · [网关闭环夹具](../../tests/resources/network/gateway.c)

| 目标与工作负载 | Flash | 静态 SRAM | 观测栈 | 剩余 SRAM |
| --- | ---: | ---: | ---: | ---: |
| ATmega328P · 路由 | 17,892 B | 547 B | 246 B | 1,255 B |
| ATmega328P · 网关 | 21,498 B | 476 B | 481 B | 1,091 B |
| Cortex-M0 · 路由 | 7,848 B | 320 B | 420 B | 15,644 B |
| Cortex-M0 · 网关 | 9,079 B | 376 B | 696 B | 15,312 B |
| ATtiny85 · 路由 | 超出 8,262 B | — | — | — |
| ATtiny85 · 网关 | 超出 11,526 B | — | — | — |

以上为开启优化的参考工具链结果。剩余 SRAM 已扣除静态区和观测栈。两个镜像分别链接各自能力，路由夹具仅组合 Network 和 Codec，网关夹具通过逻辑回调驱动双向 RPC。链接映射核对堆分配、本地采样内核和 CAN 驱动的符号均未被拉入。MSP430 模拟器也执行了两个工作负载。[ATmega328P](../../tests/resources/network/atmega328p.json) · [Cortex-M0](../../tests/resources/network/cortex-m0.json) · [ATtiny85](../../tests/resources/network/attiny85.json)

```sh
python3 tests/resources/network/measure.py all --output build/m5-network
```

跨链路示例使用生产帧调度、组帧、解帧与端点。默认驱动提供可控的模拟链路，Linux 测试还可通过内核的虚拟 CAN 链路复验。物理链路时延、驱动最后访问与嵌套中断栈峰值进入 M8 实板验收。[测量入口及工具链](../../tests/resources/network/measure.py) · [里程碑](README.md)
