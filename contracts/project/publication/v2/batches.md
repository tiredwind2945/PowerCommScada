# 同工程聚合发布 v2（schemaVersion 1）

原操作查询响应附加 `queriedOperationId`，精确等于请求的操作ID；领域 `operationId` 始终为批次创建操作ID，不能代替命令的查询身份。Web按操作者和工程保存原操作ID、批次ID及冻结请求。刷新只恢复查证入口，不自动写入或派发；明确查证后如需重试，仍使用原请求、原CAS和原操作ID。

批次是新的显式入口，既有单节点接口保持兼容。POST `/api/v1/publication-batches` 携带 `schemaVersion:1,projectId,revisionId,batchId,operationId,expectedProjectRowVersion,expectedRevisionRowVersion,nodes`；nodes为1..16个排序唯一的 `{nodeId,artifactRowVersion}`，必须精确等于同修订实际启用采集通道及显式派生输出目标的归属并集。工件、定义摘要、原生输入/输出及全部引用由服务端核验。创建只保存待授权批次及原节点任务，不发Prepare或Activate。

同一工程最多一个未结束批次；固定operationId、actor与完整请求摘要幂等，变更载荷冲突。所有版本为正uint64十进制字符串。批次创建、成员、原节点任务、小型操作回执及共享审计同事务。批次首成员publicationId等于batchId，其他成员ID由batchId/nodeId确定；它也是共同安全安装计划的预留身份，不构造伪节点或模型。

GET `/api/v1/publication-batches?projectId=...&batchId=...` 查询原批次；GET `.../operations?projectId=...&operationId=...` 查原操作。POST `.../dispatch` 或 `.../reconcile` 携带 `schemaVersion:1,projectId,batchId,operationId,expectedBatchRowVersion`，分别显式派发尚未执行成员或只核查原成员。每次发送重验当前同条project.publish及首次激活project.activate、真实节点会话、能力和冻结工件。请求成功接纳不等于节点或工程已生效。

成员复用原Prepare/Activate/ConfigState协议。每节点Applied必须先持久记录原任务与实际目标修订、工件摘要、原publicationId及认证会话证据，然后仅到`node_applied_pending_commit`；不独立推进工程、不独立安装安全图。正常有界调度逐成员执行，同批次的安全预留不相互覆盖。任一断线/拒绝/未知将批次置blocked，关闭工程最终出站；保留每节点实际不同修订，不能把已应用节点恢复成pending或重发Activate。

未知状态只发送原任务ConfigState查询。只有当前认证结果中actualRevision/publicationId/modelSha256精确匹配原成员，才能补记原Applied证据。若精确证明仍为原基线，记录knownOld；其他内容保持unknown。明确补偿 POST `.../retry-known-old`（同command另加nodeId，内部动作`retryKnownOld`）必须使用新operationId、批次CAS及当前授权，并重新取得当前认证ConfigState原基线证明，只重置该未完成、未Applied成员的准备状态；冻结目标内容不改变。禁止对completed或已Applied成员使用补偿，不自动回滚或发送历史激活。

只有全部成员持久Applied且仍匹配冻结草稿、当前授权、安全计划和原activeRevision时，才一个SQL事务共同推进工程/修订、所有原任务、批次及安装安全图。此后状态`committed_waiting_ready`，安全头仍保留batchId闭锁。最终运行Ready需要所有输入节点同修订完整可信快照，纯输出节点需要当前认证会话、实际ConfigState、协商derivedPointInputV1与冻结工件证明；纯输出不造空采集快照。所有证明与当前实例租约/授权/安全图共同满足后，才原子清除安全头闭锁并报告ready。

ready是当前运行证明，非永久SQL成功标志。失联、授权/图变化或证明失效立即闭锁；服务重启清除旧会话运行证明，保留逐节点Applied和已提交批次，不重发激活。实例租约失效后仍要求显式重启，不以续租/重连恢复过期证明。完整备份包含批次、成员与操作凭证；普通工程克隆不复制执行资格。未具备所需节点能力时拒绝，不能丢字段或忽略输入节点降级。

当前批次 GET 在领域回执外附加 `runtimeReady:boolean,operationReceipt:false`；operations 返回冻结回执并附加 `operationReceipt:true`。每个 nodes 项含 nodeId/publicationId/artifactRowVersion/modelSha256/inputCount/derived/taskStatus/taskRowVersion/rowVersion/appliedProof/readyProof。proof缺失使用null，inputCount和版本用十进制字符串。sources返回 numeric schemaVersion:1、projectId/revisionId/projectRowVersion/revisionRowVersion与排序nodes；节点还含modelSha256/inputCount/derived。创建201，派发与核查接纳202，查询200；任何接纳均不代表运行Ready。

schema43完整备份增加 `project.publicationBatches`、`project.publicationBatchNodes` 与 `project.publicationBatchOperations` 三项。归档包装 `schemaVersion:1,recordType:publicationBatchArchive,kind:batch|node|operation,executionEligible:false,record`；头记录冻结排序nodeIds，成员保留原任务的来源/工件版本、摘要、发起人及基线，操作保留原收据与实际操作者。导出使用同一RR快照，源目录双向核对精确成员、原task及冻结来源/工件证明，缺项、额外成员或不符拒绝。克隆/普通工程导入丢弃执行记录，完整备份也只产生归档证据，不恢复调度资格。
