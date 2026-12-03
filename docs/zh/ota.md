# 中断后继续一次签名升级

首块 53 B 已经确认，测试强制终止了承载设备端点的 C 进程。重新连接时，管理端需要确认暂存的是哪份映像、哪些字节已经持久化。XLink 用非零 `transfer_id` 标识这次升级，用 `committed` 记录连续写好的字节数。RPC 序号只标识其中一次请求。{ref}`升级端口 <service-ports>` · [RPC 事务](messaging.md)

## 在主机上复现

在仓库根目录使用启用 POSIX、OTA 和 OpenSSL 的 Linux 主机构建，准备好 Python 3 与 OpenSSL 3。下面的集成用例自己创建临时测试密钥和文件，启动 C 设备端点，在回环 UDP 上与 Python 管理端通信。

```sh
cmake --preset host
cmake --build --preset host --target xlink_ota_peer
ctest --preset host -R '^integration\.signed-ota-cli$' --no-tests=error --output-on-failure
```

| 观察点 | 测试实际检查的值 |
| --- | --- |
| 准备映像 | 352 B 固件加 112 B 签名尾部，共 464 B。transfer ID 为 42 |
| 首块成功后 | `(phase, id, total, committed) = (1, 42, 464, 53)`，测试强制终止 C 进程 |
| 使用相同存储重新启动 | C 端使用新通信会话。客户端恢复同一份映像，从偏移 53 继续，完成时返回 `(3, 42, 464, 464)` |
| 下一份映像签名错误 | 设备拒绝验签，先前选择的映像 42 仍是启动目标 |

通过时 CTest 显示 `integration.signed-ota-cli ... Passed`。用例逐字节检查暂存映像以及状态文件里的启动选择。文件后端用 `fsync` 和同目录原子替换保存进度。[集成用例源码](https://github.com/X-Gen-Lab/xgen-link/blob/main/tests/integration/test_ota_cli.py) · [软件与板级验证](qualification.md)

(ota-checkpoints)=
### 十个检查点中断位置

另一组用例先选中内容不同的旧映像 41，再升级到 42。下表每行有两个中断位置。提交前，临时检查点已经写入并 `fsync`，正式文件仍是旧记录。提交后，`renameat` 已替换正式文件，目录的 `fsync` 已成功。两次都在 RPC 回复前用 `SIGKILL` 终止进程。终止后直接读回正式记录、暂存字节和启动选择。新进程再通过 UDP 报告进度并接收同一个操作的重试。

| 操作 | 提交前重启 | 提交后重启 |
| --- | --- | --- |
| `BEGIN 42` | 启动映像 41 仍被选中，暂存文件 42 已准备好 | 42 进入 WRITING，偏移为 0，启动选择仍为 41 |
| `WRITE 42`，首块 53 B | 暂存文件内已有这 53 B，进度仍为 0，同块在原偏移重写 | 进度为 53，重发同块按已有字节核对。不同内容返回 `XLINK_CORRUPT` |
| `FINISH 42` | 464 B 齐全，阶段仍是 WRITING，重试会重新验签 | 42 已 VERIFIED，启动选择仍为 41 |
| `ACTIVATE 42` | 42 已 VERIFIED，启动选择为 41 | 同一条持久记录同时给出 SELECTED 和启动选择 42 |
| `ABORT 43` | 下一次传输 43 仍在 WRITING，启动选择为 42 | 43 已 ABORTED，同一 ID 无法再开始，旧启动选择和字节保留 |

提交后丢失回复的五种操作还会在新会话中各重复一次。每次都能收到成功回复，期间再次写入检查点会使测试失败。

### 同一执行者能停顿多久

夹具可在准备、写块、验签三个同步回调内暂停执行者。这时从同一个 UDP 套接字排入一笔独立的 `DEVICE_INFO` 查询。每个回调默认保持 50 ms，期间两笔请求均无回复。放行后必须收到升级请求的成功回复以及 36 B 设备信息。可在仓库根目录更改等待时间，单位为毫秒。

```sh
python3 tests/integration/test_ota_cli.py build/host/tests/xlink_ota_peer --hold-ms 100
```

输出中的 `held_ms` 是探针发出后观察到的停顿，`release_to_both_replies_ms` 是放行到主机收到并解析两份回复的时间。这组数值来自本机 UDP、文件系统和进程调度。产品要用板卡测量擦除、编程及验签占用执行者的最长时间，再与控制请求的时限及接收缓冲容量核对。[单一执行者与驱动](porting.md)

## 一次写块在什么时候完成

```{figure} figures/ota-recovery.svg
:alt: 一次升级由 EMPTY 进入 WRITING、VERIFIED 和 SELECTED。WRITING 与 VERIFIED 均可中止，PROGRESS 给出可继续写入的偏移。

同一 transfer ID 的阶段和操作。WRITE 推进已提交偏移，PROGRESS 读取检查点。FINISH 完成设备验签后才允许 ACTIVATE。
```

| 操作 | 设备成功回复前必须完成 | 中断后如何继续 |
| --- | --- | --- |
| `BEGIN` | `prepare` 准备不活动槽，`save` 原子保存 ID、总长度、阶段及零偏移 | 相同 ID、相同长度可继续。正在写入或已验证时，另一 ID 返回忙。已中止的操作使用新 ID |
| `WRITE` | 从 `committed` 写入非空数据并持久化，再保存新偏移 | 若写入后、保存偏移前掉电，产品后端须能在原偏移重写相同字节。重复块完全落在已提交区内时逐字节核对，部分重叠和跳过偏移会被拒绝 |
| `FINISH` | 所有字节齐全，`verify` 核对暂存区与固件策略，保存 VERIFIED | 失败后检查进度与错误。通过验签的暂存区由平台保持稳定，直至选择 |
| `ACTIVATE` | `select` 原子提交启动选择以及 SELECTED 检查点 | 若产品随后重启，通过受信的新会话按 ID 查询 `UPDATE_RESULT`，解释产品报告的启动结果 |
| `ABORT` | 将 WRITING 或 VERIFIED 保存为 ABORTED | 中止后可用新 ID 重新开始。进入 SELECTED 后的启动确认或回滚由 Bootloader 实现 |

请求正文的前 8 B 是 `id:u32` 与 `offset:u32`。设对端可接收的明文业务载荷为 P、当前路径可用请求载荷为 L，则单块固件字节数上限为 `min(P, L) − 8`。例如 P 和 L 均为 64 B 时每次最多写 56 B。主机工具还会取 `--chunk` 指定的较小值。回程需容纳进度记录的 13 B 业务载荷和 RPC 回复开销。[Wire 开销](wire.md) · [介质与 MTU](bindings.md)

(ota-image)=
## 制作 XLI1 映像并传送

文件从低到高依次为固件、48 B 描述、64 B 签名。描述由 `XLI1`、目标编号、版本、固件字节数和固件的 32 B SHA-256 摘要组成。三个数值是小端 `u32`。签名覆盖整个描述。设备端的 {c:func}`xlink_image_verify_ed25519` 使用预置公钥、目标编号与最低版本校验暂存内容。

下面的命令在新的临时目录给示例固件签名。目标编号和版本对应上面主机用例的策略。

```sh
export PYTHONPATH="$PWD/tools"
ota_dir="$(mktemp -d)"
printf 'xlink demo' > "$ota_dir/firmware.bin"
openssl genpkey -algorithm Ed25519 -out "$ota_dir/test-key.pem"
openssl pkey -in "$ota_dir/test-key.pem" -pubout -out "$ota_dir/test-public.pem"
python3 -m xlink ota-sign "$ota_dir/firmware.bin" --key "$ota_dir/test-key.pem" \
    --target 0x1234 --version 7 --out "$ota_dir/firmware.xli"
```

预期签名报告中 `payload_bytes` 为 10，`image_bytes` 为 122。产品发布时使用已配置在设备信任链中的发布密钥。映像签名证明发布者和字节完整性。设备还要对发出擦写、激活请求的节点单独授权。[对端身份与服务授权](security.md)

已配置节点 2 的测试部署可按下例传送。将地址换成测试端点，确保设备信任对应发布公钥、允许源节点 1 并有可写的不活动槽。已要求端到端保护的部署同时传入已配置的 `--association` 与 `--state`。[主机端认证配置](ecosystem.md)

```sh
python3 -m xlink ota-send "$ota_dir/firmware.xli" --public-key "$ota_dir/test-public.pem" \
    --peer 127.0.0.1:45891 --node 1 --destination 2 --transfer-id 42 --chunk 41
```

默认成功结果为 VERIFIED（阶段 2）。需要设备选择已验证映像时，在可信会话中使用同一份文件和 ID，在命令末尾加 `--activate`。仅查询时使用 `ota-progress`。主机通过 DEVICE_INFO 学习对端能力，静态配置可用 `--peer-payload` 明确指定载荷预算。明文 CLI 的新进程使用新会话，部署须安排对端接纳换代，受保护的 CLI 从持久状态继续分配序号。

## 移植到板卡

产品给 `xlink_update_t` 提供不活动槽容量和 `xlink_update_ops_t`。先验证相同偏移重新写入的耐久性，再分别在擦除、写块、保存检查点和原子选择启动槽时切断电源，读回已确认字节及启动选择。服务端收到 `ENTER_BOOT` 后，由平台在回复排空后进入 Bootloader。真实启动、试运行确认和回滚结果由目标板记录。[驱动装配与排空](porting.md) · [公开 C API](api.md)
