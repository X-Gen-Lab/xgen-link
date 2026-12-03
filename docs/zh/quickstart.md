# 在主机上运行两次 RPC

让节点 1 查询节点 10，再让节点 10 查询同一设备上的节点 11。两个请求都访问端口 `0x0001`（DEVICE_INFO）。示例在一台 Linux 主机中模拟三个设备的物理端口，实际运行 Wire 编解码、路由和可靠 RPC。

## 构建主机示例

准备 C11 和 C++17 编译器、CMake 3.21 或更高版本、Ninja、Python 3.10 或更高版本和 OpenSSL 开发头文件。首次运行时，从准备存放工程的目录开始。已有检出可直接在仓库根目录执行 CMake 命令。host 预设启用测试与示例。首次配置会查找 GoogleTest 1.16.0，或下载仓库锁定的版本。离线构建可通过 `GTest_DIR` 指向已安装的对应包。

```sh
git clone https://github.com/X-Gen-Lab/xgen-link.git
cd xgen-link
cmake --preset host
cmake --build --preset host --target xlink_network
./build/host/examples/xlink_network
```

```text
remote=1 local=1 CAN frames=19 serial packets=2
```

## 跟随请求到目的地

```{figure} figures/network.svg
:alt: 路径 A 从节点 1 到 10，中间经过一个零业务节点的路由器。路径 B 从节点 10 到 11，两个节点共享一个运行时。

路径 A 和 B 是独立发起的事务。箭头标记请求方向，回复分别与各自请求关联。
```

| 观察点 | 路径 A · 远程查询 | 路径 B · 本地查询 |
| --- | --- | --- |
| 请求 | 节点 1 调用节点 10 的设备信息服务 | 节点 10 调用节点 11 的同一服务 |
| 交付 | Classic CAN 绑定按单跳 MTU 分段。中继还原网络包、选择出口并送入 COBS 串行链路 | 两个节点共享 Runtime。明文单播把内容复制到包槽，在后续 poll 中投递 |
| 完成 | 端点返回 36 B 设备信息。调用方核对回复来源、类型、长度和实例号后计入 `remote` | 独立回调做同样的核对，成功计入 `local` |

`CAN frames` 统计示例两个 CAN 端口实际发出的链路帧。`serial packets` 统计串行绑定发送的网络包。本次普通运行的 19 帧和 2 个包涵盖远端请求及回复。本地业务也完成一次，两条物理链路的计数都来自路径 A。

## 再运行一次端到端保护

```sh
./build/host/examples/xlink_network --secure
```

```text
remote=1 local=1 CAN frames=31 serial packets=2
```

端口、目标节点和业务数据相同。安全扩展与认证标签增大了请求和回复，Classic CAN 需要更多物理帧。保护策略也应用到本地查询。示例自带互操作测试密钥，设备部署时由产品配置可信关联。这里的帧数取决于此示例的消息、绑定和配置。可从[源码中的两个请求](https://github.com/X-Gen-Lab/xgen-link/blob/main/examples/flagship/network.c)追到同一服务处理器。

## 核对构建与接入

| 现象 | 检查 |
| --- | --- |
| CMake 找不到 Ninja、OpenSSL 或 GoogleTest | 安装生成器和开发包，或用 `-DGTest_DIR=/path/to/GTest` 给出精确版本的包目录 |
| 只有普通模式可运行 | 确认构建选用 Full 并启用主机 OpenSSL 提供者，重新配置并构建示例 |
| 需要核验整套 SDK | 执行下列命令构建并测试完整 host 预设，其中包含独立安装目录的 C/C++ 消费测试 |

```sh
cmake --build --preset host
ctest --preset host --no-tests=error --output-on-failure
```

接入实际串口时按[设备移植指南](porting.md)约定 MTU、驱动缓冲和 IRQ/DMA 的所有权。实现独立端点时从[Wire 字节向量](wire.md)开始。需要解释重试、超时或读写同一服务时，参见[消息与可靠交付](messaging.md)和[标准服务端口](services.md)。

主链丢失时，可用同一程序复验单出口和备用路由的恢复时间，或通过 Linux 内核的虚拟 CAN 与 PTY 运行两笔 RPC。{ref}`参考部署验收 <reference-deployment>`
