# 主机工具与互操作

Python 3.10 及以上可直接从仓库使用 `PYTHONPATH=tools python -m xlink`。安装 `python -m pip install ./tools/xlink` 后命令为 `xlinkctl`。基础工具只使用标准库。主机侧端到端加密可用 `python -m pip install './tools/xlink[security]'` 安装，签名和公钥验签使用 OpenSSL 3 的 `openssl` 命令。

## 静态业务编解码

IDL 是 UTF-8 JSON，声明 `name`、`version`、`port_id` 和顺序排列的 `fields`。字段支持 8、16、32、64 位有符号或无符号整数，可用正整数 `count` 定义固定数组。编译前生成 C11 头和独立 Python 模块。Python 编解码器校验类型、整数范围、数组元素数和精确载荷长度。C 编解码器按字节操作调用方存储，字段使用固定宽度类型，接收时校验完整长度。

```sh
export PYTHONPATH="$PWD/tools"
python -m xlink idl examples/flagship_ecosystem/motor_status.json --out build/schema
```

生成的 `motor_status.h` 提供 `motor_status_encode()` 和 `motor_status_decode()`。`motor_status.py` 暴露 `MotorStatus` 以及 `PORT`、`VERSION`。示例的线上载荷为 12 字节。在调用双方配置中绑定同一版 schema 和服务端口。

## UDP 客户端、节点模拟器和监视器

下面两个进程在回环上运行一个单播 echo RPC。`--port` 指逻辑服务，`--peer` 和 `--listen` 指链路地址。模拟器为已接纳 RPC 缓存返回值，重复请求复用缓存。`--cache-seconds` 应覆盖发送方的完整重试期限，`--cache-size` 由该期限内可接纳的请求数决定。模拟器面向开发测试，默认绑定本机回环。

```sh
python -m xlink simulate --listen 127.0.0.1:45891 --node 9 --port 0x1100
python -m xlink rpc --peer 127.0.0.1:45891 --node 2 --destination 9 --port 0x1100 --hex 00ff
```

库入口为 `xlink.Client`、`xlink.Packet`、`xlink.encode` 和 `xlink.decode`。`Client.request()` 等待匹配本机 session、请求 sequence、源、目的及服务端口的响应。重试沿用原事务身份。`Client.send_reliable()` 等待 DATA 或 EVENT 的端到端 ACK，`Client.write_block()` 发送带偏移的 STREAM 块。请求超时以秒表示。明文客户端重启后，由部署方协调远端切换会话。一个清晰界定为可信的物理或本地连接可使用明文模式。

监视器在独立 UDP 端口读取镜像的完整报文，逐包输出 JSON。汇总包括有效字节、无效报文、最近节点、会话、请求和响应的观测间隔。收到 ANNOUNCE 后按节点自己的心跳周期计算在线、可疑和离线，HEARTBEAT 更新应用状态与健康状态。受保护载荷保持密文。观测时延含镜像传输和采集时间，抓包统计受实际镜像位置限制。

```sh
python -m xlink monitor --listen 127.0.0.1:45892 --count 100 --timeout 10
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

客户端在首次使用 nonce 前以 SQLite 事务保留计数器，RPC 编号和已验签的 64 项重放窗口也写入该数据库。使用同一实际密钥与前缀的所有进程必须共享持久状态或使用不相交的预留范围。状态已丢失或回滚时，部署方须先更换密钥域或恢复可信高水位，再启用该节点。每个请求重试重新加密。

## 签名和上传固件

`ota-sign` 流式计算固件 SHA-256，再对含产品目标、版本、载荷长度和散列值的 48 字节 XLI1 元数据执行 Ed25519 签名。输出为固件、元数据和 64 字节签名。设备端使用预置公钥、产品目标和防回滚版本检查暂存区。设备信息可以提供最大载荷，已知部署也可显式指定 `--peer-payload`。

```sh
python -m xlink ota-sign firmware.bin --key signing.pem --target 0x1234 --version 7 --out firmware.xli
python -m xlink ota-send firmware.xli --public-key verifying.pem --peer 127.0.0.1:45891 --node 1 --destination 2 --transfer-id 42 --chunk 128
python -m xlink ota-progress --peer 127.0.0.1:45891 --node 1 --destination 2
```

每个 `transfer-id` 只能对应一份精确的签名映像。传输工具从节点的持久检查点恢复并逐块等待写入确认，全部写完后请求设备校验。只有提供 `--activate` 才请求设备选择已验证映像。上面的上传命令以支持 OTA 的设备为对端。可在所需的命令末尾加入已配置的认证选项。激活引起即时重启时，可以在新会话中查询持久状态与升级结果。

## ROS 2 和 Wireshark

在已载入 `rclpy`、`std_msgs` 的 ROS 2 环境中，桥使用两个独立 `UInt8MultiArray` 主题和一个有界 UDP 套接字。`--from-ros` 生成单向 EVENT，`--to-ros` 只发布配置的对端、目的节点、端口上的明文无确认 DATA 或 EVENT。该绑定适用于已建立信任的链路，ROS 接收回调与 UDP 轮询运行在同一执行者上。

```sh
python -m xlink ros2-bridge --listen 127.0.0.1:45892 --peer 127.0.0.1:45891 --node 1 --destination 2 --port 0x1100 --from-ros /robot/tx --to-ros /robot/rx
```

Wireshark 可在个人 Lua 插件目录加载 `tools/xlink/xlink.lua`，或通过 `tshark -X lua_script:tools/xlink/xlink.lua` 加载。默认 UDP 端口为 45891，也可使用 Decode As。过滤器支持 `xlink.src`、`xlink.port`、`xlink.ref.seq`、`xlink.secure` 和 `xlink.crc.good`。解码器按完整数据报区分 CRC 错误和长度截断。

在仓库根目录可执行以下两项独立验收。首项在官方 Jazzy 镜像内创建真实 ROS 发布和订阅并完成双向 UDP 往返。第二项调用本机 TShark，读取临时 pcap 的正常、CRC 错误、截断报文并检查解码字段。

```sh
docker run --rm --network none -e ROS_DOMAIN_ID=61 -e ROS_AUTOMATIC_DISCOVERY_RANGE=LOCALHOST -v "$PWD:/project:ro" ros:jazzy-ros-core python3 /project/tests/integration/test_ros2_bridge.py
python3 tests/integration/test_wireshark.py --tshark tshark
```
