# 持久工程包任务基础 v1

这是内部 Repository/受控任务服务契约，不是已开放的上传、恢复或激活 HTTP API。任务记录不代表源可信、授权有效或目标工程已写入。

任务使用服务器生成的 `jobId` 与服务端持有的 `artifactId`。`artifactId` 是长度至多 64 的不透明稳定 ID；客户端文件名、文件路径、URL、密钥、明文报告及原始包载荷不得进入任务表。任务创建者 `actorId` 必须与私有密文工件的 `ownerActorId` 相同。所有 SHA-256 接口值是 64 位小写十六进制；尚未完成的认证/报告字段为空。

`operationId` 是全局幂等键。相同 `operationId`、任务创建者、工件 ID/摘要及初始来源域返回原任务，不创建第二个任务；异主体或异载荷返回冲突。每个 artifactId 永久只关联一个任务，不同 operationId 复用工件返回 PACKAGE_ARTIFACT_ALREADY_ASSOCIATED；取消/拒绝必须先 owner/CAS 成功再清理密文，创建失败不得删除已关联的工件。幂等命中不构成授权，服务仍须读取最新主体/会话和同一授权绑定。

状态为 `uploaded / validating / staged / isolating / isolated / committing / pending_activation / rejected / cancelled / interrupted`。合法边为：

| 原状态 | 可迁移状态 |
| --- | --- |
| uploaded | validating、cancelled |
| validating | staged、rejected、cancelled、interrupted |
| staged | isolating、committing、cancelled、interrupted |
| isolating | isolated、rejected、cancelled、interrupted |
| isolated | cancelled |
| committing | pending_activation、rejected、interrupted |
| pending_activation、rejected、cancelled、interrupted | 无 |

CAS 同时核对创建者、旧状态与 `rowVersion`，成功版本递增。来源身份域、认证清单摘要和两个报告摘要只能从空值填入，之后不得改写；`staged / isolating / isolated / committing / pending_activation` 必须拥有上述完整摘要。失败只持有稳定错误码，不保存异常文本。拒绝任务必须有错误码。任务进入 committing 前仍需最新授权、目标冲突预检与事务边界；仅记录状态不提交领域数据。导入工程的独立激活仍复用发布授权流程。

`isolating / isolated` 仅表示[全实例 SQL 隔离](recovery-isolation.md)，不构成 pending_activation、实时业务安装或激活。generation 封存和 Job isolated 在同一事务完成；封存后仍可取消，但保留原封存摘要/计数与密文，取消不物理删除历史或活动资源。当前没有从 isolated 自动进入 committing/激活的路径。

单实例工作器在接受请求前完成准备和隔离各自的 `reconcileInterrupted()`：准备仓储将 validating、staged、committing 收口为 interrupted；隔离仓储将 Writing generation 与对应 Isolating job 同事务中断并递增版本。不自动验证、续写、提交或激活，Isolated/Sealed 不自动恢复可执行资格。已上传工件不能通过恢复自动获得执行资格，待激活工程不自动生效。恢复扫描有 10000 条硬上限，超限失败并保持事务不变。

完整备份参与器 `project.packageJobs` 自源数据库迁移 v31 起必需，仅 FullBackup；当前 schemaVersion=2，解码兼容旧 schemaVersion=1。legacy1 不得携带 isolating/isolated，未知 schema3 拒绝。旧 format2/sourceSchemaVersion<=30 完整备份不要求此参与器。v31/v32 来源即使无任务也必须声明零条目；source32 另完整声明 project.recoveryGenerations。导出只产生 `packageJobArchive`：保存历史任务 ID、幂等键、创建者、原状态、来源域及摘要/时间/错误码，省略工件 ID、路径、密钥和执行令牌。解码返回单独的归档值类型，不能作为活跃任务使用；普通工程导入/克隆忽略归档记录。源主体和 sourceIdentityDomainId 只作为历史证据，不映射为目标授权。

本切片提供任务持久化、CAS、中断收口及归档参与器，不宣称完整领域恢复、在线同 ID 替换或自动激活已完成。MySQL 生产适配与真实 MySQL 回归单独验证；Kingbase/DM 仅提供对应迁移输入。
