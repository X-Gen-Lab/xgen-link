# 从同芯片投递到 CAN 单跳

先让一个 MCU 上的两个逻辑节点交换四字节速度样本，再让两份记录竞争同一个发送邮箱。三个主机示例分别演示本地投递、单跳调度和丢失 RPC 回复后的重试，可在普通开发机运行。

## 构建并运行

准备 C11 编译器和 CMake 3.21 或以上版本。在新检出中启用示例，构建默认 SDK。

```sh
git clone https://github.com/X-Gen-Lab/xgen-link.git
cd xgen-link
cmake -S . -B build/first -DXLINK_BUILD_EXAMPLES=ON
cmake --build build/first
./build/first/examples/xlink_kernel_local
./build/first/examples/xlink_transport_schedule
./build/first/examples/xlink_messaging_demo
```

## 跟随四个字节

```text
flow=70001 sequence=16909060 linear=-123 mm/s angular=45 mrad/s
```

本地示例把两个节点绑定到同一内核。源端点将 `85 ff 2d 00` 提交给 Flow 70001，随即清空原缓冲。内核持有自己的四字节副本。稍后的步进调用目标端点，按小端序读出线速度 −123 mm/s 和角速度 45 mrad/s。序号 `0x01020304` 打印成十进制 16909060。[本地示例源码](https://github.com/X-Gen-Lab/xgen-link/blob/main/examples/multi_node/main.c) · [本地槽的寿命](specification/m2-kernel.md)

## 观察发送顺序

```text
contexts=1 frames=BBBBBBBBBBBBBBBBBBBCCCCCCCCCCCCC control_latency_us=4960
contexts=2 frames=BCCCCCCCCCCCCCBBBBBBBBBBBBBBBBBB control_latency_us=2080
compact channel_us=480 adoption_us=2380 slack_us=2620
```

B 表示后台回复，C 表示控制记录。每个字符占用一个按 160 µs 建模的 Classic CAN 帧。双上下文允许控制记录在首个后台帧后立即参与仲裁，同一份记录从释放到传完由 4,960 µs 缩短到 2,080 µs。最后一行是另一条单帧 Compact Flow 的预算计算，2,380 µs 包含源处理、链路、目的投递和应用采用。[调度示例源码](https://github.com/X-Gen-Lab/xgen-link/blob/main/examples/realtime_control/main.c) · [逐帧时间线与假设](specification/m3-transport.md)

## 丢掉第一次 RPC 回复

```text
rpc calls=1 completions=1 result=42 recovered_reply=1
```

示例在两个节点的本地邮箱之间发送一笔 RPC，主动丢掉服务端首份结果。发起方用同一消息号和事务号重试，服务端从历史重放结果。处理器执行一次，完成回调也发生一次。[可靠交付示例源码](https://github.com/X-Gen-Lab/xgen-link/blob/main/examples/reliable_rpc/main.c) · [切到 CAN 的装配与测试](specification/m4-delivery.md)

## 从独立工程使用安装包

```sh
cmake --install build/first --prefix "$PWD/build/first-sdk"
mkdir -p build/consumer
cp examples/multi_node/main.c build/consumer/main.c
```

将下面内容保存为 `build/consumer/CMakeLists.txt`。应用源码包含 `<xlink/runtime/kernel.h>`，CMake 从安装前缀查找所需的内核组件。

```cmake
cmake_minimum_required(VERSION 3.21)
project(Controller LANGUAGES C)
find_package(XLink 2 CONFIG REQUIRED COMPONENTS kernel)
add_executable(controller main.c)
target_link_libraries(controller PRIVATE xlink::kernel)
```

```sh
cmake -S build/consumer -B build/consumer-out -DCMAKE_PREFIX_PATH="$PWD/build/first-sdk"
cmake --build build/consumer-out
./build/consumer-out/controller
```

运行开发机验收还需 Python 3.10 或以上和 C++17 编译器。下列命令也会从另一个工程验证安装后的 C11 与 C++17 接口。[SDK 组件](architecture.md) · [公开函数](api.md)

```sh
cmake -S . -B build/check -DXLINK_BUILD_TESTS=ON
cmake --build build/check
ctest --test-dir build/check --no-tests=error --output-on-failure
```
