# 协议控制执行日志 v1（内部持久化契约）

本契约是 Forward 专用 SQLite 执行日志，不是可接收的网络协议，也不开放现场控制。

命令身份为 projectId + commandId。不可变输入包含 targetKey（由可信运行适配器根据实际通道/命令地址生成）、deadline 与完整 command JSON；规范紧凑 JSON 的 SHA256 绑定全部输入。不得由浏览器直接提供 targetKey 或执行日志。

状态为 select_intent → selected → execute_intent → protocol_completed；选择前失败可 rejected，任何不确定阶段可 result_unknown。只有新提交成功的 select_intent / execute_intent 返回 dispatchAllowed；重复请求只读返回记录，不恢复发送资格。selected 保存 Framework 选择 RequestId；版本 CAS 防并发重复推进。协议确认不等于独立反馈验证。

意图、状态和逐条审计在同一事务提交后才发放一次性发送资格；提交不确定一律不给资格。执行意图之后不能仅以失败字符串声明 rejected。result_unknown 保持目标占用，禁止用新 commandId 重试。过期扫描与进程启动恢复把未终态命令转未知，不恢复排队、选择凭据或发送。

独立文件 schema v1 包含 protocol_commands / protocol_audit；v0 只允许空库初始化，未知版本和既有异种库拒绝。单实例文件锁防止活跃日志被另一实例当作重启恢复；SQL 连接只在拥有线程使用。上限 64 MiB、100000 条命令，每命令有限状态跃迁，不清理未知命令腾容量；超限拒绝新意图。备份使用 SQLite 一致性快照，恢复副本须重新初始化并将未终态转未知。

2026-10-23 第二批后续：schema v2在事务内从v1增加可信端点/设备资源、持久journalId、解除元数据和protocol_release_audit，原payload/digest/protocol_audit字节保留。v1未知无法证明历史端点时隔离节点新控制；v2查询严格只读。双人核查解除仅解除占用，命令仍保留原结果未知；消息、短期重新授权及幂等规则见[原日志查证与解除](../../v1/protocol-control-recovery.md)。
