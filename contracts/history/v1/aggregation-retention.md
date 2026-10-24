# 类型化聚合与保留边界 v1

聚合通过 `/api/v1/history/aggregate` 对同一工程单点的接收时间窗进行同连接一致快照扫描；最多3650天、31天桶、512桶、64页、每页500条、16MiB输入及10秒。按明确 bucketSeconds 分桶，输出原样本首尾/最小/最大、精确数量及质量/来源/类型断点；整数和decimal不经double排序，不以平均值替代原值，不跨缺数或坏质量连线。空桶明确缺测。预算不足拒绝完整结果，不截断冒充聚合。

保留默认停用；清理只针对 history_samples/history_event_samples，不删除 event_inputs、原始观测或告警恢复输入。真实执行须在同一事务锁定保留头、复核原操作ID/预览摘要/当前授权、固定候选记录，检查未完成消费者/恢复/备份及持久pin；删除、每点边界基线、retainedFrom、操作回执和审计同事务。缺少任何屏障或包参与器时执行闭锁。未知提交只查询原operationId，不重发删除。保留状态、pin、基线及操作证据必须纳入完整备份，不恢复执行资格。

`GET /api/v1/history/retention` 必填 projectId/pointId/kind=history|soe；可选 operationId 查询原回执。`POST` 同路径，schemaVersion=1，action=configure|prepare|execute。configure 另带 expectedRowVersion（字符串）、enabled（布尔）和 retentionDays（1..36500整数）；prepare 另带 expectedRowVersion、operationId；execute 只带原operationId。未知字段拒绝，管理动作要求当前同条**工程范围** history.read+history.retention.manage，execute 额外要求同条绑定包含 history.retention.execute，且提交前重新核验；写入要求精确Origin/JSON/CSRF。前端不提交actor、cutoff、候选或批准字段。

每次准备最多1000条/8MiB候选，服务端按当前保留天数计算截止，120秒内候选摘要和保留头版本均须匹配。密集同纳秒输入无法在预算内确定完整时间边界时拒绝，不把半个时标当retainedFrom。清理为显式逐批动作，不自动循环或定时删除。默认1095天仅为初值，未启用不删；启用或调整天数不等同执行清理。

已持久retainedFrom始终阻止旧输入重新插回历史；这是显式保留缺口，不伪造成功写入。普通读取与导出须显示保留边界，跨边界查询不宣称缺数之前仍完整。完整实例的SELECT-only快照通过原生RR同时读取记录及保留证据；服务内导出/聚合另建立持久pin。pin由原任务释放，崩溃遗留pin继续保护，不能因过期或重启自动解除。
