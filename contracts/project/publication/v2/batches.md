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

## 分区工件增量（schema54）

正式装配显式设置 `forwardIngress.partitionedPublication:true`，同时要求 `nodeTrustMode:database_v1` 和身份数据库。默认关闭；旧格式发布上限保持4096，不能靠声明分区格式放宽旧工件。分块输入支持实时历史策略及显式关闭；事件历史、告警、控制和输出仍拒绝，不自动忽略或删除已保存策略。

批次请求仍为 numeric schemaVersion:1。含 `bundle_v1` 的领域回执采用 numeric schemaVersion:2，成员增加 `artifactFormat`（`legacy`/`bundle_v1`）；纯旧格式回执字节结构保持1。当前一次批次不混用两种工件格式。sources新增artifactFormat；分区成员输入总数1..100000，派生标志为false。全部节点共用512MiB工件核验准入预算，逐节点处理。服务端核对冻结清单、计划、每个块、唯一输入归属及完整安全安装计划，任务绑定清单摘要和计划摘要。分区工件只能通过聚合批次推进工程；单节点旧提交路径仍拒绝它。

提交前，各节点分块Prepare/Activate保留原publicationId；数据库提交完成后任务为completed，批次为committed_waiting_ready。中心从已提交任务及不可变工件异步装配分区，未装载时拒绝新数据会话。摄入守卫仅允许当前已提交修订；它不开放用户读取。所有分区快照与同步屏障完成后，保存 `kind:partitionVector` 就绪证明，字段沿用projectId/nodeId/instanceId/sessionEpoch/configRevision/publicationId/modelSha256/committed/observedAt，增加inputCount、planSha256及partitions。每行固定为 `[partitionId,incarnation,streamId,snapshotId,nextSequence,pointCount]`，数字为规范十进制字符串，partitionId排序且唯一，非空分区数及各点数必须与已绑定清单精确一致。不得使用部分分区或历史会话证据置ready。

持久回执不替代实时证明。最终读取栅栏复核当前分区实例、快照、代次及序号；任一分区失同步、会话关闭或授权失效便关闭运行读取。重启将批次恢复为committed_waiting_ready，原completed任务不再Activate；显式reconcile沿用原任务取得新会话完整向量。

schema54保留旧input_count的4096约束，分区成员写入互斥的partition_input_count（1..100000），不以虚假旧计数绕过约束。备份节点记录显式携带artifactFormat时使用归档包装schemaVersion:2，旧节点仍为1；分区向量最多64KiB。恢复仅保存证据，仍不自动恢复执行资格。安全图超过10000点时使用紧凑schema字符串"2"点行，编码总预算仍为8MiB；已有小图schema字符串"1"保持兼容。


## 大容量主归属字典（2026-11-03）

安全图在原 schema 字符串 "2" 紧凑行仍超过 8 MiB 时使用 "3"：额外增加 `owners` 数组，每项为 `[ownerType, ownerId]`；`points` 每项为 `[pointId, ownerIndex, tombstone]`，ownerIndex 为从零开始的 JSON 整数。字典按排序后的点首次出现顺序编码，禁止重复、未引用项、越界/非整数索引，最多2001项。解码还原全部逐点主归属后执行原图验证，读取权限与墓碑语义不变。总编码预算仍为8MiB；旧1/2格式保持可读且未超限时编码不变。工程安装、当前安全图及完整备份共用该解码器；旧二进制不能读取新3格式，含该格式的备份必须使用支持版本校验。

同一认证会话内的分区重同步不撤销已提交配置的摄入授权：运行读取立即失效并通知订阅，只有同一计划/实例/会话中更高分区代次的新快照及同步屏障全部完成，才重新开放。未换代的分区仍须精确匹配原流、快照且序号不回退；旧代次、不同计划/点数或不同会话不得沿用就绪证明。原持久回执不改写，严格旧向量校验仍拒绝换代；节点换会话仍通过原批次reconcile获取新完整向量。授权变更、租约失效和显式发布关闭继续撤销提交授权，不受瞬态恢复规则豁免。

## 按点隔离的配置证明（独立 proof schemaVersion 2）

正常整节点、双端协商 `pointDependencyIsolationV1` 的发布在 ConfigPrepare 中声明该必需能力。
节点应用证明沿原 appliedReceipt/configState，新增 `schemaVersion:2` 和
`requiredCapability:"pointDependencyIsolationV1"`。中心提交后逐节点只读 ConfigState 再核验
修订、publicationId、工件 SHA、实例、会话及 committed；形成同版本
`kind:"configurationApplied"` 的 readyProof，不以输入首值数量作为配置成功依据。
所有参与节点仍须确认；无配置证明、撤权、旧会话与版本不符仍拒绝。采用该证明的节点
不得退回 inputSnapshot/outputState。分区 bundle_v1 与旧节点证据含义不变。

配置证明是发布完成的持久事实，后续数据断线不把原 ready 批次改回失败；实时业务继续
逐点和流资格校验。该协议接入仍不代表新能力已开启，生产广告须等待原始恢复链路验收。
工程包含新证明的记录使用 archive schemaVersion 3，恢复仍 executionEligible=false；旧记录
继续原版本和字节。表结构复用既有证明 JSON，不新增存储实体或更改 SQL 表结构。

含新应用证明的授权批次响应附加 `dataSummary`（schemaVersion 1）：
`configurationApplied:boolean`、`state:pending|partial|complete`、十进制字符串
`inputCount/availableCount/unavailableCount`。只表示当前流可信且品质 good/fresh 的真实输入
数，不含目录或依赖图；坏品质原样继续交付品质告警/历史。断线或恢复会更新摘要，不回写
原发布任务。旧证明响应不添加该字段；零真实输入节点不把派生输出当采集首值。

新配置证明查证在精确匹配当前已提交修订、且已协商隔离能力的会话上执行，不能等待输入
首值或告警恢复边界。该只读查询不暂停点流、原始恢复流水或锚点持久化，不提前确认任何
数据；原未知结果核查仍沿用旧只读封锁语义。查询响应仍必须由发布方精确验证工件和原任务。
已查证 ready 批次的页面每 3 秒读取一次数据摘要；隐藏时跳过、请求不重叠、退出取消，
撤权清空。恢复原请求和状态刷新不得派发新操作。
