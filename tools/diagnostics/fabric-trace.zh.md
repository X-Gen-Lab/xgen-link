# Fabric Trace 交换

`xlink::fabric_evidence` 使用 SDK 的有界 Trace 队列。每个槽位占一个
`xlink_trace_event_t` 和一个 `xlink_fabric_evidence_annotation_t`。
调用方分配独立的诊断存储。写入通过内存操作复制元数据。
队列满时报告 `XLINK_NO_SPACE` 并记录丢失。写入、读取、导出和退役由
同一个 Owner 串行执行。独立导出方使用另行预算的暂存区。

每条流由生产者 ID、设备启动代次、执行域代次唯一标识。重置序号前更新
启动或执行域代次。产品根据可信采集合同配置生产者权限；同执行域的不同
诊断边界使用不同身份。

| 生产者 | 工作证据 |
| --- | --- |
| 驱动 | 观察、驱动已经接纳、驱动完成 |
| Runtime | 准入、收到 |
| 应用 | 目标实际采用及目标业务完成。请求端消费返回结果时，用反向 Flow 表达该目标。 |

所有生产者都可以报告过期、丢弃、状态、故障和资源峰值。资源池 ID 是生产者本地
编号，单位及容量由产品资源账本定义。状态和故障详情为产品定义的数字码。
应用数据及凭据通过其授权通道保存。

## 导出与使用

生产者绑定精确的格式 3 Manifest 和固件 SHA-256。Owner 先用
`xlink_fabric_evidence_encode_header` 编码导出数量，再连续调用
`xlink_fabric_evidence_read` 读取同样数目的记录。按此顺序拼接标头和记录
字节得到一个 `.xlfx` 文件。采集工作可分批，每个引用的文件须分别匹配
标头、记录长度和摘要。

使用采集清单登记文件摘要、生产者身份与
时钟映射。采集者通过可信通道建立这些绑定。SDK 消费器校验绑定、
部署产物和字节的一致性。时钟映射以左闭右开的有效窗口限定两个保守的
微秒偏移。不同设备使用同一参考时，参考身份须绑定同一代次。
未知映射可省略。预期生产者无法采到数据时，将该生产者的捕获列表留空。
[采集清单 Schema](fabric-acquisition.schema.json)

```sh
python3 tools/diagnostics/fabric_trace.py \
  build/generated/manifest.json capture/acquisition.json \
  --output capture/studio-trace.json
```

Studio 视图为 `xlink.fabric-trace-view` 版本 `1` 的 JSON。它绑定 Manifest 和
System IR 摘要，携带生产者身份、统计与事件。字段 `matches_deployment`
核对端点、代次、消息种类以及主备计划中的链路。任何后来改变的链路代次
需要相应的有效部署证据才可建立匹配。仅由匹配目标应用报告的采用及业务
完成才标为 `recorded_final_use` 或 `recorded_business_completion`。

事件以确定性的 ID 顺序展示。因果顺序由显式前驱决定。消费器核对同记录和
配对反馈之间的操作身份，若缺前驱则保留缺失状态。同生产者时延由本地单调
时钟给出。跨生产者时延要求同参考的有效映射，结果为误差区间，缺少映射
时为 null。身份、计数和时间戳采用精确无符号整数。时钟偏移采用精确有符号整数。
上述字段最大为 64 位。

采集缺失、未导出的记录或队列丢失用 `capture_incomplete` 和入队计数反映。
证据只覆盖已取得的捕获窗口。[标头及记录字节布局](fabric-trace.md#binary-format-1)
