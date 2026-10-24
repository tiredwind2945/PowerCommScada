# 全实例恢复隔离 v1

本轮出口是完整 SCADA 实例的类型化载荷隔离持久化。它覆盖包内所有工程、全局 IAM 与凭据、资源、保留运行/历史/事件和来源档案；不是仅工程配置导入。经过完整认证、严格 typed 校验和当前实例授权的载荷，在受限内存中按块重封装到可信目标密钥域，再写入独立 SQL generation。配置及身份业务表、activeRevision、现运行目录、会话、节点准入、控制和转发输出不因隔离成功改变。

这是内部 C++ 服务/Repository 与输出契约，不是客户端上传请求、审批对象、SQL 脚本或 HTTP 恢复 API。公开计划摘要、工件 ID、任务 owner、来源包内的 grant 或 `approved` 字段均不能授予权限。独立激活、身份操作提交、生产来源信任与机密审核以及历史关联证明仍按各自门槛处理。

## 状态与完成含义

Generation 状态为 `writing / sealed / cancelled / interrupted`。Writing 可撤销；仅在全部原始记录写入、逐块回读认证、完整记录重组及计数/摘要核验后封存。Sealed 也可撤销为 cancelled，但保留原封存摘要、完整计数与密文，撤销不等于物理删除。取消、异常、撤权、密钥变化、截止或重启不能把部分内容认定为 sealed，也不自动续写。

PackageJob 增加 `isolating / isolated`，正常路径为 `staged → isolating → isolated`。它们不表示 `pending_activation`，不代表数据已经安装进实时业务库。源任务与源 generation 均以独立档案类型导出，不能恢复为当前任务或执行资格。

输出 [isolation-response.schema.json](isolation-response.schema.json) 只有九个顶层字段：schemaVersion、scope、generation、job、blockers 和四个完成标记。generation 与档案 header 相同，但不含 sourceManifest；job 只含 jobId、state、rowVersion。`isolatedDataPersisted` 当且仅当 generation.state 为 sealed；`pendingRegistrationComplete / liveDataInstalled / activationEligible` 恒为 false。原恢复计划的 blocker 完整保留，不因储存成功消失。

## 持久归属与授权

generationId 由服务端生成，jobId、ownerActorId、源与目标证据、目标 key reference/version、计划摘要在创建后不可替换。普通 API、规则或运行消费者不能读取这些隔离行作为生效数据。SQL 访问、连接线程归属、事务、CAS、审计和提交结果未知由专用 Repository 处理，不向服务或 Web 泄漏 SQL 对象。

创建、源认证读取、逐条 typed 校验、加密与追加、回读、封存、查询和取消均须按规定读取最新的人类会话及同一条实例 grant，完整满足 `backup.full.restore / iam.import / secret.import`。受限改密会话、机器身份、任务 owner 和历史回执不能替代当前授权。目标密钥仅由可信组合根的 provider 提供；默认 unavailable，客户端与来源包不能注入 provider、路径或明文 key。读取当前密钥后只在受限内存中处理精确 32 字节 AES key，报告只含稳定引用与 opaque version，不以裸秘密 hash 作为版本。

可信 provider 的目标 instance/deployment/identityDomain、key reference/version 或密钥材料改变均使当前写入不能继续混用。AAD 绑定不可变 generation/source/target/key/plan 证据以及完整 chunk 坐标；状态、行版本、进度和最终摘要不参与 AAD，避免封存后改变解密上下文。每块用新随机 12 字节 nonce、16 字节 GCM tag，拒绝替换 generation、参与器、记录序号、块位置或完整记录摘要。

开始和终态的 generation/job/audit 在同一目标事务内提交；追加同时 CAS generation/job。审计失败或 CAS 冲突失败关闭。已知回滚和取消只处理本任务隔离对象，不删除活动资源；提交结果未知时保留密文，重新鉴权并按权威行版本查询，不能猜测回滚后清理。启动收口不恢复旧授权或自动继续写入。

## 档案格式与有界载荷

FullBackup 参与器 `project.recoveryGenerations` 从 source schema 32 引入，schemaVersion=1，包含 [generation-archive.schema.json](generation-archive.schema.json) 的两种严格 frame：

- `recordType=generation`：所有 generation 元数据、原认证 sourceManifest 的 canonical base64 和原 blocker；仅导出已持久化 rowVersion≥1 的 header。
- `recordType=chunk`：generationId、全局 recordOrdinal、participantId、完整 recordBytes/recordSha256、chunkIndex/chunkCount 及 nonce/ciphertext/tag 的 canonical base64。recordOrdinal、recordBytes、chunkIndex、chunkCount 均为 canonical 十进制字符串；chunkIndex/chunkCount 严格为 `"1"` 至 `"192"`，不接受 JSON 数字、前导零或符号。

它们只有来源证据，不产生当前 owner、密钥访问、活跃 job 或激活资格。源部署/身份域、原 ID 和原状态保留在来源命名空间；已有目标审计不被替换，隔离操作产生新的目标审计。普通工程导入/克隆不把档案变成活跃工作流。

原 record 最多 192 MiB，与现有 typed 捕获单记录预算一致，包含 PDF 原件 base64 后的工程输入记录；不是把 PDF 原始文件上限提高到 192 MiB。块 ciphertext 仍最多 1 MiB；chunkCount 必须为 ceil(recordBytes/1MiB)，1～192，末块精确为剩余字节。独立块 frame 避免把整个 ciphertext 再 base64 到一个大记录中。sourceManifest decoded 最多 8 MiB，encoded 最多 11184812 字符；base64 不是加密，档案仍置于经独立权限保护的认证外层容器。此次只扩展原有尺寸预算，字段、AAD、1 MiB 单块和旧档案保持兼容；旧版本读取器会拒绝超过其 16 MiB 限制的新档案，须升级后读取。

expected/writtenRecords 最高 100000000，payload bytes 最高 10 GiB，writtenChunks 最高 100000000，并不得超过 192×expectedRecords；storedCiphertextBytes 最高 20 GiB，等于 writtenPayloadBytes+28×writtenChunks。部署默认最多 64 generation、1000000 chunks，仍受载荷/密文预算约束；这些是配额，不是吞吐或容量验收。

expectedRecords/expectedPayloadBytes 必须与 sourceManifest.entries 的 sum(recordCount) / sum(uncompressedBytes)-sum(recordCount) 一致。partial record 的 bytes 可以进入 writtenPayloadBytes，但 writtenRecords 只计完整记录；进度不得超出预期。Sealed 要求全部记录和 payload 完整，encryptedChunksSha256 为按原 SQL 块顺序 canonical chunk archive+LF 的 SHA-256；空记录 generation 使用 SHA256(empty)。Writing 摘要为空；cancelled/interrupted 可保留原完整封存摘要，非空时计数必须完整。writing/sealed rejectionCode 为空，cancelled/interrupted 使用固定非空理由码。只读 metadata 查询须重新授权，不要求当前 key 可解密；查询成功不能证明 payload 可安装。

来源清单的 participantId 不得重复；每块的 participantId 必须已声明。逐参与器核对原记录数与 payload 字节数，开始一条记录时其完整长度及已完成记录数必须仍在该参与器边界内。部分 generation 不得超出任一参与器边界；保留完整封存摘要时，每个参与器的计数与字节数都须精确匹配，不能只依赖全局合计。

Source 30 保留原 31 个参与器，source 31 保留 32 个，source 32 增至 33 个并完整声明 generation header/chunk 及零条目；source 33～35 均为 35 个参与器，35 只扩大既有 SQL CHECK，没有新增实体或参与器。source 36 增加只保留历史证据的 `control.recovery`，共 36 个参与器；资源 guard 不作为可恢复占用载荷。当前生产目标为 schema 36，v35 以新迁移扩充原记录/块数约束，v32 原脚本及其摘要保留。历史报告/纯 fixture 的 target 31 兼容不表示旧库能写隔离数据，也不代表 Kingbase/DM 或九种跨库组合通过实库验收。source30～35 的旧包继续按原参与器范围读取；source36 的原清单与封存 AAD 保持版本绑定，未知 source37 及以上仍拒绝。新增持久实体同步三库迁移、包参与器和往返检查，不以路径迁移或状态枚举提升能力声明。

## 独立检查

`tests/contracts/test_recovery_isolation.py` 离线核对两个 schema、边界、状态/完成标记、canonical base64、计数关系和来源清单；实际报告检查只输出通过/拒绝，不打印 ID、key reference、载荷或来源清单。结构正确不证明当前授权、provider 可信、GCM tag 可用、SQL 提交已知或恢复完成；原生 crypto、Repository 和真实 MySQL 验证各自登记。
