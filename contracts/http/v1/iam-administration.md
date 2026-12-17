# 身份管理与审计 v1

2026-11-14 增量：`section=audit` 增加可选 `auditScope=project|instance`，默认 `project`。

| 范围 | 数据边界 | 读取与导出权限 |
| --- | --- | --- |
| `project` | 当前授权工程记录；兼容已有 `moduleId=identity` 的匿名认证记录 | `audit.read`；导出同时要求 `audit.export` |
| `instance` | 仅 `project_id IS NULL` 的实例记录，包括系统生命周期和新增前置安全拒绝 | `audit.instance.read`；导出同时要求 `audit.instance.export` |

`projectId` 仍必填，用于核验当前单工程实例中的明确角色绑定与工作区入口；实例权限必须显式授予，不由 `audit.read`、用户管理权或其他工程的绑定推导。读取和最终出站前均重新核验当前账号、会话、授权版本及相应动作，撤权使旧会话失效。`auditScope` 不允许用于其他 section 或写请求，未知值返回 400。新权限不自动回填既有角色；新实例默认管理员通过现有初始化流程取得当前权限字典。

能力列表新增 `listInstanceAudit`、`exportInstanceAudit`，分别表示可读取及可导出实例日志。仅有实例读取能力的账号也可进入共享审计页，默认打开“系统与安全”。查询、关联筛选和固定高水位的逐页导出沿用原接口。导出审计本身在 `details.auditScope` 留下当次范围。

`GET /api/v1/iam/administration` 与 `POST /api/v1/iam/administration` 使用当前 SCADA Cookie 会话。写请求还须精确 Origin、JSON Content-Type 与会话派生 `X-CSRF-Token`。每次请求按同一角色绑定校验动作及工程范围；菜单不构成授权。载荷 `schemaVersion` 为数字 `1`，版本号/审计序号用十进制字符串以保留 uint64 精度。服务端时间不接受客户端覆盖。

GET 必填 `schemaVersion=1`、`projectId`、`section=users|roles|bindings|systems|audit|permissions`，可选 `limit=1..100`（默认 50）及 `after`。用户目录包括已停用与尚未绑定角色的工程成员；不得枚举其他工程用户。角色、绑定、系统主体逐工程查询。审计支持 `order=asc|desc`（默认 `asc`，保持兼容），按持久序号全局正序或倒序分页；倒序的 `after` 为上页最后一条序号，后续查询严格小于该序号，同一次查询保持排序方向；首页返回 `throughAuditId`，后续页必须携带该上界以保持同一次查询的有限历史范围；自身查询审计与后续新增记录不进入原上界，可选 `fromUtc`、`untilUtc`（UTC ISO8601，半开区间）、`actorId`、`action`、`outcome`、`subjectId`，无默认最近一天限制。`export=true` 仅用于 audit，独立要求 `audit.export`，每页重新鉴权。

POST 必填 `schemaVersion:1`、`projectId`、`operation`，操作取 `createUser|updateUser|createRole|updateRole|createBinding|updateBinding|createSystem|updateSystem`。对应实体位于 `user|role|binding|system` 对象，更新必填顶层 `expectedRowVersion`，创建可省略 ID 由服务端生成。未声明的键拒绝。

- user: `userId`、`username`、`displayName`、`enabled`；创建另填顶层 `password`。新账号无需首次改密。用户名不能经普通更新改写。
- role: `roleId`、`name`、`permissions`（权限字典键数组）、`enabled`。
- binding: `bindingId`、`subjectType=human_user|system`、`subjectId`、`roleId`、`scopeType=project|station|area|equipment|point`、`scopeId`、`validFrom`、`validUntil`（UTC ISO8601 或空串）、`enabled`。工程从顶层确定。
- system: `systemId`、`displayName`、`nodeId`、`channelId`、`peerIdentity`、`trustMode=unverified|certificate_fingerprint`、`enabled`。创建强制停用，随后可经独立编辑启用身份登记；主体不具备人机登录和工作区资格，登记不代表验证对端或允许控制。

读权限：用户 `iam.user.read`；角色/范围/字典 `iam.role.read`；系统 `iam.system.read`；审计 `audit.read`（导出另需 audit.export）。写权限按类型使用 `iam.user.manage|iam.role.manage|iam.system.manage`。管理写入另要求所选工程范围内的 `workspace.engineering.enter`；目录与审计读取允许同工程工程配置或调试维护入口权限。入口与动作分别逐绑定校验各自的工程范围，不采用动作/范围并集；零工作区账号不能直接调用接口。授予每项权限必须由管理者的一条有效绑定同时具有角色管理权、明确的可授予动作及目标范围，不允许动作/范围并集扩权。授权有效期也不得扩张。CAS 冲突不覆盖。拒绝停用自身、锁死最后可管理身份的账号、或凭单工程权限修改跨工程身份/角色。

成功响应为 `{schemaVersion:1,projectId,users:[],roles:[],bindings:[],systems:[],audit:[],permissions:[],nextAfter:"",throughAuditId:""}`；写响应在相应数组返回持久化对象。用户无密码摘要/凭据。实体含 `rowVersion`、创建/更新时间；用户/系统含 `authzVersion`。审计含 `auditId,projectId,actorId,action,subjectType,subjectId,outcome,occurredAt,details`，不含密码、令牌、凭据摘要或内部路径。查询失败不能保留上一工程结果冒充成功。

公开错误：400 IAM_REQUEST_INVALID；401 AUTH_SESSION_INVALID；403 IAM_ACCESS_DENIED；404 IAM_NOT_FOUND；409 IAM_CONFLICT；503 沿用公共服务不可用/忙错误。机密诊断不返回浏览器。安全相关身份/角色/绑定修改在同一事务递增受影响主体授权版本、撤销人机会话并写审计；纯资料编辑仅更新行版本和审计；审计失败回滚修改。工作区入口仍按 0/1/多工作区规则分流。

登录和会话不因首次改密标记受限；`auth-session.user.passwordChangeRequired` 固定为 false。自助改密仍核验当前口令与当前权限，完成后撤销全部旧会话。

## 2026-10-13 运维闭环增量（v1 兼容新增）

GET 新增 `section=sessions|access`，必填稳定 `userId`；users 可用 `search`（用户名/名称，最多128字符）及 `userStatus=all|enabled|disabled|unassigned`。sessions 返回无令牌/摘要的会话时限及 CAS 行版本；access 逐条返回本工程绑定的动作、范围、期限及 effective/disabled/not_yet_valid/expired/password_change_required 状态，禁止把多条动作及范围合并为可执行授权。绑定页可按 userId 查本工程绑定。

POST 新增 `resetPassword|revokeSession|addProjectMember|removeProjectMember`，必填顶层 `targetUserId`、`expectedRowVersion`；resetPassword 另填 password，revokeSession 另填 sessionId。其余实体/password/session 键按操作互斥，更新不接受客户端授权上下文。重置使用目标账号版本，不要求首次改密并撤销全部旧会话；会员动作使用账号版本，加入不授予角色，移出仅停用本工程绑定并移除成员资格，账号仍启用。撤销会话使用会话版本，不接受当前会话（退出走既有 logout）。

新增独立权限 `iam.user.reset_password`、`iam.member.manage`、`iam.session.read`、`iam.session.revoke`、`iam.role.read`、`iam.system.read`。角色/绑定/字典和系统查询分别使用只读权限，并允许同工程工程配置或诊断入口。access 同时要求用户与角色只读。账号重置及全局会话查询/撤销必须对目标账号每个归属工程重新核验相应权限与入口，不以单工程权限影响其他工程。

role 兼容新增 `delegablePermissions` 数组（省略即空）；这是可授予权限上限，不是执行权限。授予角色的执行/可授予集合都要求管理者同一有效绑定具备 iam.role.manage 与明确可授予动作，并同时覆盖目标范围及期限。旧可管理角色按原执行权限迁移委派上限；初始化管理员显式登记上限，不能由 admin 名称自动绕过。角色名称或用户显示名的纯资料变更只递增 rowVersion 并审计，启停/凭据/授权变更才递增 authzVersion 并撤销会话。

响应兼容新增 `sessions[]`、`effectiveAccess[]`、`availableActions[]`，字典另提供 `permissionDescriptors[]` 与安全 `roleTemplates[]`。availableActions 仅表示当前工程动作资格，目标跨工程影响、有效期和 CAS 仍在具体请求重新核验；菜单/模板不能授予权限。

工程成员加入前可使用 `section=memberCandidate&username=…` 精确规范化用户名查候选账号，须同工程入口及 iam.member.manage；不支持通配、模糊匹配、分页或全局名单。响应只返回无凭据 users[] 和账号 CAS 版本。候选查询与加入分别鉴权，不因查询成功授予任何角色。

`section=capabilities` 仅用于能力发现：当前有效会话另须所选工程工程配置或诊断入口，返回 availableActions，不返回任何用户/角色/系统/审计目录。空动作列表表示该工程无管理能力；主体不能借此取得其他工程资格。

审计响应兼容新增 moduleId、stableId、context（requestId/sessionId/sourceId/reasonCode/taskId/commandId/configRevision/authzVersion）、payloadSha256。时标和上下文由服务端生成；sessionId是稳定会话UUID，绝非会话令牌。新增业务subjectType为membership/equipment/alarm/publication_task/package_job/point/node/channel/audit；package_job关联任务、操作、状态和报告摘要，不记录密钥或文件路径。新记录摘要用于归档完整性校验，旧记录空摘要明确标为未验证，不能声称数据库管理员不可篡改。默认新口令策略至少15个Unicode字符，部署可提高最低长度，允许长口令与空格，不强制字符种类组合。

审计可按 moduleId/requestId/taskId/commandId/reasonCode/sourceId/configRevision 精确关联筛选；relatedUserId 匹配操作者、human_user直接对象及已持久记录的subjectId/targetUserId关联，保持相同高水位。不能用今天的角色绑定反推出过去每次角色修改的受影响用户；页面须明确关联范围。

## 4.6 可信范围兼容增量

binding 可选 `scopeMatchPolicy=exact_v1|descendant_read_v1`，省略按 `exact_v1`。返回的绑定及有效权限预览带出实际策略；未知值或非字符串拒绝。`descendant_read_v1` 仅接受 station/area/equipment，须在同一管理事务内复核当前已提交安全图对象、同条委派绑定及工程安全版本；待安装期间不接受新增或启用继承，撤权仍可提交。它只扩大明确登记的运行读取，不授予配置、控制、导出或执行诊断资格；详见[设备安全契约](../../equipment/v2/README.md)。

完整工程/备份中的 `identity.authorization` 参与器采用 [schema 3](../../package/v3/identity-authorization.schema.json)，绑定必须声明策略，旧消费者须拒绝必需版本 3。新消费者继续读取 schema 1/2，缺省为精确范围；sourceSchemaVersion<=36 的捕获仍声明并编码版本 2，sourceSchemaVersion>=37 声明并编码版本 3。普通跨身份域导入与克隆清除继承执行资格并停用绑定；恢复归档不构成目标授权。

### 日志分类与等级

`section=audit` 可附加 `category=operation|event|security|performance|network|system` 和 `level=info|warning|error`，空值、未知值和其他 section 使用这些字段均拒绝。其余时间、关联标识、范围、分页、导出和撤权规则不变。服务端在原范围内执行过滤；不能在前端全量扫描再过滤。

返回审计条目可增加 `categories`（去重分类列表）和 `level`。当前服务端总是提供，旧消费者可忽略；旧记录的规范字节/摘要不含这些派生字段。规则见[单一分类目录](../../audit/v1/classification.json)，按完整动作代码/前缀多类匹配，未知动作在 system 中可见。分类与等级是查看和筛选信息，不代替 outcome 或设备实际生效状态；任务池拒绝属于 warning，但 outcome 仍为 failed。

CSV 对应增加中文分类和等级列，遵循当前筛选、同一分页水位和逐次权限复核。页面最多累计读取 1000 条，截断明确提示；这不是全部在线记录或完整实例备份。

## 归档回执原文读取

2026-11-15 成功响应兼容新增可选布尔 `auditArchiveReadEnabled`，表示部署显式配置了归档读取，不表示任何用户获权或归档当前健康。共享日志页仅在其为 true 且当前有相应读取动作时提供回执原文入口；旧服务省略时隐藏。

`GET /api/v1/iam/audit-archive` 是既有权限字典 `audit.read` / `audit.instance.read` 的冷数据读取路径，仅定位当前数据库的准确归档回执，无新角色授权、导出权或公开路径输入。工程与实例边界独立，读取后再次授权；最终核验与 `audit.archive.read` 访问审计同事务，失败不回原文。准备/完成为内部类型化操作，不增加到 administration 的公开 section/operation。完整参数、响应及边界见[回执授权回查](../../audit/v1/archived-receipt-read.md)与[响应 schema](../../audit/v1/archived-receipt-read-response.schema.json)。

协议事件的 sourceId 为同一源端启动、通道及运行代次的关联 UUID；configRevision 为原发生修订。两者均在 SQL LIMIT 前精确筛选，沿当前工程/实例读取或导出授权，不授予新权限。历史协议事件不更新当前运行状态，状态恢复不自动关闭根因问题。

在线审计列表和 CSV 可用查询条件 `level=abnormal`（只看异常），由服务端在分页前匹配警示、错误及明确记录的节点断开。它不是输出等级，不写入查询审计详情的单一等级字段；查询操作仍留审计。不改变分类目录或离线归档查询。
