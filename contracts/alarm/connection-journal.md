# 节点连接观测持久日志

连接日志复用共享审计事件 v1 / identity.administrationAudit 备份载荷 v2。这是中心运行观测，不是告警发生、确认或点值。没有新 HTTP 写动作或权限。

事件 action=forward.connection.observed，moduleId=integration.forward，actorId=scada-runtime，subjectType=node，subjectId=可信节点ID，projectId=该会话准入时的工程ID，context.configRevision=准入时修订（允许尚无发布版本的空值）。details.phase=connected/disconnected，details.nodeId=节点ID；context.sourceId=本次日志实例UUID，context.requestId=epoch:<中心会话代次>，context.reasonCode=断开原因或 admitted。occurredAtUtc 为中心观测时间，不代替设备源时标。outcome=success 表示记录观测，不表示连接健康。

日志实例还写 forward.connection.journal 的 started/stopped 生命周期标记，projectId 为空、subjectType=audit、subjectId 为实例UUID。未见 stopped 不证明具体离线起点；仅表示该记录区间结束未经确认。停止标记携带当前累计 count（丢失/失败数），超过计数字段上限时饱和，健康指标保留完整计数。

单工作线程 FIFO、不合并，最多1024条待处理记录（含执行中）；容量满拒绝新记录并累计 rejected。SQL或连接失败后本实例停止接受新记录，已有未提交记录计 failed，不自动重试提交结果未知项。健康检查 forward-connection-journal 报告 pending/committed/failed/rejected；任何缺口保持 degraded，直到新日志实例启动。崩溃前尚在内存队列的事件不保证保存。已持久记录沿共享审计快照、摘要校验、完整备份及隔离恢复保存；克隆不带运行审计。

重启不从历史日志恢复 connected、不补造离线事件、不触发通知或控制。独立告警发生/恢复/确认仍需后续状态机，不能将本日志称为完整离线告警。
