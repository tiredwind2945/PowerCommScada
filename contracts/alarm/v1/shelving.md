# 本次发生的告警搁置

POST `/api/v1/alarms/shelve` 使用当前会话、Origin/CSRF 和同条 `alarm.shelve` 点范围授权。载荷 schemaVersion=1，包含 projectId、ruleId、occurrenceId、acknowledgementId（本次操作稳定 ID）、expectedRowVersion（十进制字符串）、durationSeconds（0～86400 整数）、reason（1～512 UTF-16 码元纯文本）。0 表示提前解除。时间、操作者由服务端生成，不接受客户端审批或时间。

搁置只影响本次 occurrence 的提示，原始活动/恢复/确认/质量/序号不变，新 occurrence 不继承。到期比较服务端 UTC，不产生伪造恢复事件；状态读取暴露 `shelvingActive` 及最后操作的原因/操作者/时间/期限。重新同步不续期，时间回退到操作前不激活搁置。允许解除陈旧发生，但新搁置要求活动且同步确定。

操作与当前运行状态 CAS、共享审计同事务持久化。状态检查点有搁置时 schemaVersion=2，旧无搁置保持1；外层运行记录与包参与器版本保持，内容校验依赖新版检查点解码器。FullBackup 保留完整状态与审计；普通工程导入不恢复运行资格。通知/声音不得把恢复或补发输入当作新的实时通知。
