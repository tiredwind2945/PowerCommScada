# Alarm HTTP v1

所有响应携带 `schemaVersion=1`，禁用缓存，错误使用既有统一错误载荷。

- `GET /api/v1/alarms/draft?projectId=...&revisionId=...`：至多 256 条，返回 `revisionRowVersion` 及授权点范围内的 `rules[{rule,enabled,rowVersion}]`。需要同一绑定满足 `rule.edit` 和点范围。
- `PUT /api/v1/alarms/draft`：严格 JSON `{schemaVersion,projectId,revisionId,expectedRevisionRowVersion,expectedRuleRowVersion,enabled,rule}`；两个版本为十进制字符串，期望规则版本 0 表示新建。规则定义见 `rule.schema.json`。只保存当前基线草稿，不生效；同事务递增修订版本，已生成工件过期。
- `GET /api/v1/alarms/states?projectId=...`：服务端解析当前已发布修订，返回至多 256 条授权 `alarm.read` 的状态。可选 `ruleId`。响应含 `configRevision`、`states`，每条保留 `rule`、状态行版本、active/acknowledged/synchronized/indeterminate、发生实例和确认记录。持久状态不证明当前同步；重启、失联、消费者失败须降为陈旧。
- `GET /api/v1/alarms/events?projectId=...&ruleId=...&afterOrdinal=0&limit=100`：当前修订的单规则转换，按数据库稳定 ordinal 分页，最多 100 条。需要当前 `alarm.read` 和点范围；保留源值、质量、源/接收/处理时标、输入与发生实例。返回 `events` 和 `nextAfterOrdinal`，序号采用字符串。
- `POST /api/v1/alarms/ack`：严格 JSON `{schemaVersion,projectId,ruleId,occurrenceId,acknowledgementId,expectedRowVersion}`；操作者和确认时间由当前会话及服务端生成，客户端审批标志不构成授权。核验 `alarm.ack` 与同一目标点范围、当前修订与具体发生实例，排队执行前再次授权。确认不改变 active，恢复不改变 acknowledged。
- `GET /api/v1/alarms/recovery?projectId=...&pointId=...&afterOrdinal=0&limit=100`：独立消费者的隔离历史转换/缺口，跨保留原修订按稳定点与 ordinal 查询；必须有当前同一绑定的 `alarm.read` 与点范围，查询前及返回前复核，单页最多 100 条。输出始终 `complete=false`，不提供历史确认或安装当前活动态。载荷及完整性限制见 [恢复契约](recovery.md)。
- `GET /api/v1/alarms/anchors?projectId=...&pointId=...&afterOrdinal=0&limit=100`：点范围内归档的可信快照/SOE 游标映射及原规则指纹，跨保留修订读取；同一绑定的当前 `alarm.read` 与点范围在查询前、返回前复核。输入和消费者水位独立呈现，pending/covered/gap 均不证明全输入完整。详细载荷及 SOE-only 限制见 [边界契约](boundary.md)。
- `GET /api/v1/alarms/anchor-replay?projectId=...&pointId=...&startOrdinal=...&endOrdinal=...`：从两个有对应原规则和捕获身份的边界隔离重算中间 SOE，再核对终点原快照；复用当前同一绑定的 `alarm.read` 与点范围，读前/返回前复核。始终 `complete=false, installable=false`，不保存当前状态或推进消费者。范围、原输入限额及缺口见 [双边界核对契约](anchor-replay.md)。

写入口要求可信 Origin、当前会话派生 CSRF；读取在返回前重新授权。256 个规则/工程修订，16 个 HTTP 在途任务。运行输入使用独立有界非合并队列，具体预算及失败行为见实现记录。补发不进入当前活动态，不触发通知或设备动作。

另提供 [检查点核对 v2](../v2/anchor-replay.md)：同样四个严格查询参数及逐次点范围授权，响应版本为 2，增加原起止检查点及候选状态。v1 字段及快照核对语义保持。

`GET /api/v1/alarms/history` 按稳定点及明确时间依据查询保留的真实转换，跨原已发布修订和规则；窗口最多 31 天，扫描空页可继续，不提供历史确认或完整性声明。参数、扫描游标和预算见 [历史查询契约](history.md)。当前显示筛选使用已获授权且已降级同步资格的状态，不改变服务端查询和确认边界。
