# 隔离代与目标密钥域分片

本切片把已完整 GCM 认证和逐记录 typed 校验的原始完整载荷保存到目标独立隔离代。记录不进入运行工程、全局 IAM、消费者、原发布/控制任务或设备链路。状态 Isolating/Isolated 仅描述隔离存储；不代表正式 PendingActivation 登记或激活许可，原恢复计划的 blockers 保留。

原始记录最多 192 MiB，与 typed 捕获单记录预算一致，按最多 192 个 1 MiB 的无压缩 packet 切分；recordOrdinal、chunkIndex 从 1 开始。AES-256-GCM 每 packet 使用随机 12 字节 nonce 和 16 字节 tag。目标密钥只由可信部署 provider 给出，至少必须匹配目标 instance/deployment/identityDomain、SecretRef 和版本，不从来源包恢复、不中转到普通配置、不存 SQL 或明文文件。默认 provider 不可用即失败。

AAD 使用版本化规范 JSON：完整不可变代绑定（代/job/owner、来源包与部署/身份域/schema/全部来源摘要、固定目标绑定及配置/IAM/授权向量摘要、目标 keyRef/keyVersion、planSha、sourceManifest摘要、expectedRecords/expectedPayloadBytes、创建时标）和 packet 坐标（代、recordOrdinal、participantId、recordBytes、recordSha256、chunkIndex/count、packet plaintext bytes）。代状态、行版本、进度和最终密文摘要不参与 AAD。验证 tag 成功后才返回 packet 明文；完整记录组装仍受 192 MiB 上限，并必须再次核验原始 record SHA 与 typed codec，不能把 BackupRestore 变换后的 DTO 代替原载荷。

全备份新增单个 `project.recoveryGenerations` schema1 / FullBackup-only 参与器，自 source schema32 必需（总33项）；source30/31保持原31/32项。两种帧为 `{schemaVersion:1,recordType:'generation',generation:{...}}` 与 `{schemaVersion:1,recordType:'chunk',chunk:{...}}`，所有 DTO 字段严格定名；uint64 均规范十进制字符串，二进制为规范 base64，摘要为64位小写hex，拒未知字段/版本/非规范数字/长度/不一致计数。Generation 解码仅返回 Archive.original，不产生当前拥有权或执行资格。sourceManifest有界，保留完整认证清单元数据但不含凭据。

旧隔离代/分片在新备份中只是历史 opaque 加密记录；不递归解密、不投影为当前 IAM 或任务。其存储 keyRef 必须声明为 externalSecretRefs，未知密钥/版本与内部 typed 重验仍是显式未解决依赖。source32兼容不是数据库互操作、容量或恢复执行验收。
