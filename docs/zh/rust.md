# Rust 接入

`bindings/rust` 提供 `xlink-wire` crate。使用者用安全 Rust 构造报文、借用接收缓冲区、编码至调用方存储，并读写 ACK 和 RPC 响应的事务引用。字段校验、TLV、端序和 CRC32C 均由已安装 SDK 的 C 编解码器完成。可用这里的 Rust 端点与 Python 或 C 应用直接交换同一份报文。[Wire 字节布局](wire.md) · [主机互操作工具](ecosystem.md)

## 安装与依赖

需要 Rust 1.85 或更高版本、CMake 3.21 或更高版本、目标 C 编译器和为同一 ABI 构建的 XLink 静态 SDK。Cargo 离线构建，项目中以路径依赖接入。下面的相对路径应按应用所在位置调整。

```toml
[dependencies]
xlink-wire = { path = "../xgen-link/bindings/rust" }
```

从仓库根目录构建并安装宿主 SDK，再导出前缀。包含 OpenSSL 后端的 SDK 还需要目标平台的 OpenSSL 开发包。在 Cargo 构建产品、示例或测试时保留该环境变量。

```sh
cmake -S . -B build/rust-sdk -DXLINK_PROFILE=standard -DXLINK_BUILD_EXAMPLES=ON
cmake --build build/rust-sdk
export XLINK_SDK_DIR="$PWD/build/rust-install"
cmake --install build/rust-sdk --prefix "$XLINK_SDK_DIR"
```

## 报文、所有权与错误

| Rust 操作 | 借用与完成 |
| --- | --- |
| `Packet::decode(frame)` | 调用 {c:func}`xlink_wire_decode` 校验网络包。返回值中的扩展与载荷借用输入，使用期间须保留输入字节 |
| `packet.encode(out)` | 调用方提供固定数组。成功时得到已写入的切片，可直接交给数据报绑定 |
| `packet.reference()` | 取得原请求方的会话和序号，供发起端匹配这笔事务 |

下例在受信任的明文链路上构造对可靠请求的响应，并把错误返回给调用方。字段无效、输出空间不足和报文损坏分别返回 `Error::INVALID`、`Error::NO_SPACE` 和 `Error::CORRUPT`。编码失败时输出数组保留原内容。

```rust
use xlink_wire::{reference_tlv, Error, Header, Kind, Packet, RELIABLE};

fn encode_reply<'a>(request: &Packet<'_>, out: &'a mut [u8]) -> Result<&'a [u8], Error> {
    if request.header.kind != Kind::REQUEST || request.header.flags != RELIABLE {
        return Err(Error::INVALID);
    }
    let reference = reference_tlv(request.header.session, request.header.sequence);
    let response = Packet {
        header: Header {
            source: request.header.destination, destination: request.header.source,
            port: request.header.port, kind: Kind::RESPONSE,
            session: 42, sequence: 7, priority: request.header.priority, hops: 8, flags: 0,
        },
        extensions: &reference,
        payload: b"ready",
    };
    response.encode(out)
}
```

示例中的响应方 session 和序号是固定的演示值。产品发送方负责为自身会话分配序号。调用 `Packet::decode(frame)?.reference()?` 可获得请求方的 `(session, sequence)`。客户端还要检查响应种类、源、目的和服务端口。受保护报文的载荷保持密封，认证、重放保护、路由、重试和 I/O 由相应的 SDK 模块负责。

## 主机与 Cortex-M0 验收

crate 固定使用 `#![no_std]`，可直接从标准库程序或无分配器固件调用。宿主示例使用标准输入和输出，与真实 C 和 Python 进程交换二进制报文。完成上面的 SDK 安装后从仓库根目录执行，最后应打印 `C, Python and Rust agree on DATA and both RPC response directions`。

```sh
export CARGO_TARGET_DIR="$PWD/build/cargo"
cargo test --offline --locked --manifest-path bindings/rust/Cargo.toml --all-features
cargo test --offline --locked --release --manifest-path bindings/rust/Cargo.toml --no-default-features
cargo build --offline --locked --manifest-path bindings/rust/Cargo.toml --example wire_peer
python3 bindings/rust/tests/cross_language.py --rust-peer "$CARGO_TARGET_DIR/debug/examples/wire_peer" --c-peer build/rust-sdk/examples/xlink_wire_peer
```

交叉构建使用目标 SDK 的安装前缀及 `XLINK_CMAKE_TOOLCHAIN_FILE`。以下验收需要 GNU Arm Embedded 工具链及 newlib、QEMU Arm 和 Rust 的 Cortex-M0 目标。测试在临时目录构建无标准库静态应用，链接与 C 端点相同的启动代码、链接脚本和 Tiny SDK，在 QEMU micro:bit 中完成黄金报文收发和 RPC 引用校验，成功标记为 `RUST XLINK PASS`。

```sh
rustup target add thumbv6m-none-eabi
cmake -S . -B build/rust-m0 -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/cortex-m0.cmake -DXLINK_PROFILE=tiny
cmake --build build/rust-m0
cmake --install build/rust-m0 --prefix "$PWD/build/rust-m0-install"
python3 bindings/rust/tests/test_cortex_m0.py --sdk build/rust-m0-install
```

Rust 侧已执行 Linux x86-64 和 Cortex-M0 仿真。为其他 Rust 目标准备同一 ABI 的 C SDK、工具链和执行结果。AVR 和 MSP430 的现有 C 端点、RAM 数据及复现方法见[验证与资源占用](qualification.md)。驱动缓冲交接见[移植指南](porting.md)。
