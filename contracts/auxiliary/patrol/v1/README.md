# 辅控单点巡视 v1

本轮以独立回环巡视主机为对端。没有 `auxiliaryPatrol` 配置时不注册运行接口。启用需辅控业务、身份服务和本机 HTTP 监听。SCADA 将动作交给独立的巡视发送链路，Forward 的点值转发仍使用原有 `ev8000.point.v1`。

```json
{
  "auxiliaryPatrol": {
    "schemaVersion": 1,
    "projectId": "default-project",
    "udpPort": 9300,
    "reverseDirectory": "/absolute/path/to/dedicated-reverse-inbox",
    "mappings": [{
      "equipmentId": "patrol-1", "station": 7, "monitor": 42, "pointType": "singlePoint",
      "alarm": {"ruleId": "patrol-alarm", "pointId": "patrol-trigger", "bindingId": "patrol-trigger-input"}
    }]
  }
}
```

映射最多 32 项。设备和「站号、监控索引」各自唯一。设备必须存在于当前已发布目录且使用巡视监视类型。`pointType` 为 `singlePoint` 或 `analog`；模拟量自动映射须附 `alarm.limit`，值为 `high` 或 `low`。手动下发使用「动作／巡视」，告警发生按匹配类型使用「变位／合或分」或「越限／上限或下限」。自动下发须匹配已配置规则、逻辑点和来源绑定，并通过现有告警联动许可检查。历史、初始化和恢复数据沿既有告警流水线的来源边界处理。

## HTTP

- `GET /api/v1/auxiliary/patrol?projectId&revisionId&equipmentId` 返回 `{schemaVersion:1, canRequest, runs}`。按新到旧最多 20 条，同一条当前角色绑定须含运行工作区和设备读权限。
- `POST /api/v1/auxiliary/patrol` 请求 `{schemaVersion:1, projectId, revisionId, equipmentId, operationId}`，返回 `{schemaVersion:1, run}`。需 Origin、CSRF 和同一角色绑定内的运行工作区、设备读和 `patrol.request`。按原操作号重试返回原记录，其他用户或范围无法沿用该号。发送前再次核验当前版本和授权。
- 记录包含 `operationId`、`source`（`manual`、`alarm`）、`status`（`pending`、`succeeded`、`failed`、`unknown`）、`createdAt`，以及接收实值时的 `observedAt` 和 `value`。时间为 ISO 8601 UTC，数值为有限 JSON number。`pending` 表示已发出请求等待证据。未决请求占用此映射，新的申请返回 `PATROL_BUSY`。

## 结果边界

独占的反向输入目录只供模拟主机交付文件。按 GBK E 格式读取 `.cime`、`.dat` 的「设备状态」「设备联动结果信息」块。文件须原子交付。以站号和索引联合匹配在途请求，按巡视时标核对新旧。只携带成功／失败码的报文缺乏巡视时标，不能单独结清请求。实值、时标和联动结果作为巡视证据，保持和采集点、设备命令及一键顺控分开。

回环试用记录只在当前进程生命周期内可查。重启不重发，反向目录应为当次运行独占。运行审计复用现有审计日志。首版运行保留至多 512 条申请、跟踪至多 2048 份结果文件，达到边界停止接纳新申请并通过健康检查提示。结果超时为 30 秒，此后状态未知，后续可信回传可结清原申请。
