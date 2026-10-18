# Retained alarm transition query v1

`GET /api/v1/alarms/history` 只读检索一个稳定逻辑点保留的真实激活、恢复及人工确认转换，跨原已发布修订和规则；保留既有当前修订单规则 `/events` 及隔离重建 `/recovery`、v1/v2 边界核对的语义。此入口不计算补发告警，不安装状态或重放确认。

严格查询必填 `projectId,pointId,fromSeconds,fromNanos,throughSeconds,throughNanos`，时间窗 `[from,through)` 最多 31 天；所有整数为规范十进制字符串，秒为有符号 64 位，纳秒为 0～999999999。可选 `timeBasis=processed|received`（默认 processed）、原 `configRevision`、`ruleId`、`transitionKind=activated|recovered|acknowledged`、`afterOrdinal`（默认 0）与 `limit`（默认/最多 100）。拒绝重复/未知参数、空可选 ID、非法版本/方法/请求体、非正窗口及溢出。查询和响应 schema 分别见 `history-query.schema.json`、`history-response.schema.json`。

processed 是转换实际处理时间，包括实际人工确认时间；received 是转换保留的原点输入接收时间。确认转换沿用被确认发生的点证据，因此其输入接收时间不等于人工确认时间。源时间可能缺失或不可信，不用于此查询筛选；响应同时保留原源、接收和处理时标、类型、原始质量及操作者。

查询前及返回前核验当前同一角色绑定的 `alarm.read` 和目标点范围，工程须存在且未停用；历史不绑定当前 activeRevision，也不要求旧规则仍在当前修订。SQL 通过原已发布规则先限定目标点，逐行核对完整原规则指纹、关联列与载荷归属，公开计数只涉及该授权点，不返回其他点或工程总数。

新 v25 仅增加工程/ordinal 查询索引，三库同步输入，既有转换编码和 FullBackup 参与器不变，不新增业务持久实体或回填派生字段。按稳定不可变 ordinal 升序扫描，最多实际消费 256 个目标点候选、8 MiB 原载荷，至多返回 limit 个匹配项，报告最多 4 MiB。SQL 设 5 秒执行上限与仓储期限；索引、数据库执行上限和有界结果不构成大窗口或容量验收。

响应严格九字段：`schemaVersion=1,projectId,pointId,filters,events,scannedCount,scannedThroughOrdinal,nextAfterOrdinal,ordering=ordinal`。filters 归一化为 `from,through,timeBasis,configRevision,ruleId,transitionKind,afterOrdinal,limit`，缺省 ID/类型为 null。每条 events 含 ordinal、完整原 rule 与现公开 transition。scannedCount 为实际消费的目标点候选数，scannedThroughOrdinal 为最后消费位置（无候选时等于请求 afterOrdinal）。达到扫描、字节或输出预算时，尚未消费的行不能越过；存在未消费候选时 nextAfterOrdinal 等于 scannedThroughOrdinal 并大于请求游标。过滤后的空页可以继续，不能以空 events 推断没有历史。

续读重复同一冻结条件，仅改变 afterOrdinal；每页即时读，不提供跨页一致性快照或全量计数，并发新增可在后续页出现。页面显示当前匹配/扫描数与下一扫描页，不自动无限扫描。所有输出是已保留转换，不提供历史确认或控制入口。

当前状态筛选在已获授权、已降级同步资格的状态集合上按活动、确认和判定状态做 AND，属于显示筛选；未确认包括无发生实例的正常状态，非同步始终视为不确定，筛选不形成授权或更改状态。等级、站点、设备、批量确认、搁置、声音与导出仍分别建设。

2026-10-18 增量：当前状态已有等级筛选；[单扫描页 JSON 导出](history-export.md)已接入。导出重复当前页查询，权限为同条绑定 `alarm.read` + `alarm.export`，其余完整导出、搁置、声音等范围仍未关闭。
