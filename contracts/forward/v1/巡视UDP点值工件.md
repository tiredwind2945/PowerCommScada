# 巡视 UDP 点值运行工件 v1

节点运行模型继续使用 Framework 模型 schemaVersion 6。巡视点值通道的 UDP sender `config.payloadProfileId` 必须明确为 `ev8000.point.v1`；根对象另含 `ev8000Outputs`：

```json
{"schemaVersion":1,"channels":[{"channelId":"output-channel","profile":"ev8000.point.v1","stationId":0,"timestampZone":"Asia/Shanghai","missingSourceTime":"sendTime","mappings":[{"bindingId":"output-binding","monitorIndex":0}]}]}
```

`channels` 非空；其通道 ID 与专用 profile 的启用 UDP sender 一一对应。站号及每通道内的监控索引为 0～65535，绑定 ID 和监控索引在该通道不可重复，绑定必须是该通道启用的 DataOutput，且全部启用输出绑定必须被映射；源类型限单点和模拟量。时区为有效 IANA ID，缺失源时标策略为 `reject` 或 `sendTime`；使用发送时刻不能视为源时标。ACK 关闭，质量损失需显式确认。扩展不完整、通道标识不匹配、专用 profile 缺少扩展或扩展指向通用 profile 均拒绝。节点仅在校验内存副本时将专用 profile 转为 Framework 可识别的通用值，实际运行必须装配专用端点；不可回退为通用 UDP。

发布前中心和节点必须显式协商 `ev8000PointOutputV1`，节点声明、Welcome 协商及 Prepare 的 requiredCapabilities 均须具备该能力；不支持的旧节点不能接收这一工件。

此报文参考 EV8000 点值响应，含六位小数、无质量字段且 UDP 无接收确认。质量异常不发送，模拟量可能舍入。目的地址、站号和监控索引应与接收方约定，接收方现场兼容性仍须实测。现有无扩展的通用 UDP 工件与其 key 语义保持不变。
