# 快速开始

先在主机运行应用入口，再沿一个样本或一笔 RPC 检查队列、帧与交付。相同组件可按 Profile 装入目标固件。

## 构建并运行

准备 C11 编译器和 CMake 3.21 或以上版本。在新检出中启用示例，构建默认 SDK。

```sh
git clone https://github.com/X-Gen-Lab/xgen-link.git
cd xgen-link
cmake -S . -B build/first -DXLINK_BUILD_EXAMPLES=ON
cmake --build build/first
./build/first/examples/runtime/xlink_runtime_demo
./build/first/examples/local/xlink_kernel_local
./build/first/examples/xlink_transport_schedule
./build/first/examples/xlink_messaging_demo
./build/first/examples/xlink_routed_rpc
./build/first/examples/xlink_gateway_rpc
```

## 用静态运行时发送样本

包含 `<xlink/xlink.h>` 并链接 `xlink::runtime`。应用分配 `xlink_t`、静态节点和 Flow 表、序号及缓冲。执行者通过同一入口发布样本、提交事件/RPC 或打开流，调用 `xlink_step` 推进有界工作。用于定时 Flow 的提交携带来源导出的绝对截止。应用可由部署工具生成常量和存储声明。以下输出是一条样本在一次步进中投递给本地端点。

```text
sample=23 work=1
```

[运行时示例](https://github.com/X-Gen-Lab/xgen-link/tree/main/examples/runtime) · [静态配置](guide/configuration.md) · {ref}`应用运行时 API <api-runtime>`

## 跟随四个字节

```text
flow=70001 sequence=16909060 linear=-123 mm/s angular=45 mrad/s
```

本地示例把两个节点绑定到同一内核。源端点将 `85 ff 2d 00` 提交给 Flow 70001，随即清空原缓冲。内核持有自己的四字节副本。稍后的步进调用目标端点，按小端序读出线速度 −123 mm/s 和角速度 45 mrad/s。序号 `0x01020304` 打印成十进制 16909060。[本地示例源码](https://github.com/X-Gen-Lab/xgen-link/blob/main/examples/local/main.c) · [本地槽的寿命](specification/m2-kernel.md)

## 观察发送顺序

```text
contexts=1 frames=BBBBBBBBBBBBBBBBBBBCCCCCCCCCCCCC control_latency_us=4960
contexts=2 frames=BCCCCCCCCCCCCCBBBBBBBBBBBBBBBBBB control_latency_us=2080
compact channel_us=480 adoption_us=2380 slack_us=2620
```

B 表示后台回复，C 表示控制记录。每个字符占用一个按 160 µs 建模的 Classic CAN 帧。双上下文允许控制记录在首个后台帧后立即参与仲裁，同一份记录从释放到传完由 4,960 µs 缩短到 2,080 µs。最后一行是另一条单帧 Compact Flow 的预算计算，2,380 µs 包含源处理、链路、目的投递和应用采用。[调度示例源码](https://github.com/X-Gen-Lab/xgen-link/blob/main/examples/can/main.c) · [逐帧时间线与假设](specification/m3-transport.md)

## 丢掉第一次 RPC 回复

```text
rpc calls=1 completions=1 result=42 recovered_reply=1
```

示例在两个节点的本地邮箱之间发送一笔 RPC，主动丢掉服务端首份结果。发起方用同一消息号和事务号重试，服务端从历史重放结果。处理器执行一次，完成回调也发生一次。[可靠交付示例源码](https://github.com/X-Gen-Lab/xgen-link/blob/main/examples/rpc/main.c) · [切到 CAN 的装配与测试](specification/m4-delivery.md)

## 跨接口和跨域完成一次操作

```text
hops=2->1->0 routers=2 calls=1 completions=1 result=42 replay=1
```

同域示例经两台路由器，把起点的 Classic CAN 连到后两段 CAN FD。第一处出口先返回忙，重试沿用已减一的信封。首份 RPC 回复丢失后，服务端从历史重放结果。[多跳示例源码](https://github.com/X-Gen-Lab/xgen-link/blob/main/examples/routing/main.c)

```text
domains=1->2 downstream_transactions=1 calls=1 completions=1 result=42
```

网关示例使用双方的本地复制邮箱。网关在域 1 终止上游请求，在域 2 新建一笔请求。上游丢回复后从自己的历史获得结果，下游事务仍为一笔。[跨域示例源码](https://github.com/X-Gen-Lab/xgen-link/blob/main/examples/routing/gateway/main.c) · [M5 资源与验收](specification/m5-network.md)

## 采用一条经过认证的样本

在 Linux 上安装 OpenSSL 3 开发头文件，再用独立的示例构建启用安全端口。示例验证受保护的样本，并在采用前执行当前策略。[可信样本与计数恢复](specification/m6-assurance.md)

```sh
cmake -S . -B build/trusted -DXLINK_BUILD_SECURITY_LINUX=ON -DXLINK_BUILD_EXAMPLES=ON
cmake --build build/trusted
./build/trusted/examples/xlink_trusted_sample
```

```text
sample adopted=1 replay_rejected=1 expired=1 revoked=1 resumed_counter=8
```

## 运行机器人参考系统

Linux 参考部署复用上面的示例构建。运行后可以查看叶节点发出的 8 B Compact、控制器限速后的 Canonical 状态，以及穿过中继的配置请求和回复。使用新的输出目录保存这一组记录。[参考拓扑、仿真固件及资源](specification/m7-deployment.md)

```sh
python3 examples/robot/run.py --build build/first --output build/m7-native
```

## 从独立工程使用安装包

```sh
cmake --install build/first --prefix "$PWD/build/first-sdk"
mkdir -p build/consumer
cp examples/local/main.c build/consumer/main.c
```

将下面内容保存为 `build/consumer/CMakeLists.txt`。应用源码包含 `<xlink/runtime/kernel.h>`，CMake 从安装前缀查找所需的内核组件。

```cmake
cmake_minimum_required(VERSION 3.21)
project(Controller LANGUAGES C)
find_package(XLink 3 CONFIG REQUIRED COMPONENTS kernel)
add_executable(controller main.c)
target_link_libraries(controller PRIVATE xlink::kernel)
```

```sh
cmake -S build/consumer -B build/consumer-out -DCMAKE_PREFIX_PATH="$PWD/build/first-sdk"
cmake --build build/consumer-out
./build/consumer-out/controller
```

运行开发机验收还需 Python 3.10 或以上和 C++17 编译器。下列命令也会从另一个工程验证安装后的 C11 与 C++17 接口。[SDK 组件](reference/README.md) · [公开函数](api.md)

```sh
cmake -S . -B build/check -DXLINK_BUILD_TESTS=ON
cmake --build build/check
ctest --test-dir build/check --no-tests=error --output-on-failure
```
