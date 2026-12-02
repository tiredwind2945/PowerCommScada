# 设备主归属与可信范围 v2

本契约对应 ADR-0007。仅 SCADA 装配；Forward 不装配本契约、业务目标或数据库。设备 v1 全目录接口继续保持工程范围读写，v2 的过滤运行投影不得回写为完整草稿。

## 身份与授权

所有接口使用当前 Cookie 会话，写入另校验精确 Origin、JSON Content-Type 和 X-CSRF-Token。schemaVersion 为数字 2，版本和 uint64 为十进制字符串。未知字段拒绝。scopeGraphVersion、可信祖先、确认者、授权版本和服务器时间不可由浏览器指定为权威。

角色绑定兼容新增 scopeMatchPolicy=exact_v1|descendant_read_v1，省略和旧包均为 exact_v1。descendant_read_v1 仅可用于 station/area/equipment 范围的明确运行读取；不以 .read 后缀通配。设备运行目录、实时点、历史/SOE、告警查看及单点只读诊断逐入口启用；配置、控制、告警确认/搁置、导出、图元/CAD、原件及执行诊断保留原精确/工程授权。新增继承策略须经现有 IAM 委派检查并递增主体 authzVersion。

PointAssignment 是唯一持久点主归属：ownerType=unassigned|station|area|equipment。unassigned 的 ownerId 为空；其余必须引用同工程同修订对象。槽引用、解绑、CAD 位置均不修改主归属。旧点明确未归属；无法解析的当前安全归属不得当作未归属放行。

## HTTP

| 方法 | 路径（均以前缀 /api/v2/equipment） | 行为 |
| --- | --- | --- |
| GET | /catalog | projectId、kind=stations/areas/equipment；可选 parentId/q/cursor/limit（默认50，equipment 最大200，其他最大100）。先授权再分页，只返回获准对象及必要最小路径。 |
| GET | /detail | projectId、equipmentId；返回设备配置运行投影。无 point.read 资格的槽不含实际点身份、名称、来源或无权数量。 |
| GET | /point-assignments | projectId、revisionId；工程范围配置入口，可按 pointId 定位，分页 cursor/limit 同上。 |
| PUT | /point-assignments | 双 CAS、operationId、1～100条 changes，只保存草稿。 |
| GET | /scope-change-plans | projectId、planId；工程配置读取者或 IAM 审核者查询；仅 IAM 权限的响应不包含完整候选图。 |
| POST | /scope-change-plans | projectId、revisionId、expectedRevisionRowVersion、operationId；对当前安全头与最终草稿生成有界持久影响计划。 |
| POST | /scope-change-confirmations | projectId、planId、expectedPlanRowVersion、contentSha256、operationId；以当前 IAM 可授予资格确认计划，不接受 approved=true。 |
| GET | /scope-installation | projectId；返回中心已装载快照的安全头版本、待安装引用、进程安装状态及 runtimeReady；不是另一次 SQL 当前头查询，不以发布任务 Completed 代替中心就绪。 |
| POST | /scope-installation | projectId、publicationId；仅当原任务 Completed、activeRevision 与安全头一致且无待安装任务时，重新装载中心缓存。不发送 Prepare/Activate；受理或响应未知后查询安装状态。 |
| GET | /operations | projectId、operationId；按当前权限查询原操作回执，不恢复执行资格。 |

无筛选 equipment 目录的各页携带同一 projectionVersion。客户端持有完整投影后，可用 projectId、kind=equipment、ifProjectionVersion 单独复核。200 响应包含 schemaVersion、projectId、unchanged、projectionValidUntil；仅 unchanged=true 时可继续使用原目录。版本绑定当前会话、主体、有效角色范围、工程修订及安全图/IAM 版本。projectionValidUntil 为下次有效期边界的 UTC 时间，无边界时为空字符串。到期、复核失败或版本变化后撤下旧投影。其他筛选/详情与复核不能组合。

主归属修改要求同一工程范围绑定覆盖 workspace.engineering.enter、project.edit、project.structure.edit、point.edit、equipment.edit。草稿配置读取保持原工程范围要求。范围扩张确认要求同条工程绑定的 workspace.engineering.enter、iam.role.manage、明确的 delegablePermissions、目标范围和期限；角色权限、绑定及对象存在性在共享安全头锁内重核。无扩张计划仍经过发布校验，但不凭空要求额外 IAM 扩权确认。

请求/响应 schema 见 equipment-scope.schema.json，完整路由见 openapi.json。响应至少携带 schemaVersion、projectId、相关 revisionId、scopeGraphVersion 与自身用途的必要字段；运行投影与配置请求是不同类型。游标为服务端不透明版本化值，绑定主体、用途、查询、authzVersion、scopeGraphVersion；变化返回 409 并要求重新加载。

## 事务、发布与未知结果

主归属按 projectId+revisionId+pointId 唯一。expectedRevisionRowVersion 和各 changes[].expectedRowVersion 同时核对，operationId 在工程内唯一，相同 ID/摘要返回已有回执，不同摘要冲突。保存、版本和审计同事务；结果未知按原 ID 查询，禁止换 ID 自动重试。新草稿一致继承归属，任何变更使工件和计划过期。

计划固定草稿/目录/主归属/安全图/工程 IAM 版本、完整差异摘要和目标集合，服务端有效期固定300秒。最终确认及安装按当前时间重新计算有效绑定；新增绑定、角色变化、撤权、有效期或内容变化使不匹配计划失效。预算沿既有设备目录：深度8，目录2MiB/2000节点，单计划100个直接变更/10000关系；保留修订扫描64个/8MiB，任务池2线程、16个在途、20秒；超限拒绝，不把截断当作完整。

Preparing/Prepared 仍用旧图。Activate 前关闭工程敏感出站和动作，持久关联待安装任务；预留未知不得发送。Applied 后，在共同SQL事务推进 activeRevision、安全图头、任务和审计；重新读取并校验目录、归属图、绑定和历史策略后替换进程快照，才开放出站。提交未知、实际版本未知、确认失效或加载失败保持关闭，沿原发布任务核查，不自动重发。确认过期但节点已应用时可按同一任务重新确认并完成中心安装，不假报整体回滚。

安全头包含当前修订、单调 scopeGraphVersion、内容摘要、工程 IAM 安全版本和 pendingPublicationId。回退以旧内容形成新发布，安全版本不回退。退役点保留当前安全墓碑，旧事件按原修订解释但按当前范围授权。安全图切换和 IAM 撤权使旧 HTTP 结果、游标、订阅及应用待发队列失效；最终授权和交给传输队列处于同一门闩。中止尚未发送连接，不承诺撤回已发网络字节。

## 持久化、包与兼容

新增主归属配置参与 FullProject/FullBackup 与克隆引用重写；安全目录/墓碑、计划、确认、回执参与 FullBackup。普通导入/克隆只导入配置意图，不安装源图、不保留确认或执行资格，来源 IAM 继承策略必须重新审核。旧记录、旧绑定及缺少设备内容的旧包显式兼容为未归属/exact_v1；新必需参与器或未知策略不允许静默丢弃。脱敏模板仍沿既有显式拒绝边界。

公开错误至少区分 400 参数/类型无效，401 会话无效，403 无权，404 不存在/不可见，409 CAS/游标/计划过期，503 预算、存储、安装闭锁或提交未知；不输出 SQL、秘密或内部路径。缺失环境及跳过不记为通过。


当前实例额外持有数据库独占租约。认证线程每250ms核验，原子出站证明至多有效1500ms；失锁或超期后永久失效并关闭中心，需显式重启。后台线程阻塞不延长证明，正常停机与失锁退出分别记录。新持锁者先等待完整1500ms，再次验证仍持锁后才建立出站证明；证明截止按探测开始时刻计算，延迟的成功回复不能给旧证明续命。该门闩不授予多实例或高可用资格。


## 大容量主归属字典（2026-11-03）

安全图在原 schema 字符串 "2" 紧凑行仍超过 8 MiB 时使用 "3"：额外增加 `owners` 数组，每项为 `[ownerType, ownerId]`；`points` 每项为 `[pointId, ownerIndex, tombstone]`，ownerIndex 为从零开始的 JSON 整数。字典按排序后的点首次出现顺序编码，禁止重复、未引用项、越界/非整数索引，最多2001项。解码还原全部逐点主归属后执行原图验证，读取权限与墓碑语义不变。总编码预算仍为8MiB；旧1/2格式保持可读且未超限时编码不变。工程安装、当前安全图及完整备份共用该解码器；旧二进制不能读取新3格式，含该格式的备份必须使用支持版本校验。
