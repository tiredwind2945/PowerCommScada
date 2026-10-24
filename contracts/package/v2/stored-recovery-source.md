# 封存恢复源重开与重新规划 v1

本契约补充[恢复隔离](recovery-isolation.md)与[恢复计划](recovery-plan.md)。封存后的 SQL `recovery_generations / recovery_chunks` 是独立、受控的恢复来源：原上传工件被清理、暂存服务重启或来源包密钥不再可用时，可在当前目标授权和目标密钥仍有效的前提下，重新认证这份封存载荷并生成当前计划。

本切片是内部 C++ 服务及 Repository 读取约束，没有 HTTP、客户端 decoder、恢复任务界面或新的用户动作。成功只返回认证后的来源清单、类型化目录和当前不可执行计划；不安装业务表，不登记待启用工程，不改变 `activeRevision`、IAM、会话、消费者水位、Forward 配置、规则或输出。`executionEligible / activationEligible` 仍为 false；`RECOVERY_SQL_COMMIT_UNIMPLEMENTED` 及未解决的历史、身份、信任、机密、隔离切换和写入屏障条件继续保留。

内部入口为 `PackageRecoveryStoredSourceService`：`analyse` 返回 `{generation, job, manifest, catalog}`；`createPlan` 返回 `PackageRecoveryStoredPlan{generationId, generationRowVersion, encryptedChunksSha256, plan}`；`checkBeforeCommit` 对这份受封存证据约束的计划重新认证、盘点并复核。它没有可写的明文 payload visitor，不依赖 `PackageImportStaging` 或来源包 key。

纯构造器 `buildIsolatedPackageRecoveryPlan` 只接受当前 Isolated 任务；原 `buildPackageRecoveryPlan` 继续只接受 Staged 任务。两个入口均不改变生命周期或获得执行资格，不能通过在调用者中伪造 Staged 副本绕过当前任务状态。

## 可信输入与所有权

调用者只指定持久任务 ID，并提供当前由服务端认证的人类主体、会话和授权版本。任务 ID、generation ID、owner、旧隔离回执、原恢复计划及其摘要都不是访问凭证。服务固定当前 `instanceId / deploymentId / identityDomainId`；请求、来源包、旧目标快照和客户端声明不能改写该部署绑定。

服务只接受同一 owner 的当前 `PackageJob=Isolated` 与 `Generation=Sealed` 配对；两者的任务 ID、主体、来源证据、当前行版本和不可变 header 须一致。Writing、Interrupted、Cancelled，以及缺少对应任务或行版本变化的代次，均不能作为可重开来源。旧 `Staged` 计划不复活，重开不把任务改回 Staged，也不重复追加或封存块。

读取开始、逐块读取/认证、目录完成、目标盘点、依赖读取和输出前，复用最新的人类会话与同一条实例 grant，必须同时满足 `backup.full.restore / iam.import / secret.import`。会话撤销、授权代次变化、grant 撤销或替换、owner 不符、取消或截止均失败关闭。机器身份、改密受限会话和来源档案中的账号/角色不授予本次权限。

## 目标密钥与完整认证

目标密钥由可信组合根的 provider 提供，默认不可用。读取到的目标绑定、key reference、opaque version 和精确 32 字节密钥须匹配当前封存代次；相同引用或版本文字不证明密钥材料相同。执行期间重新读取 provider，目标绑定、引用、版本或密钥材料任何变化都终止本次读取，不混用新旧密钥，不回退来源包密钥。密钥及解密后的记录只在受限内存中使用并清理，不落明文临时文件，不进入报告或日志。

Repository 在拥有连接的线程内提供有界、只读、一致的 SQL 块视图，并绑定已读取的 Sealed 代次行版本。服务重组时逐项检查：

- generation/header 与当前目标、任务、owner、来源清单及目标 key 绑定；逐块 GCM AAD 和 tag；
- 全局 recordOrdinal 从 1 连续、每条记录的 chunkIndex/chunkCount 连续且一致、参与器与记录长度/摘要一致；
- 实际块数、完整记录数、payload 字节数、密文字节数及 canonical chunk archive+LF 封存摘要；
- 原清单中每个参与器的精确记录数、payload+LF 字节数与原内容摘要，不能只核对全局总数；
- 全部原始 typed payload 校验、来源版本的参与器闭包和既有目录引用/流水位约束。

记录、块、来源清单、目录、时间及配额继续受既有有界限制；超限拒绝，不截断后报告完整。记录解码使用经过校验的原始载荷事实，不能用恢复 codec 已清理或重置后的值充当源状态。嵌套的旧 recovery generation 档案仍是来源档案，不递归导入或恢复执行资格。

内部逐块处理不产生调用者可见的部分成功。只有完整密文认证、全记录重组、参与器计数/摘要、typed 目录与来源清单核验均完成，且最终当前授权、密钥和任务/代次状态版本仍匹配后，才输出来源目录。损坏、错序、缺块、摘要不符、未知版本或撤权时清空输出；既有封存密文与权威状态保留，不猜测修复或自动删除。

## 重新规划与时效

重开成功后从当前目标 Repository 的同一只读一致性快照重新盘点配置、IAM、授权向量及完整 inventory，并读取当前可信依赖 provider。沿既有恢复策略重新计算稳定键、自然键、主体类型及内容冲突；旧计划的目标摘要、依赖证据、grant 和时效不能直接复用。

新结果绑定当前 Isolated/Sealed 的持久证据与行版本，以及本次主体、grant、目标盘点、机密/信任版本和时限。原始 artifact ID 若被保留，仅作来源证据，不作为仍存在的上传引用；重开和重新规划均不得访问原上传文件或索取来源密钥。原上传缺失本身不使有效 Sealed SQL 载荷失效，当前目标 key 不可用则明确拒绝。

重新规划不清除尚未实施的恢复门槛，不将 `Isolated` 描述为 `PendingActivation`，也不把完整认证视为来源信任、密码可登录、历史已安装、当前值有效或 SQL 可提交的证明。当前输出仍是元数据报告，不能交给纯状态工作流或普通发布接口取得恢复、控制或激活资格。

## 重启与验证边界

服务重建后须从 Repository 重新读取任务、代次、块与当前 key/provider，不依赖旧服务对象、内存目录或原上传工件。启动收口对 Writing/Isolating 的既有中断规则继续生效；只有当前完整的 Isolated/Sealed 配对可重开，重启不恢复旧授权，不自动运行重开、规划、提交或激活。

验证应分别覆盖内存领域边界、生产 Repository 的真实 SQL 读回、完整认证和当前授权：正常封存、上传已清理后重开、重建服务对象、owner/部署错误、逐块/最终撤权、相同版本下 key 材料变化、缺块/错序/tag/摘要损坏、当前行版本或状态改变，以及目标配置/IAM/依赖变化后重新规划。测试通过范围、MySQL 实库结果和其他数据库/平台限制另行登记；本契约本身不构成恢复完成或跨库验收证明。
