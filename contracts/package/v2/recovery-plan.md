# 全实例恢复计划 v1

本切片落实需求 B-PKG-05/06/09/10、B7/B8 的恢复决策边界。它在已认证、已类型校验的全实例备份和当前目标共同快照之间生成有界报告，不写入恢复实体，不修改 activeRevision，不恢复会话、不连现场、不执行控制，也不提供 HTTP 或 UI 操作。格式见 [recovery-plan.schema.json](recovery-plan.schema.json)。

## 来源与目标证据

计划绑定 `jobId + jobRowVersion`、当前服务端派生的 actor/session/authzVersion 与实例 grant，以及源工件、包 ID、部署/身份域、迁移版本和密文/清单/验证/暂存/目录摘要。工件 ID 是受保护暂存服务的 opaque ID，不是路径或访问凭证。目标实例、部署和身份域来自固定可信部署绑定；目标 inventory、配置、身份及授权版本向量摘要来自同一只读一致性快照，不用多条独立连接凑出一个状态。

source schema 允许 30、31、32，分别保留 31、32、33 个完整备份参与器；source 32 增加 recovery generation 档案，即使为空也完整声明。当前生产目标为 schema 32；输出合同保留 target 31，仅兼容历史报告和纯 fixture，不表示旧库可写隔离或执行恢复。相同迁移版本不证明跨数据库兼容，不能由此宣称国产库或九种源目标组合已验收。

EntityKey 使用 `kind / projectId / revisionId / localId / containerId`，名称不是对象身份。kind 最多 48 字符，ID 部分最多 64 字符；上下文可为空，localId 必须非空。历史模块的聚合归档键使用 `kind=archive_dataset, localId=archive`，以 containerId 区分参与器；不能把任意路径、用户名或整个 payload 放入键。目录保存类型化元数据、原始载荷计数/摘要和有界去重引用，不按每条历史记录生成海量恢复决策。

## 首版决策

| 分类 | 保守处理 |
| --- | --- |
| `new_entity` | 配置仅拟隔离暂存、工程仅拟待启用；身份需独立审核，系统主体需停用并重新登记信任。计划不实际创建它们。 |
| `identical_entity` | 同类型、同稳定键且类型化内容摘要一致，只保留已有对象。版本和目标摘要仍固定，不能借此覆盖目标或续用旧授权。 |
| `content_conflict` | 同稳定键内容不同，阻止覆盖。没有自动替换或“源较新即优先”策略。 |
| `identity_kind_conflict` | 同主体 ID 落在人类/系统等不同种类，阻止混同；机器身份不能继承人类 grant。 |
| `login_name_conflict` | 规范化登录名占用对应其他 ID，阻止按名字合并或覆盖；规范化必须复用现有身份规则。 |
| `archive_only` | 源审计、历史命令/审批、旧发布任务和包任务等只按来源命名空间作归档；不生成原任务、授权、审批或执行资格。 |
| `runtime_quarantine` | 最新值和恢复边界隔离，不当作当前有效数据，不推动消费者确认或重放通知/控制。 |
| `derived_rebuild` | 派生运行工件拟重新生成并核验，不能把备份工件直接用于目标现场。 |

上述 action 是拟处理说明，不能单独调用执行。冲突分类必须阻止实际恢复；即使报告只剩拟新增或已有相同对象，也不能越过身份、依赖、引用与目标活动保护门槛。活动工程不被替换，activeRevision 不被导入提交改变；同内容的已有活动对象只可保留，旧实例输出是否停止另由当前可信环境证据核验。克隆、自动新 ID、任意映射合并和在线同 ID 替换不属于首版策略。

同 identityDomainId 字符串不证明来源可信或密码能登录。跨域身份映射、权限/角色变更及密码哈希恢复须独立身份计划审核；不能让角色或账号恢复撤销当前安全管理主体而不走受保护恢复流程，更不能自动引导默认管理员。名称为 admin 不提供任何特权。部署 InstanceGrant 属于目标环境，不能从来源包恢复为目标许可。

## 机密与信任证据

`dependencies` 由当前可信 provider 读取，包含独立的 sourceTrusted、维护窗口、身份审核、信任重登记证据及 SecretRef 状态。它没有客户端 JSON decoder。GCM tag 和内容摘要证明字节完整性；源部署/身份域名称、相同 keyReference 或 pepperRef 不证明来源被信任，也不证明两端秘密相同。

| SecretRef 状态 | 含义 |
| --- | --- |
| `unknown`、`missing`、`unsupported` | 尚无可用或兼容证据，阻止依赖通过。 |
| `reset_required` | 需逐账号等独立重置计划；本切片不重置口令。 |
| `rewrap_required` | 需目标密钥域重封装计划；本切片不读写秘密。 |
| `verified_compatible` | 可信 provider 记录了当前兼容证据，必须有非空 opaque versionId；它仍不是恢复或激活许可。 |

providerRevision 和 versionId 是最多 128 字符的稳定 ASCII 标识，不能使用裸秘密的 hash 或把秘密值当版本。报告最多 10000 项机密依赖，只包含稳定引用、状态和版本；不包含密码、盐/派生密钥、口令、包密钥、令牌、证书私钥或明文机密载荷。TLS 节点、上级系统和环境信任须重新审核，不能随账号或节点 ID 自动恢复准入。

## 失效与授权

`planSha256` 计算完整规范 JSON 报告，但排除自身字段；其余源/目标/依赖、actor、grant、时效、策略、决策和 blocker 都参与摘要。计划没有客户端导入或 approved 接口。JSON 结构合法、摘要相同、用户持有任务 ID、旧授权回执或计划文件，均不授予实例权限。

受控服务在计划生成、源读取、目标捕获、依赖读取及返回结果前重新授权，仍由同一条当前实例 grant 同时包含 `backup.full.restore / iam.import / secret.import`，且仅接受已认证、未受限的人类会话。取消、撤权、会话/授权版本变化、任务 owner 或 rowVersion/state 改变、源工件/目录变化、目标配置/身份/授权向量变化、部署绑定变化、当前机密或信任证据变化、policyVersion 变化或计划过期，都会使旧计划门禁失效；必须重新生成并独立核验。计划摘要不能固定住实时授权。

目标 full inventory 还包含持续追加的历史、运行和归档数据。仅这些数据追加不会撤销配置/IAM 门禁；检查结果另行报告 `inventoryUnchanged` 和 `currentInventorySha256`，不把旧 inventory 称为当前完整目标。`evidenceCurrent` 只表示已声明的配置/IAM/授权、任务、源与依赖证据仍一致，不表示运行数据已经隔离或具备写入屏障。`TARGET_STORAGE_ISOLATION_REQUIRED / MAINTENANCE_WRITE_BARRIER_UNVERIFIED` 等未解决条件仍保留，两个可执行标记恒为 false。这些检查值是内部领域结果，目前没有 JSON 输入或 HTTP 端点。

所有 decision 必须有原 sourceSha256。配置/IAM 决策匹配到目标行时保留 targetSha256，未匹配时为空。`runtime_quarantine / derived_rebuild / archive_only` 决策本轮只保留来源证据，不声明目标行匹配；即使目标已有相应数据，targetSha256 仍为空、hasTargetRowVersion 为 false、targetRowVersion 为 0，目标完整清单变化另按 inventory 报告。声明 hasTargetRowVersion 为 true 时必须有正 uint64 目标版本和非空摘要，否则版本精确为 0。所有 uint64 以无前导零的十进制字符串传输；错误理由为非空、至多 64 字符的固定大写代码，不承载任意异常文案。

报告最多 100000 decisions、128 个唯一 blocker，序列化最多 64 MiB。有效期必须晚于创建时间且最长 120 秒；`RECOVERY_SQL_COMMIT_UNIMPLEMENTED` 必须出现在 blockers 中。超限失败，不截断后宣称完整。JSON Schema 描述输出形状和分类/action 的保守配对；引用闭合、摘要正确性、对象键/依赖引用唯一、时间顺序、当前授权和外部证据来源由领域服务核验。首版字段 `executionEligible=false / activationEligible=false` 不可变；尚无恢复短事务、身份操作提交、源审计追加实现、独立激活或生产 HTTP 门禁。

独立测试为 `tests/contracts/test_recovery_plan.py`；默认检查字段、版本、配额、枚举、uint64 与安全否定边界。`--report` 可验证有界的实际服务器输出、规范摘要、时间顺序及重复键/引用，不输出 ID、机密引用或载荷。它不能证明 provider 权威性或赋予执行资格。
