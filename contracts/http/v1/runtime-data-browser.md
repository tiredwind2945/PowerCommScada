# 运行数据浏览 v1

本契约为 SCADA 的通道树、实时点表和独立历史目录提供只读入口。配置来自 SCADA 已发布版本，不读取草稿或 Forward 本地管理 API。保留现有单点实时、历史和趋势接口。

## 目录

三个 GET 入口为 `/api/v1/runtime/catalog/projects`、`/api/v1/runtime/catalog/channels`、`/api/v1/runtime/catalog/points`。均要求当前 Cookie 会话，响应 `schemaVersion=1`，HTTP 响应不缓存；未知、重复或超限参数拒绝。服务端可按精确配置内容的 SHA-256 复用纯元数据投影：历史开关至多 32 项固定大小记录，运行模型目录至多 16 项且合计计费 32 MiB，超预算模型不入缓存。每次仍读取当前配置内容摘要、核对运行模型摘要，并重新核验会话、授权范围、安全图与生效基线；不缓存授权结果、当前状态或历史样本摘要。单次请求内扫描同一修订的多个点表页时，可复用首次设置摘要；响应前按各修订复核摘要、长度及设置是否存在，发生变化则拒绝该响应。配置内容改变即重新解析，无效内容不进入缓存。

共同参数：`purpose=realtime|history`（必填）、`q`（可选，名称或稳定 ID 搜索，最多 128 字符）、`limit`（1～100，缺省 32）。工程页使用 `afterProjectId` 游标；通道页使用 `afterChannelKey`；点页使用 `afterPointId`。通道和点页必填 `projectId`，可携带 `expectedActiveRevisionId`；点页可携带 `channelKey` 筛选，或 `exactPointId` 精确定位已知稳定点引用（不与 q/游标/通道筛选混用）。点页可选 `pointKind=signal|measurement|other`：按目录元数据分别匹配单点及双点、模拟量、其余类型；缺省为全部。筛选作用于授权范围，且在分页之前执行；更改筛选条件应从首页重新查询。游标基于稳定键，名称不作为身份。

实时点页的 `order=source` 响应附带 `indexFingerprint`（64 位十六进制摘要），用于确认会话、当前有效授权、可信范围图、生效修订及查询筛选是否与已有分页索引一致。实时采集值变化不会改变该摘要。可选 `indexOnly=1` 仅允许实时来源顺序、必须提供非空 `expectedActiveRevisionId`，单批 `limit` 为 1～400，点元素仅返回 `pointId`。按稳定点位 ID 顺序读取完整实时点目录时，提供非空 `expectedActiveRevisionId` 且未按 `exactPointId` 查询也可使用最多 400 条，保留 2 MiB 响应上限及逐点授权。其他完整点页最多 100 条。每点仍按同一权限规则筛选并在响应前复核。客户端仅在当前正常点页的摘要与完整索引摘要一致后复用缓存；账号、会话、授权有效期或范围图、版本、通道、目标、名称或类型筛选发生变化时必须失效。扫描期间任一批摘要不一致应丢弃索引。

来源顺序的仓储内部页至多读取 500 个候选点；旧单模型工件也按这组点 ID 读取逻辑点并投影来源，不再为每个页面重复装配全点表。旧工件摘要与实际来源、停用状态和计算点的完整授权依赖仍按原规则核验；历史目录保持覆盖旧修订的完整语义。

实时点页的 `order=source` 可使用 `destinationId` 筛选同一已发布转发目标的关联点；不得与 `channelKey` 或 `exactPointId` 混用。筛选覆盖逐点映射和 IEC 104 区间映射，包含停用配置，按逻辑点去重后再按来源顺序分页。接口要求同一个工程级角色绑定同时具备 `forwarding.read`、`point.read` 和运行或工程入口权限，并在响应前复验；每个返回点仍单独执行运行目录授权。游标翻页须提供 `expectedActiveRevisionId`。映射只表示配置关系，不能证明点值已发送或远端收到。

设备运行新增仅用于工程目录的 `purpose=equipment`，按当前安全图的实际已发布设备逐一筛选；同条绑定须同时允许 `equipment.read` 和 `workspace.ops.enter`，无需拥有任何点。通道/点目录拒绝该 purpose，设备配置仍走工程级 v1。设备范围与点主归属读取见设备 v2 契约。

设备工程目录在当前安全图尚未开放或与生效版本不同步时返回 503 `RUNTIME_CATALOG_UNAVAILABLE`，不返回工程数据。客户端可限次重读同一目录。权限拒绝仍返回 403，不能用本地记录填充目录。

工程响应：`{schemaVersion:1,purpose,projects:[{projectId,name,status,activeRevisionId}],nextAfterProjectId}`。只列至少有一个当前授权的目的点位的工程；实时按 `point.read`，历史按 `history.read`，不额外要求编辑权限或工程范围 `project.read`。无可见点的工程不泄漏名称或计数。

通道响应：`{schemaVersion:1,projectId,purpose,activeRevisionId,channels:[{channelKey,nodeId,channelId,name,archived}],nextAfterChannelKey}`。`channelKey` 是 nodeId/channelId 的 JSON 数组经 UTF-8 base64url 无填充编码；名称缺失时使用 channelId，不虚构设备名称。仅含当前目的授权点位所属通道，不返回连接参数、凭据或原始运行模型。

点响应：`{schemaVersion:1,projectId,purpose,activeRevisionId,points:[{pointId,name,unit,valueKind,metadataRevisionId,metadataUnavailable,sourceStatus,sources,canReadRealtime,canReadHistory,historySources}],nextAfterPointId}`。`sourceStatus=active|disabled|unbound|ambiguous|archived`；`sources` 为 `{nodeId,channelId,bindingId,enabled}` 数组，当前可采集来源必须经已发布配置核对，多个启用来源不任意选择；`historySources` 为已存在记录来源 `realtime|events` 的数组。无元数据的历史点保留稳定 ID，明确 `metadataUnavailable=true`。

历史目录覆盖现存样本及保留已发布修订中的旧点，去重身份是 projectId+pointId。当前无策略、停用、节点变更或从当前点表移除不抹掉旧历史。查询与返回前按同一条角色绑定同时满足动作和点范围重新校验；目录、搜索、分页和来源摘要均不得泄漏未授权点。基线变化返回 409 `RUNTIME_CATALOG_CHANGED`，客户端清空旧目录重新读取。数据库查询和模型解析在有界工作线程内，超出已声明资源预算显式失败，不把截断当完整目录。

## 点集实时

GET `/api/v1/realtime/points/set` 和 WebSocket `/api/v1/realtime/points/set/subscribe` 使用相同查询：`projectId` 和 `points` 两项。`points` 是经 URL 编码的 JSON 数组，每项仅含 `nodeId`、`pointId`，1～32 个不同引用，ID 遵循既有 64 字符规则；JSON 中字段和 ID 必须是无反斜杠转义的规范 ASCII，拒绝重复键和转义别名；原始查询最多 16384 字符，不接受请求体。单页跨节点仍只使用一个连接。

HTTP 响应：`{schemaVersion:1,projectId,points:[{nodeId,pointId,availability,state}]}`，availability 为 `current|stale|unavailable`；state 为既有单点最新值完整响应或 null。无实时值仅对应项 unavailable，不补造数值。全部请求点逐点通过当前 `point.read` 后才读取内存快照；单次认证结果年龄至多两秒，认证等待至多五秒，超时不采用迟到结果。响应最多 512 KiB，超限显式 `REALTIME_RESPONSE_LIMIT`，客户端可缩小页大小。

WebSocket 服务端消息：`{schemaVersion:1,messageType:"PointStates",states:<HTTP响应>}` 或 `{schemaVersion:1,messageType:"ResyncRequired",reason}`。精确 Origin 白名单及 Cookie 校验后升级，接受时再核验；每次推送和每 10 秒复核当前授权。任一请求点撤权关闭整组连接，客户端清空旧值并重新加载授权目录。未知客户端消息拒绝。切页或切通道关闭旧连接，再以新点集建立连接；没有客户端修改订阅消息。

每个 API 至多 64 客户端，发送缓冲至多 1 MiB；合并只作用于显示状态，慢客户端、认证不可用或响应超限发 ResyncRequired 后断开。后台失焦或切换视图暂停订阅；返回后重读，不把缓存恢复成当前数据。页面须同时核对目录 activeRevisionId 和观测 configRevision；旧修订、断线及待同步不显示为有效当前值。

辅控优先打开实时点集 WebSocket，以首条授权的 `PointStates` 初始化显示。首帧失败时使用同范围 HTTP 点集定位会话、授权、版本或响应异常，诊断结果不作为实时确认。

## Web 行为

运行监控中常驻“监控画面 / 实时数据 / 历史查询 / 告警”入口，不增加工作区。数据浏览按工程名称选择、节点分组通道树、全部点位及跨通道名称搜索；右侧点表按 8/16/32 行有界分页，只有当前页已确认启用且唯一来源的点进入实时订阅。ID 位于可复制的详情，不作为必填入口。

可见历史按钮、右键菜单及键盘入口打开同一侧栏；历史模式独立于实时订阅和 point.read。历史调用沿用 `/api/v1/history/points|events|trends`，固定起止范围及完整游标分页，保留原修订、节点、源/接收时间、类型及质量；浮点散点不跨缺测连接，其他类型保留原始记录。多点实时来源历史对比沿用最多四点契约；事件历史不假装支持该对比。已有画面绑定可带稳定点引用进入同一详情。
