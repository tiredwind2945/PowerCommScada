# 认证导入预检与私有密文暂存 v2

此契约只定义上传、认证和预检；不定义恢复提交。预检通过不得执行 SQL 恢复、迁移、启用修订、发布、规则、会话或控制。

上传端提供有界字节流，服务端生成 opaque artifactId。客户端不能选择本机路径、暂存根目录、密钥引用解析器或来源版本兼容表。服务器持有的 artifact 引用绑定 ownerActorId 与整个密文文件 SHA-256；查询、预检与删除均核对这三个字段。暂存根目录权限 0700，密文和仅含归属/摘要的元数据文件权限 0600；不落地解密记录、身份凭据、口令、密钥或明文报告。

当前 owned 暂存实现在 UNIX 使用固定目录 fd、逐层 O_NOFOLLOW、owner/mode 检查、openat/fstat 与不跟随链接的清理；文件须为当前系统用户拥有的单链接普通 0600 文件。元数据读取上限 1024 字节，目录枚举有数量上限。密文、元数据和目录提交均 fsync。Windows 暂存需独立 ACL/只读句柄实现，当前拒绝启用，不能用 Qt 权限位替代该验收。

认证访问器先将密文复制到私有快照，在同一只读快照上完成全部 GCM tag、EOF、帧、参与器、清单、计数与摘要验证。此前不调用记录 visitor。随后再次读取该快照，以生产参与器的严格 typed codec 校验每条记录；只向 visitor 提供已认证且本条类型校验通过的瞬时字节视图。私有快照只含密文，失败或退出删除。逐块复制、完整验证、逐条访问以及状态 CAS 前后检查最新授权、取消和单次截止时间。错误密钥、篡改、未知参与器/来源版本、超额、超时和撤权均失败关闭。

PreparationService 的 cancel 是拥有线程上的串行持久取消与清理；状态取消后不能再次 prepare。执行中的中断由已授权的 trusted controller 对服务器拥有的 atomic cancellation token 发出，prepare 按块/记录观察该 token；本切片尚未装配 HTTP 取消控制器。不能把当前同步 cancel 方法宣称为跨线程抢占正在运行的 reader。

持久任务由 Uploaded 经 CAS 进入 Validating；成功认证和类型预检后写入 Staged，同时绑定 artifact SHA、认证来源身份域、清单 SHA、validation report SHA 与 staging report SHA。operationId 幂等不能跨 actor 或不同 artifact/digest 复用。取消、拒绝或崩溃使任务失去执行资格；重启将中间状态标为 Interrupted，不能使用旧预检授权继续执行。所有状态动作使用服务器当前主体和实例级授权，不由客户端 approved 字段授予权限。

状态持久修改与共享 audit 在同一仓储事务中，审计只含服务器生成 requestId、稳定 sessionId、grantId/sourceId、任务 ID 与最新授权版本等关联字段。若失败 CAS/数据库错误使任务终态无法确认，暂存保留且返回需 reconcile，不能贸然删除可能仍被持久任务引用的 artifact。

PreparationService 初始拒绝所有请求；在独占的单实例 worker 上成功完成 startup 才可接受操作。startup 先将中间态 Interrupted，再有界读取仓储 retainedArtifacts、逐一核对真实 owner/SHA，保留 Uploaded 与 PendingActivation 的 artifact，最后清理孤儿/中断引用。审计中断事务失败、live 引用读取失败/超限、归属摘要不符均阻止启动且不删除文件。同一已启动 service 不再次执行 startup 清理；重启须销毁旧 worker 后新建。不能根据客户端列表删除文件。

Staged 的报告明确 `commitEligible=false`。报告列出 externalSecretRefs、目标身份冲突审核、跨模块引用与草稿语义审核等后续前提；当前切片没有目标身份映射/冲突解决计划、SecretRef 重封装计划或恢复短事务，因此不允许转为 Committing 或 DataImportedPendingActivation。认证只证明所提供密钥下的字节完整性，不证明来源身份可信。

预检从已认证 identity.accounts typed 记录的 password.pepperRef 实际汇集依赖；任何实际引用未在 manifest.externalSecretRefs 声明都会拒绝，不能用缺失声明隐藏密码 pepper 前提。多声明的外部依赖仍作为未解决门槛保留；本切片不读取或验证其秘密值。

来源 sourceSchemaVersion 仅允许服务器显式兼容表。当前基础默认接受 30、31；新增迁移版本只有在生产参与器与兼容表同步更新并验证后才能启用。不能因 manifest schema 允许一个整数就接受未来数据库版本。
