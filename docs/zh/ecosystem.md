# 主机工具与互操作

从仓库根目录运行本章命令，使用 Python 3.10 或更高版本。先生成一份共享载荷，再用回环 RPC 核对收到的字节。在产品接入时，可沿用同一个服务端口和载荷格式。[第一次运行](quickstart.md) · [标准端口](services.md)

| 想做的事 | 使用的入口 | 可观察的结果 |
| --- | --- | --- |
| 在 Python 和 C 之间共享业务载荷 | `idl` | 同一 JSON 定义生成 C 头和 Python 模块 |
| 检查一次调用或一份抓包 | `simulate`、`rpc`、`monitor`、Wireshark | 回显的十六进制值、采集点的报文与计数 |
| 接入已有应用 | ROS 2 桥、[Rust 绑定](rust.md) | 话题上的字节数组、Rust 与 C 共享的 Wire 报文 |

`PYTHONPATH=tools python3 -m xlink` 直接运行库内工具。安装 `python3 -m pip install ./tools/xlink` 后可使用 `xlinkctl`。基本工具只用标准库，认证通信的 Python 依赖用 `python3 -m pip install './tools/xlink[security]'` 安装。映像签名和验签还需 OpenSSL 3 命令行。

## 静态业务编解码

IDL 是 UTF-8 JSON，声明 `name`、`version`、`port_id` 和顺序排列的 `fields`。字段支持 8、16、32、64 位有符号或无符号整数，可用正整数 `count` 定义固定数组。编译前生成 C11 头和独立 Python 模块。Python 编解码器校验类型、整数范围、数组元素数和精确载荷长度。C 编解码器按字节操作调用方存储，字段使用固定宽度类型，接收时校验完整长度。

```sh
export PYTHONPATH="$PWD/tools"
python3 -m xlink idl examples/flagship_ecosystem/motor_status.json --out build/schema
PYTHONPATH=build/schema python3 -c 'from motor_status import MotorStatus, PORT; sample = MotorStatus(1200, -300, 24000, 2500, 0); print(hex(PORT), sample.encode().hex())'
```

生成的 `motor_status.h` 提供 `motor_status_encode()` 和 `motor_status_decode()`。`motor_status.py` 暴露 `MotorStatus` 以及 `PORT`、`VERSION`。输出应为 `0x1100 b004d4fec05dc40900000000`。这 12 个字节是业务载荷，业务双方绑定同一版 schema 和端口。网络头、扩展和校验字节的解析见 [Wire 字节布局](wire.md)。

## UDP 客户端、节点模拟器和监视器

在两个终端分别运行下面的命令。模拟节点 9 提供单播 echo RPC，接纳一次后退出。`--port` 指逻辑服务，`--peer` 和 `--listen` 指链路地址。模拟器为已接纳 RPC 缓存返回值，重复请求复用缓存。`--cache-seconds` 应覆盖发送方的完整重试期限，`--cache-size` 由该期限内可接纳的请求数决定。模拟器面向开发测试，默认绑定本机回环。

```sh
PYTHONPATH=tools python3 -m xlink simulate --listen 127.0.0.1:45891 --node 9 --port 0x1100 --count 1
```

看到 `listening` 后，在第二个终端发送含零字节的载荷，成功时输出 `00ff`。

```sh
PYTHONPATH=tools python3 -m xlink rpc --peer 127.0.0.1:45891 --node 2 --destination 9 --port 0x1100 --hex 00ff
```

库入口为 `xlink.Client`、`xlink.Packet`、`xlink.encode` 和 `xlink.decode`。`Client.request()` 等待匹配本机 session、请求 sequence、源、目的及服务端口的响应。重试沿用原事务身份。`Client.send_reliable()` 等待 DATA 或 EVENT 的端到端 ACK，`Client.write_block()` 发送带偏移的 STREAM 块。请求超时以秒表示。明文客户端重启后，由部署方协调远端切换会话。一个清晰界定为可信的物理或本地连接可使用明文模式。

监视器在独立 UDP 端口读取镜像的完整报文，逐包输出 JSON。将网络副本送到监听端口 45892，再在输出中按节点、端口和会话定位一次交互。汇总包括有效字节、无效报文、最近节点、会话、请求和响应的观测间隔。收到 ANNOUNCE 后按节点自己的心跳周期计算在线、可疑和离线，HEARTBEAT 更新应用状态与健康状态。受保护载荷保持密文。观测时延含镜像传输和采集时间，抓包统计受实际镜像位置限制。

```sh
python3 -m xlink monitor --listen 127.0.0.1:45892 --count 100 --timeout 10
```

## 受保护的主机通信

`rpc`、`ota-progress` 和 `ota-send` 可指定 `--association peer.json --state counters.sqlite3`。私有配置中的本地节点、远端节点和两端 session 必须与节点上预置的可信关联匹配。密钥路径相对该配置文件，每个方向读取 32 字节原始密钥。下面是结构示例，部署时填入该方向已授权的实际参数。

```json
{
  "node": 1, "session": 23, "remote": 2, "remote_session": 41,
  "tx": {"key_id": 1, "key_file": "to-device.key", "prefix": 17, "floor": 0},
  "rx": {"key_id": 2, "key_file": "from-device.key", "prefix": 31, "floor": 0}
}
```

客户端在首次使用 nonce 前以 SQLite 事务保留计数器，RPC 编号和已验签的 64 项重放窗口也写入该数据库。使用同一实际密钥与前缀的所有进程必须共享持久状态或使用不相交的预留范围。状态已丢失或回滚时，部署方须先更换密钥域或恢复可信高水位，再启用该节点。每个请求重试重新加密。[端点认证与重放窗口](security.md) · [事务和会话换代](messaging.md)

## 签名和上传固件

`ota-sign` 制作 XLI1 文件，`ota-send` 可恢复已经持久化的传输，`ota-progress` 查询设备上的检查点。确定同一映像和 transfer ID 后，可先验证再选择启动。签名工具、可执行回环演练、生产设备的授权和掉电责任统一见[中断后继续一次签名升级](ota.md)。

## ROS 2 和 Wireshark

在已载入 `rclpy`、`std_msgs` 的 ROS 2 环境中，桥使用两个独立 `UInt8MultiArray` 主题和一个有界 UDP 套接字。`--from-ros` 生成单向 EVENT，`--to-ros` 只发布配置的对端、目的节点、端口上的明文无确认 DATA 或 EVENT。该绑定适用于已建立信任的链路，ROS 接收回调与 UDP 轮询运行在同一执行者上。

```sh
python3 -m xlink ros2-bridge --listen 127.0.0.1:45892 --peer 127.0.0.1:45891 --node 1 --destination 2 --port 0x1100 --from-ros /robot/tx --to-ros /robot/rx
```

Wireshark 可在个人 Lua 插件目录加载 `tools/xlink/xlink.lua`，或通过 `tshark -X lua_script:tools/xlink/xlink.lua` 加载。默认 UDP 端口为 45891，也可使用 Decode As。过滤器支持 `xlink.src`、`xlink.port`、`xlink.ref.seq`、`xlink.secure` 和 `xlink.crc.good`。解码器按完整数据报区分 CRC 错误和长度截断。

在仓库根目录可执行以下两项独立验收。首项在官方 Jazzy 镜像内创建真实 ROS 发布和订阅并完成双向 UDP 往返。第二项调用本机 TShark，读取临时 pcap 的正常、CRC 错误、截断报文并检查解码字段。[验证环境与边界](qualification.md)

```sh
docker run --rm --network none -e ROS_DOMAIN_ID=61 -e ROS_AUTOMATIC_DISCOVERY_RANGE=LOCALHOST -v "$PWD:/project:ro" ros:jazzy-ros-core python3 /project/tests/integration/test_ros2_bridge.py
python3 tests/integration/test_wireshark.py --tshark tshark
```
