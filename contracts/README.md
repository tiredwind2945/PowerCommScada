# contracts

2026-11-26 画面接口业务范围：`/api/v1/screens/*` HTTP及图形订阅仅集控装配；辅控和采集转发的HTTP画面请求返回404，WebSocket不接受升级；辅控位置图见[专用契约](auxiliary/locations/v1/README.md)。历史选点不随图形接口裁剪。

2026-11-19 [普通 ZIP 实例备份 v1](instance-backup/v1/README.md)：新增不加密的独立容器契约；当前接入数据库快照导出/类型与引用校验、SQLite 快照及存储代次原语。完整主机维护、恢复安装和页面尚未接通。

2026-11-19 [辅控点及依赖隔离约束](forward/v1/point-dependency-isolation.md)：已接入计算依赖/逐输出执行资格、独立快照/范围证据、TLS 显式消费门禁、[告警不可判定与覆盖归档](alarm/v8/point-coverage.md)、控制/场景局部失效接口及[逐点读取 v2](http/v2/point-coverage.md)；生产节点生命周期、消费者装配、持久恢复流水与发布解耦尚未贯通，`pointDependencyIsolationV1` 未开放生产协商。

2026-11-19 [配置生命周期 v1](configuration/v1/README.md)：统一草稿、发布与实际运行核验语义；首批接入本机 SQLite 持久草稿和网页一键发布。完整工程适配与页面分支收敛仍在后续范围。

2026-11-03 [集控接线图契约](screens/v1/collector-monitoring.md)：Scene v1 可选 collector、16张原子保存/原号查询、已发布画面256+32点订阅及序号变化帧；旧通用32点接口保持。

2026-10-26 原始观测要求 `recoveryObservationTransportV2`，两端同时升级；1024条/1MiB帧、4帧窗口、中心组提交和累计持久ACK见[契约](forward/transport-v2/recovery-observations.md)。记录schema1/2与数据库格式保留。

2026-10-24 设备范围读取采用[设备 v2](equipment/v2/README.md)，新增独立主归属、安全计划、确认和安装状态；v1 完整目录保持工程级语义。策略缺省 exact_v1，显式祖先读取白名单与入口限制见[入口清单](../docs/architecture/设备可信范围入口清单.md)。

跨进程与前后端契约的唯一来源（需求文档 §18）。契约先冻结、再实现：任何接口载荷字段的增删都先改本目录，再改 `server/` 与 `web/`，最后同步 `docs/interfaces`。

2026-10-23 软件交付新增 [统一 manifest v2](deployment/v2/README.md) 与 [场景部署 v1](deployment/v1/README.md)，依据 [ADR-0005](../docs/architecture/ADR-0005-统一产品构建与场景部署.md)。统一构建不更改现有工程包或 Forward 内部协议版本；部署记录只含配置路径，不含凭据正文；本机CLI与状态语义见[部署接口](../docs/interfaces/统一软件包与场景部署.md)。

## 目录约定

```text
contracts/
├── deployment/
│   ├── v1/         场景计划、安装记录、Forward 启动引用及私有进程状态
│   └── v2/         统一软件交付 manifest（不同于工程/备份 package 版本）
├── http/
│   └── v1/         人机 API（/api/v1）的请求与响应 schema
├── package/
│   ├── v1/         中立工程包 manifest、旧版记录、节点工件与发布任务备份 schema
│   ├── v2/         工程修订、通道、逻辑点记录 v2 schema
│   ├── v3/         带逐点历史策略的逻辑点记录 v3 schema
│   └── operations/v1/ 显式部署实例授权，默认停用且尚未装配HTTP
├── point-recognition/v1/  Web/C++ 点名识别共享规则（唯一输入）
├── project/v1/     草稿协议参数、输入绑定与历史策略 schema
├── project/forwarding/v1/  中心转发目标、映射、策略、草稿双 CAS 与操作回执
├── equipment/v1/   站点/区域/手工设备目录、双版本保存与持久操作回执
├── alarm/v1/       类型化告警规则、运行查询/确认与边界证据
├── alarm/v2/       原检查点播种的只读回差核对
├── diagnostics/v1/ 单点已发布来源、连接声明及可信点快照的只读核对
├── screens/v1/     版本化监控/电气场景、图元与内嵌 PNG/JPEG 资源 schema
└── forward/v1/     SCADA 与 Forward 的内部消息草案；D3 整体尚未冻结
```

版本以路径或 `schemaVersion` 字段表达。破坏性变更升版本，兼容性变更走新增可选字段。

设备首切片的实际范围、工程级授权、草稿/运行隔离及提交未知查证见 [设备契约](equipment/v1/README.md) 和 [接口说明](../docs/interfaces/设备目录与手工设备接口.md)。目录与操作证据的记录级包参与器不代表完整包任务或脱敏模板已经交付。

## 人机 API 共同规则（摘自需求文档附录 C2）

| 规则 | 内容 |
| --- | --- |
| 前缀与传输 | 所有业务接口位于 `/api/v1` 之下，同源；当前仅回环监听，不直接暴露互联网 |
| 工程上下文 | 请求中明确 `projectId`，服务端核验对象归属，一个合法 `pointId` 不能跨工程越权访问 |
| 并发控制 | 变更携带 `requestId` / 幂等键与必要的版本条件；冲突返回 409 并带当前版本，不覆盖用户编辑 |
| 长任务 | 导出、导入、发布、复杂查询走任务接口，返回 202 + `jobId`，浏览器不需要保持请求不断开 |
| 响应边界 | 分页、时间范围、资源数与响应体均有上限，服务端提供确定排序 |
| 错误载荷 | 含 `code`、`message`、`requestId`、`resource` 与可重试条件；面向用户的信息不含 SQL、口令、堆栈与内部路径 |

### 错误载荷

由 `server/transport` 统一生成，形状固定为：

```json
{
  "code": "NOT_FOUND",
  "message": "请求的资源不存在",
  "requestId": "6f1c0d2e-....",
  "resource": "/api/v1/unknown"
}
```

传输层当前实际产生的错误码：

| HTTP | code | 触发条件 |
| --- | --- | --- |
| 404 | `NOT_FOUND` | 无匹配路由；由 `setMissingHandler` 与 `dispatch` 两处产生，形状一致 |
| 405 | `METHOD_NOT_ALLOWED` | 路径已注册但不支持该请求方法 |
| 500 | `INTERNAL_ERROR` | 路由已注册但未绑定处理器（装配错误） |

草稿通道删除使用公共错误载荷，登记以下业务错误：

| HTTP | code | 触发条件 |
| --- | --- | --- |
| 400 | `DRAFT_CHANNEL_INVALID` | 删除字段、版本或参数无效 |
| 403 | `DRAFT_CHANNEL_ACCESS_DENIED` | 当前角色绑定未同时满足 `channel.edit` 与工程范围 |
| 404 | `DRAFT_CHANNEL_NOT_FOUND` | 指定草稿或通道不存在，或不是可编辑的工程草稿 |
| 409 | `DRAFT_CHANNEL_CONFLICT` | 草稿或通道行版本不匹配 |
| 409 | `DRAFT_CHANNEL_REFERENCED` | 逻辑点输入仍引用该通道，包括禁用绑定 |
| 503 | `DRAFT_CHANNEL_RESULT_UNKNOWN` | 删除提交结果未知，必须读取核验，不能自动重试 |
| 400 | `DRAFT_POINT_INVALID` | 逻辑点字段、类型、绑定、历史策略或行版本无效；已有逻辑点类型不可变 |
| 400 | `DRAFT_POINT_QUERY_INVALID` | 点位查询含未知 / 重复字段、非法游标或分页上限 |
| 403 | `DRAFT_POINT_ACCESS_DENIED` | 当前授权不满足同工程 `point.edit` |
| 404 | `DRAFT_POINT_NOT_FOUND` | 点位不存在于该工程草稿 |
| 409 | `DRAFT_POINT_CONFLICT` | 草稿或点位行版本不匹配 |
| 503 | `DRAFT_POINT_RESULT_UNKNOWN` | 写入提交结果未知，必须读取核验，不能自动重试 |

身份、Origin/CSRF、任务池容量及服务不可用错误复用现有公共契约。

需求文档 §C2 建议的错误码（`AUTH_REQUIRED`、`ACCESS_DENIED`、`REVISION_CONFLICT`、`NODE_OFFLINE`、`COMMAND_RESULT_UNKNOWN` 等）在对应模块落地时补充，届时必须在实现前先登记到本文件。

## 已冻结契约

| 契约 | 文件 | 实现 | 契约测试 |
| --- | --- | --- | --- |
| health 响应 | `http/v1/health.schema.json` | `server/app`（`HealthService`） | `tests/unit/test_healthservice.cpp` |
| 通用错误载荷 | `http/v1/error.schema.json` | `server/transport`（基础字段；可重试与字段错误待业务路由使用） | 基础字段由 HTTP 集成测试覆盖 |
| 登录请求 | `http/v1/auth-login-request.schema.json` | `POST /api/v1/auth/login` 已注册；严格 JSON/Origin/Cookie 边界已实现 | `tests/unit/test_authentication_service.cpp`、`tests/unit/test_authentication_http_api.cpp` |
| 登录成功与当前会话 | `http/v1/auth-session.schema.json` | 登录与 `GET /api/v1/auth/me` 已实现；含工作区、期限、授权版本和 CSRF 令牌 | `tests/unit/test_authorization.cpp`、`tests/unit/test_session.cpp`、`tests/unit/test_authentication_service.cpp`、`tests/unit/test_session_service.cpp`、`tests/unit/test_authentication_http_api.cpp` |
| 退出响应 | `http/v1/auth-logout-response.schema.json` | 幂等退出响应及 Cookie 失效语义 | `tests/unit/test_authentication_http_api.cpp` |
| 自助改密 | `http/v1/auth-password-change-request.schema.json`、`http/v1/auth-password-change-response.schema.json` | `POST /api/v1/auth/password`；当前会话、同源、CSRF、旧密码与 `identity.password.change_self` 或 `iam.user.manage` 授权；密码计算后重新核验当前会话/权限，成功后所有会话失效 | `tests/integration/test_mysql_probe.cpp` |
| 工程范围用户查询 | `http/v1/iam-user-lookup-query.schema.json`、`http/v1/iam-user-lookup-response.schema.json` | `GET /api/v1/iam/users?projectId=…&userId=…`；同一有效项目范围绑定需有 `iam.user.read`，另须同工程至少一个工作区入口权限，目标用户也须在该工程有有效绑定；不返回密码摘要 | `tests/unit/test_identity_administration.cpp`、`tests/unit/test_authentication_http_api.cpp`、`tests/integration/test_mysql_probe.cpp` |
| 工程用户目录 | `http/v1/iam-user-directory-query.schema.json`、`http/v1/iam-user-directory-response.schema.json` | `GET /api/v1/iam/users?projectId=…&limit=…&afterUserId=…`；同一工程级 `iam.user.read` 授权，另须同工程至少一个工作区入口权限，按 userId 键集分页，默认 20/最多 100 条；不返回密码摘要 | `tests/unit/test_identity_administration.cpp`、`tests/unit/test_authentication_http_api.cpp`、`tests/integration/test_mysql_probe.cpp` |
| 授权工程目录 | `http/v1/project-directory-query.schema.json`、`http/v1/project-directory-response.schema.json` | `GET /api/v1/projects?limit=…&afterProjectId=…`；逐次会话复核，仅列出同一有效工程级绑定具有 `project.read` 的工程，按 projectId 键集分页，默认 20/最多 100 条 | `tests/unit/test_authentication_http_api.cpp`、`tests/integration/test_mysql_probe.cpp` |
| 单点最新值 | `http/v1/realtime-point-query.schema.json`、`http/v1/realtime-point-response.schema.json` | `GET /api/v1/realtime/points/latest?projectId=…&nodeId=…&pointId=…`；当前会话逐次按同一角色绑定的 `point.read` 与工程/点范围授权后读取进程内快照。返回陈旧状态、类型化值、质量与独立源/接收时间；64 位数为十进制字符串。无快照或无点返回 404 | `tests/unit/test_authentication_http_api.cpp`；真实 Forward 联调待验证 |
| 历史/SOE固定快照导出 | `http/v1/history-extensions.schema.json#/$defs/exportQuery` / `exportResponse`、`history/v1/query-export.md` | GET `/api/v1/history/points-export`、`events-export`；单线程同连接只读RR，逐页当前精确同条授权，31天/64页/16MiB/10秒，全有或全无，保留原类型、质量、双时标和retainedFrom；历史同条history.read+history.export，SOE同条event.read+event.export，必须成功审计 | `test_history_query_http_api`、`test_mysql_event_history`、`test_history_extensions.py`、`web/tests/data-client.test.mjs`；实际通过范围见[实施记录](../docs/verification/历史导出聚合与受保护保留实施-2026-10-24.md) |
| 中心计算历史来源 | `http/v1/calculated-history.schema.json`、`history-point-response.schema.json` | 原样calculated来源，executionId/sequence/calculatedAt、定义摘要与依赖证据；失败值保留null，无伪采集身份。schema41独立表与包参与器，查询/游标/导出/聚合/目录/保留接入，结果及依赖同条授权 | `test_history_sample`、`test_mysql_event_history`、`test_runtime_catalog_http_api`；[记录](../docs/verification/中心计算历史与普通告警实施-2026-10-24.md) |
| 中心计算普通告警 | `alarm/v10/rule.schema.json` / `state.schema.json` / `transition.schema.json`、`calculation/v1/calculated-alarms.md` | 显式计算来源，Boolean/int64/float64零延时普通条件，完整计算证据；可信baseline无转换，连续live才激活/恢复；提交核权、同条完整依赖范围，ACK与共享审计同事务，无通知/自动控制资格。schema42仅使采集列可为NULL | `test_calculated_alarm_pipeline`、`test_alarm_http_api`、`test_mysql_alarm_runtime`、`test_calculated_alarm.py`；[记录](../docs/verification/中心计算历史与普通告警实施-2026-10-24.md) |
| 类型化大窗分桶 | `http/v1/history-extensions.schema.json#/$defs/aggregateQuery` / `aggregateResponse` | GET `/api/v1/history/aggregate`；单点原接收时间分桶，字符串计数、精确64位/定点极值原样本、来源/质量/类型/源时标/缺测断段，最多3650天/31天桶/512桶/1024段，复用快照扫描预算 | `test_history_trend_reducer`、`test_history_query_http_api`、`test_history_extensions.py`、`web/tests/data-client.test.mjs` |
| 历史保留预检与清理 | `http/v1/history-extensions.schema.json#/$defs/retentionQuery` / `retentionAction` / `retentionResponse`、`history/v1/aggregation-retention.md` | GET/POST `/api/v1/history/retention`；默认关闭，实际计数/字节/消费者水位/pin/任务保护，持久冻结候选和retainedFrom/基线/回执，配置与执行权限分离，写入及删除共用guard；本轮只删三张派生历史表（采集、计算、SOE），原始流水不删 | `test_mysql_event_history`、`test_history_query_http_api`、`test_history_extensions.py`；[接口与限制](../docs/interfaces/历史导出聚合与保留清理.md) |
| 单点历史查询 | `http/v1/history-point-query.schema.json`、`http/v1/history-point-response.schema.json` | `GET /api/v1/history/points`；读取前和返回前分别重读当前会话，按同一角色绑定的 `history.read` 与工程/点范围逐次核权后，按接收时标 `[from, through)` 查询。参数包含秒/纳秒上下界与 1～500 的 `limit`，返回原类型、质量、双时标与 `truncated`；`truncated=true` 时返回 `nextAfter`，续读须同时提交完整的 7 个 `after*` 字段并保持工程、点、时间窗不变，游标按接收时标/节点/实例/流/会话代次/序号排他排序。最多 16 个在途查询、2 个数据库线程，连接在查询线程内创建和释放。MySQL SELECT 设 5 秒执行上限，连接超时仍取决于部署驱动配置。`/ops` 按最近 1/24 小时逐页展示，每页 100 条；浮点值提供按质量着色的原始样本散点视图，其他类型保留在表格中。跨页不提供一致性快照，并发补写到已越过排序键的位置可能不在后续页出现 | `tests/unit/test_authentication_http_api.cpp`、`tests/web/test_ops_monitor.js`、`tests/integration/test_mysql_probe.cpp`；实库路由待验证 |
| 有界多点历史查询 | `http/v1/history-trend-query.schema.json`、`http/v1/history-trend-response.schema.json` | `GET /api/v1/history/trends`；1～4 个不重复逻辑点，最多请求 200 条并按点均分，每点额外读取一条判断截断。首次读取、每个后续点读取前和返回前均用最新会话和同一角色绑定的 `history.read` 逐点核验完整点集，任一点无权整次拒绝，不返回部分结果；读取期间撤权不继续读后续点。响应按请求顺序返回类型化原始样本及逐点截断标志；任一点查询失败则整次失败，不返回部分结果。共用最多 16 个在途查询和 2 个数据库线程。`/ops` 当前可对比最近 1/24 小时最多 4 点、总预算 100 条的原始表格及浮点散点图；图按点分行、共用接收时间横轴，各行独立数值刻度，颜色区分质量。可选 `sampling=preserveBreaks`：每点最多扫描 999 条完整时间窗原始样本，保留首尾、连续质量/来源区间的 float64 极值和变化两侧，离散值变化也保留两侧；预算不足返回 422，达到第 1000 条返回 409，不输出不完整摘要。响应附 `sampling`，缩减模式逐点附 `scannedCount`；仍不提供跨点一致性快照或大时间窗聚合 | `tests/unit/test_authentication_http_api.cpp`、`tests/web/test_ops_monitor.js`；实库路由待验证 |
| 单点实时订阅 | `http/v1/realtime-point-query.schema.json`、`http/v1/realtime-point-subscription.schema.json` | `GET /api/v1/realtime/points/subscribe?projectId=…&nodeId=…&pointId=…` 升级 WebSocket；精确 Origin 守卫、Cookie 当前会话及 `point.read` 逐次校验。每连接一个点，最多 64 连接；无快照发 `PointUnavailable`，慢客户端或认证服务不可用发 `ResyncRequired` 并断开。每次点状态变化和每 10 秒重新核权 | `tests/unit/test_authentication_http_api.cpp`；真实 Forward 联调待验证 |
| 发布任务状态查询 | `http/v1/publication-task-query.schema.json`、`http/v1/publication-task-response.schema.json` | `GET /api/v1/publication-tasks?projectId=…&publicationId=…`；省略任务 ID 时按工程发现待承接任务（执行未决优先，其次最新创建）；读取前及返回前复核同工程 `project.publish`，跨工程按不存在处理。新增来源/工件版本供只读重新核对；不自动下发 | `tests/unit/test_authentication_http_api.cpp`；本轮真实 MySQL 与正式页面范围见[记录](../docs/verification/采集转发诊断空态与发布承接-2026-11-02.md) |
| 发布来源查询 | `http/v1/publication-source-query.schema.json`、`http/v1/publication-source-response.schema.json` | `GET /api/v1/publication-sources?projectId=…&revisionId=…&nodeId=…`；逐次复核同工程 `project.publish`，首次激活来源另核 `project.activate`；返回当前草稿/工件版本、激活标志和生效基线；创建任务时仍事务重核 | `tests/unit/test_authentication_http_api.cpp`；MySQL 实库路由待验证 |
| 草稿节点工件准备 | `http/v1/draft-artifact-query.schema.json`、`http/v1/draft-artifact-versions.schema.json`、`http/v1/draft-artifact-save.schema.json`、`http/v1/draft-artifact-saved.schema.json` | `GET/POST /api/v1/draft-artifacts`；同工程 `project.edit`，POST 另核 Origin/CSRF；有界数据库线程读取版本、从一致性草稿快照生成并 CAS 保存单节点工件，不改变运行版本 | `tests/unit/test_authentication_http_api.cpp`、`tests/web/test_publication_create.js`；MySQL 实库路由待验证 |
| 工程草稿创建与查询 | `http/v1/draft-revision-create.schema.json`、`http/v1/draft-revision-query.schema.json`、`http/v1/draft-revision-response.schema.json` | `POST/GET /api/v1/draft-revisions`；同工程 `project.edit`，创建另核 Origin/CSRF，事务复核工程/基线版本并复制生效配置；待启用工程创建空草稿，不改运行版本；查询供结果未知时核验 | `tests/unit/test_authentication_http_api.cpp`、`tests/web/test_publication_create.js`；MySQL 实库路由待验证 |
| 当前基线草稿列表 | `http/v1/draft-revision-list-query.schema.json`、`http/v1/draft-revision-list-response.schema.json` | `GET /api/v1/draft-revisions/list?projectId=…&limit=50&beforeRevisionNumber=…`；同工程 `project.edit` 在有界线程执行前再次复核；同一只读快照返回可编辑工程基线、工程行版本和精确匹配基线的草稿轻元数据，按修订序号降序有界分页；无草稿返回空列表，不自动写入。仅总共一个且无后续页时可自动复用；多草稿显式选择，跨页基线/版本变化须重新读取。草稿读取服务不可用时返回 `503 / DRAFT_LIST_UNAVAILABLE` | `tests/unit/test_authentication_http_api.cpp`、`tests/integration/test_mysql_probe.cpp`；实库验证按当次记录 |
| 通道列表与 IEC104 草稿编辑/删除 | `http/v1/draft-channel-{create,update,delete,delete-response,list-query,list-response,query,response}.schema.json`；版本查询复用草稿修订 schema | `POST/GET/PUT/DELETE /api/v1/draft-channels`、`GET /api/v1/draft-channels/list`、保留 `/revision`；同工程 `channel.edit`，写入另核 Origin/CSRF；列表有界分页，修改/删除使用草稿/通道双 CAS，删除拒绝逻辑点引用，不改变运行配置 | HTTP 授权/冲突单测、共享客户端校验、真实 MySQL 仓储与浏览器验证，见 `docs/architecture/共享通道组件实施记录.md` |
| IEC 104 逻辑点草稿 | `http/v1/draft-point-create.schema.json`、`http/v1/draft-point-update.schema.json`、`http/v1/draft-point-list-query.schema.json`、`http/v1/draft-point-list-response.schema.json`、`http/v1/draft-point-query.schema.json`、`http/v1/draft-point-response.schema.json`；版本查询复用草稿修订查询与响应 schema | `POST/GET/PUT /api/v1/draft-points`、`GET /api/v1/draft-points/list` 及 `GET /api/v1/draft-points/revision`；均按同工程 `point.edit` 核验，写入另核 Origin/CSRF；列表按点位 ID 游标分页并可按通道引用筛选（含禁用绑定），修改以草稿 / 点位双行版本 CAS 校验，逻辑点类型不可变，允许移除全部输入，保存完整可空历史策略，不改变运行点表 | `tests/unit/test_authentication_http_api.cpp`、`tests/integration/test_mysql_probe.cpp`、Web 客户端与浏览器回归；实测范围以实施记录为准 |
| 创建待授权发布任务 | `http/v1/publication-task-create.schema.json`、`http/v1/publication-task-response.schema.json` | `POST /api/v1/publication-tasks`；仅限已启用工程的普通发布，逐次复核同工程范围的 `project.publish`；从已保存节点工件创建待授权任务，不发送节点消息 | `tests/unit/test_authentication_http_api.cpp`、`tests/integration/test_mysql_probe.cpp` |
| 创建待授权激活任务 | `http/v1/activation-task-create.schema.json`、`http/v1/publication-task-response.schema.json` | `POST /api/v1/activation-tasks`；仅限待启用工程、空旧基线；服务端设置激活标志，逐次复核同工程范围的 `project.publish` 与 `project.activate`；仅保存任务 | `tests/unit/test_authentication_http_api.cpp`、`tests/integration/test_mysql_probe.cpp` |
| 派发待授权发布任务 | `http/v1/publication-dispatch-request.schema.json`、`http/v1/publication-dispatch-response.schema.json` | `POST /api/v1/publication-tasks/dispatch`；当前会话、Origin/CSRF、同工程 `project.publish`、任务发起人及节点匹配后受理；Forward 节点须在线且单节点无并行任务，后续每次发送重新授权与检查来源；202 仅表示受理 | `tests/unit/test_authentication_http_api.cpp`、`tests/unit/test_forward_tls_session.cpp` |
| 认证公开错误 | `http/v1/auth-error.schema.json` | HTTP 状态/稳定错误码映射已实现；内部诊断不会进入响应 | `tests/unit/test_authentication_transport.cpp` |

| 工程包 manifest v1 | `package/v1/manifest.schema.json` | 清单编解码、语义/配额校验和导入状态机已实现；ZIP64/暂存文件/API 待实现 | `tests/unit/test_package_foundation.cpp` |
| 实例备份 manifest v2 / 认证密文捕获 | `package/v2/manifest.schema.json`、`package/v2/encrypted-capture.md` | 显式Instance范围；按源版本要求必需参与器/零条目（v30为31项，v31为32项，v32为33项）、工程修订向量、身份/水位摘要和SecretRef。单一MySQL只读快照→AES-256-GCM有界本机捕获/认证已接入；应用屏障、实例HTTP、恢复/替换/激活未完成，见[说明](../docs/interfaces/实例快照捕获工具.md) | 包foundation/crypto单测、MySQL snapshot、联合Chrome/控制实库捕获 |
| 持久包任务与历史归档 | `package/v2/job-lifecycle.md`、`package/v2/package-job-archive.schema.json` | v31 `package_jobs`，operation幂等、工件唯一关联、owner/CAS、同事务审计和启动中断；FullBackup新增`project.packageJobs`。归档不含工件ID/密钥/执行资格，不可实例化为活跃任务，见[任务说明](../docs/interfaces/持久工程包任务基础.md) | 包任务单测与真实MySQL专项、快照归档往返 |
| 实例包操作授权与导入准备 | [实例授权v1](package/operations/v1/README.md)、`package/v2/import-preparation.md` | 同一显式部署grant同时满足实例备份/IAM/Secret权限；当前人类会话与版本逐次查证。私有密文认证后才访问typed记录，预检只到Staged且`commitEligible=false`；未装配HTTP/恢复提交，见[授权说明](../docs/interfaces/实例工程包操作授权.md) | 实例授权、实际安全文件读取/撤权、私有暂存与准备服务回归 |
| 认证源目录与恢复计划 | `package/v2/recovery-source-catalog.md`、`package/v2/recovery-plan.schema.json`、`package/v2/recovery-plan.md` | 已认证 Staged 密文与真实 MySQL 目标共同快照按类型化稳定键比对；同 ID 内容、主体类型、登录名冲突阻断，秘密/信任证据默认未核验。复核逐次授权、重读源/目标/依赖/任务，追加 inventory 单独报告；始终不可执行，尚无业务恢复 SQL/HTTP/激活，见[门禁说明](../docs/interfaces/恢复计划与安全门禁.md) | 源目录与计划领域回归、独立报告 schema/摘要、真实 MySQL 目标与生产门禁桥接 |
| 完整载荷SQL隔离与来源归档 | `package/v2/recovery-isolation.md`、`package/v2/generation-archive.schema.json`、`package/v2/isolation-response.schema.json` | 目标key域AES256GCM分块保存全部原typed载荷，SQL读回重验后任务/代次/审计同事务封存；Writing/Sealed/Cancelled/Interrupted来源归档包含实际密文，不恢复为活跃任务。Isolated不构成待启用登记或live安装，接口见[隔离说明](../docs/interfaces/实例恢复隔离与完成状态.md) | chunk crypto/完整档案往返、独立JSON/schema与真实MySQL生产服务/故障专项 |
| 事件输入流水位备份 v1 | `package/v1/event-input-stream-checkpoint.schema.json` | 准确对应project/node/stream/nextSequence/checkpointId五列，原修订/代次在逐事件中；捕获验证连续原输入和消费者位置，恢复不授予节点身份 | `tests/unit/test_event_input_stream_package.cpp`、`tests/integration/test_mysql_package_snapshot.cpp` |
| 工程修订记录 v1/v2 | `package/v1/project-revision.schema.json`、`package/v2/project-revision.schema.json` | v2 可携带按草稿行版本绑定的 Framework/app schemaVersion 6 派生工件及 SHA-256；内部单节点生成使用一致性快照与版本条件保存，多节点按节点生成只读结果且不写入此字段；解码兼容 v1，完整备份保留工件，导入与克隆清除工件并转草稿；完整工程包容器未实现 | `tests/unit/test_package_foundation.cpp`、`tests/unit/test_forward_runtime_model_validator.cpp`、`tests/integration/test_mysql_probe.cpp` |
| 节点运行工件备份 v1 | `package/v1/node-runtime-artifact.schema.json` | `project.nodeRuntimeArtifacts` 仅参加完整备份，校验后保留模型字节、摘要和来源版本；普通工程导入与克隆丢弃该派生记录，需重新生成；完整工程包容器未实现 | `tests/unit/test_package_foundation.cpp`、`tests/integration/test_mysql_probe.cpp` |
| 发布任务备份 v1/v2 | `package/v1/publication-task.schema.json`、`package/v2/publication-task.schema.json` | `project.publicationTasks` 仅参加完整备份；v2 任务记录支持待授权、准备、激活、完成及实际未知等状态，解码兼容仅含待授权/过期的 v1，引用节点工件的版本与摘要；持久状态本身不构成发布许可；导入与克隆校验后丢弃，完整工程包容器未实现 | `tests/unit/test_package_foundation.cpp`、`tests/integration/test_mysql_probe.cpp` |
| 逻辑点记录 v1/v2/v3/v4 | `package/v1/logical-point.schema.json`、`package/v2/logical-point.schema.json`、`package/v3/logical-point.schema.json`、`package/v4/logical-point.schema.json` | v2 可带最多 16 条 IEC 104 输入绑定；v3 增加可空逐点历史策略；v4 增加可空的单点状态含义并区分人工确认和带规则版本的待核对默认值，旧版解码为无状态含义。完整备份保留策略；导入/克隆保留策略但停用物理输入绑定，克隆重写绑定和通道 ID；脱敏模板清除绑定。完整工程包容器未实现 | `tests/unit/test_package_foundation.cpp`、`tests/integration/test_mysql_probe.cpp` |
| 通道记录 v1/v2 | `package/v1/channel.schema.json`、`package/v2/channel.schema.json` | v2 可带 `project/v1/iec104-client-settings.schema.json` 类型化参数；解码兼容 v1，完整备份保留，导入/克隆清除物理节点与协议参数并禁用，脱敏模板导出也清除；其余协议与机密未实现 | `tests/unit/test_package_foundation.cpp`、`tests/integration/test_mysql_probe.cpp` |

单点最新值接口的 `availability=stale` 表示不能作为当前有效值，即使保留的原始质量 `freshness` 仍为 `fresh`。WebSocket 只推送发生变化的最新显示状态，单连接发送缓冲上限 64 KiB；发生溢出须重新同步。`/ops` 页面用这两个接口监视单点：查询后的值在订阅确认前标记待同步，断线后重新查询并订阅。两条只读链路均不构成持久检查点。

2026-09-26 验证补充：上表的草稿/通道/单点、节点工件、发布来源、首次激活任务、
派发、任务状态、实时 HTTP/WS 和单点历史接口，已在 Chrome + 独立 SCADA/Forward
进程 + 临时 MySQL 8 的单节点首次闭环中验证。见
[首次闭环记录](../docs/verification/M1单节点首次闭环验证记录.md)。
该记录更新表中相应“实库路由/真实 Forward 联调待验证”的限定场景；多点历史/缩减、
二次发布及其他未覆盖路线仍不能据此视为实库整链通过，D3 仍未整体冻结。

## 待冻结（阻塞后续增量）

- 持久化/多实例共享失败限制、可查询的持久认证审计和期限配置入口（当前路由只允许回环单实例经同机 HTTPS 入口代理；进程内账号/来源双桶不能作为多实例最终方案）。
- Forward 内部协议的完整机器凭据轮换、事件持久去重/恢复、跨进程点值检查点、持久确认与可执行续传流程；TLS 握手、会话代次及单流点值快照安装已有当前切片，仍阻塞完整纳管验收。

### D3 进行中：握手、点值与事件批次、恢复和确认边界草案

`forward/v1/forward-hello.schema.json` 定义首条 Forward 能力声明：节点、实例、
机器身份标识、独立/纳管状态、当前配置修订、能力、批次上限、值类型与来源
协议。`ForwardHelloCodec` 限制载荷为 16 KiB，拒绝未知字段、重复列表项与
不支持的线格式版本；`ForwardHelloAdmission` 只把传输层已认证机器身份与
可信节点登记匹配，逐项检查部署要求，并仅从登记记录返回允许工程。
未登记节点只可进入后续登记流程；此判定不建立网络会话，也不允许应用
点值。`forward/v1/forward-welcome.schema.json` 定义 SCADA 权威的管理归属、
允许工程、逐工程期望配置版本、会话代次与协商批次上限。纯
`ForwardSessionGuard` 只接受准入成功的节点，由可信配置映射建立会话，
拒绝错误工程/节点/实例、旧配置及超限批次；未有期望配置版本的工程不接收
点值。实际网络会话、会话代次分配与回收、心跳、机器凭据生命周期和正式接管
流程仍待实现。

`forward/v1/examples/forward-hello.json` 与 `forward-welcome.json` 是两仓共用的
正例：Forward 编码声明、解码响应；SCADA 解码声明、编码响应。两端测试按
JSON 结构核对同一组示例，并覆盖版本、长度、工程顺序及实例不匹配。
此互验只证明线格式兼容，不构成传输层认证、实际会话或配置下发成功。

`forward/v1/tls-framing.md` 定义长度前缀和双向 TLS 1.3 的会话草案。SCADA 侧
已有可独立测试的 Qt TLS 入站适配：客户端叶证书 SHA-256 指纹只映射可信
节点登记，Hello 自报身份仍须与登记一致；首帧限制 16 KiB，准入成功后
仅接受 4 KiB 的 `ConfigResult`，配置请求在当前会话内受工程、修订和发布 ID
约束。回环测试覆盖证书缺失、未登记证书、身份冒用、超限帧及准备/激活回执。
SCADA 主进程已有默认关闭的 TLS 监听和部署指纹登记准入，Forward 主进程已有
主动连接，两进程已在回环环境完成握手。身份服务启用时，SCADA 在启动恢复
中断任务后，从 MySQL `projects.active_revision_id` 一致性读取部署登记工程的
已生效修订，并核对修订归属和 `published` 状态；Welcome 只向相应节点发送
该修订，未发布、禁用或不存在的工程
保持空值，读取失败拒绝启动。内部协调器在注入 TLS 入口时，单节点持久确认
后会更新可信修订并撤销该工程的旧会话，新会话取得新修订；此路径已由受授权派发入口经组合根协调器调用。业务登记仓储与进程重启代次持久化仍待实现。
`POST /api/v1/publication-tasks` 使用精确 Origin、会话 Cookie 和 CSRF，按当前
会话逐次校验同一工程范围的 `project.publish`。此入口仅用于已启用工程，
待启用工程走独立的 `POST /api/v1/activation-tasks`，拒绝 `activationRequired` 或 `approved`
等客户端授权声明。请求只携带草稿/节点工件 ID、行版本与预期旧生效版本，
服务端在工作线程读取已保存工件，并在事务中复核草稿、工件和工程基线。
成功返回 `201` 与 `pending_authorization` 状态，不向节点发送消息；重试前
可按任务 ID 查询，重复 ID 或来源变化返回冲突。请求与响应分别见
`http/v1/publication-task-create.schema.json`、
`http/v1/publication-task-response.schema.json`。
`POST /api/v1/publication-tasks/dispatch` 明确启动已保存的待授权任务，请求只包含
工程、任务和节点 ID；由当前发起人以 `project.publish` 授权提交，激活任务再核同工程的 `project.activate`。入口核验
Origin/CSRF 后才查询任务，跨工程返回 404，状态或节点变化返回 409，节点离线与
同节点忙碌也拒绝受理。成功 `202 accepted=true` 只表示派发流程已受理；真实状态
必须用 GET 查询。派发受理队列最多 16 项、活跃协调器最多 16 个且每节点最多 1 个；超限拒绝并计数，提供待受理、活跃、拒绝、完成及阻断指标。停止时先撤销
会话，重启按持久状态恢复；运行模型校验器未链接 Framework/app 时返回 503 `PUBLICATION_DISPATCH_UNAVAILABLE`，不改变任务状态。
请求与响应契约分别见 `http/v1/publication-dispatch-request.schema.json`、
`http/v1/publication-dispatch-response.schema.json`。
待授权发布任务已有内部持久记录与准备门：一次性读取当前草稿/工件，用当前会话结果核验发起人、动作/工程范围、激活权限以及已准入节点会话和能力。准备门已运行于单独的有界数据库工作线程，组合根在身份服务启用时启动它；它已装配到受授权派发任务。线程启动时在单实例边界恢复中断任务：准备阶段转失败，激活开始后转实际未知；事务恢复失败则拒绝启动。内部发送适配可使用重新读取的 `preparing`/`activating` 状态及两秒内的授权结果向同一 TLS 会话发送 Prepare/Activate；内部回执记录器会异步将回执状态提交给有界工作线程，单节点 Applied 可接续原子确认。内部协调器已对现存待授权任务逐次复核会话和来源后发送两阶段配置，且已接入组合根的有界生产派发入口。单节点已应用后的仓储提交须再次核对任务、工程、草稿、工件版本及唯一启用节点，在同一事务内完成修订、`activeRevision` 和任务状态；多节点草稿不能由单个节点回执提交。两仓现将 Welcome 的逐工程版本视为当前认可的已生效基线，准备请求的 `expectedActualRevision` 须等于此基线和节点实际版本，目标 `configRevision` 可不同；首次发布使用空基线和非空目标。`applied` 回执不自动放行新版本点值，SCADA 持久确认后须重新握手。每次真正发送前还必须重新复核，因此不能视为真实纳管链路已交付。

`forward/v1/prepare-config.schema.json`、`activate-config.schema.json`、
`config-result.schema.json` 是配置准备、激活与节点实际版本回执的 v1 **草案**。
准备消息以内联 Base64 承载最多 8 MiB 的 Framework/app schemaVersion 6
运行模型原始 UTF-8 字节，并用长度与 SHA-256 校验，不包含外部资源或机密；
`initiatedBy` 仅用于审计关联，不提供授权；`changeScope=fullNodeRuntime` 限定
首次激活范围，`requiredCapabilities` 必须由可信会话能力逐项满足。
激活只引用同一会话、发布 ID、修订和摘要。`ConfigResult` 将目标修订与
`actualRevision` 分开；`prepared` 不推进实际版本，`applied` 必须明确报告
目标版本，超时/失联只能报告 `actualUnknown`。四份共用示例仅验证线格式，
其中 `{}` 模型不是可运行工程。Forward 当前支持单工程首次激活及显式本地
已应用快照路径；进入 Running 且快照提交成功后才回报 `applied`，重启时重新
校验并运行后才恢复内存实际版本。SCADA 的请求编码与回执解码已有纯适配，
`server/project` 已加入单节点发布状态机：`prepared` 后必须对可信来源快照
重新授权和校验，`applied` 进入待持久确认，只有提交结果成功才完成；激活后
失联、超时或提交失败标记实际版本未知。状态机在准备前还要求注入运行模型
校验器；可选的 Framework/app 适配器要求原字节为该版本编码器的规范输出，
并执行静态校验及无外部资源的预检。未链接 Framework/app 时适配器拒绝校验。
它尚未接入仓储、HTTP 任务和 TLS
会话，资源准备、运行中替换、跨节点生效证明及回执入库仍未实现；本地快照
摘要不构成机器认证或断电级持久性证明。

`forward/v1/point-update-batch.schema.json` 已定义 `PointUpdateBatch` 的只读增量形状；
`server/integration/forward` 已有严格解码器和 `tests/unit/test_forward_point_batch.cpp`。
批次最多 1024 条、载荷最多 1 MiB，序号在同一批次内严格递增。`streamId`
在节点重启或序号重置时必须更换；每条更新分别携带 `sourceGeneration`、
`sequence`、类型化值、统一/原始质量、可空源时间和独立的接收时间。
64 位整数和时间秒数使用十进制字符串。解码只验证结构和数值范围；
`PointBatchSequenceGate` 已在内存中实现可信快照种子后的跨批次连续性、
重复过滤、旧来源代次拦截与有界来源表；缺口进入必须重同步状态。`PointBatchApplier` 在已认证会话允许的流内使用闸门候选状态，逐条核对已发布点位归属，再将整批写入单流实时分区；只有分区写入成功才推进闸门。质量或时间单独变化也写入；同一绑定升代次后未更新点标陈旧。重复批不写入，缺口及归属冲突标记待重同步。此内存应用不构成持久确认。
Forward 的独立进程已将 Framework/app 的 IEC 104 Client 输入点订阅接到认证 TLS 上行：
节点实际修订与 Welcome 一致、来源点全集齐备后发送完整快照，再按连续流序号发送增量，
并核对 SCADA `received` 水位。快照确认前不发增量；每批增量待确认后再发送下一批，
默认 10 秒未确认则关闭会话并在重连时建立新快照。跨仓进程测试用本地模拟 IEC 104 设备验证了内存接收；
这不构成持久确认、断线续传或真实现场设备验收。

`forward/v1/point-snapshot-cursor.schema.json` 定义已完整应用的点值快照之后
的流身份、下一序号与所有活动来源的逐绑定代次；`PointSnapshotCursorCodec` 严格解码、拒绝
重复来源和超限载荷。该消息**不包含快照点值**，解码成功不代表快照可信。
`begin-point-snapshot`、`point-snapshot-chunk` 与 `end-point-snapshot` 定义有界内容传输：单点值流最多 4096 点、256 块，每块 1～256 点且原始消息不超过 1 MiB。
`PointSnapshotVerifier` 从已认证会话的 `ForwardWelcome` 和可信配置的预期点 ID 集合开始，逐块验证身份、顺序、点 ID 唯一性、来源代次及点数；结束消息以每块原始 UTF-8 JSON 字节的 8 字节大端长度前缀串接后计算 SHA-256，并核对独立游标的边界和来源代次。空快照允许 0 点 0 块。SHA-256 只证明本次传输字节一致，不替代已认证传输。
`PointSnapshotStaging` 在单个已认证会话内保存最多 4096 个点的隔离内存映像，逐块按已发布配置核对点与绑定/通道归属；摘要、游标、配置或会话变化失败即清空，完整校验前不能取出映像。取出时再次核对当前会话。映像仍不是实时状态；`PointSnapshotInstaller` 再核对当前会话与已发布归属，先准备序号闸门，再把完整映像一次替换进 `realtime` 单流内存分区，成功后才启用闸门。分区保存类型、质量和独立时标；旧读视图不会看到半份新点。

`ForwardTlsSession` 现按认证 Welcome 接收点值快照与增量，`PointStreamReceiver` 在同一会话线程串行安装和应用单工程单流。SCADA 从当前已生效的 MySQL 修订及节点 IEC 104 通道读取预期点位归属，启动时加载，单节点发布完成后异步刷新并撤销旧会话；刷新失败时该修订不接收点值。数据消息不能自行新增点位或提升配置版本。重复批不写，缺口/非法归属关闭该会话。进程内分区跨会话保留最后读视图；断线、换流或发布时标为陈旧，新会话必须用完整可信快照重新建立当前值，旧会话/其他工程不能覆盖它。每流最多 4096 点，每节点已发布点位总数最多 65536；超限拒绝加载。完整快照、已应用增量及重复批会回送连续水位的 `received` DataAck，`checkpointId=null`，不能据此清理 Forward 的可恢复缓冲；发送失败即关闭会话。`locallyPersisted` / `targetCommitted` 尚不发送。完整视图现经容量 64 流的单工作线程异步合并写入 MySQL 检查点；提交结果未知时重新读取摘要查证。数据库失败保留最新待写视图并重试，队列满则撤销节点会话。启动时仅按已生效修订和可信点位绑定恢复同版本检查点，并强制标为陈旧；内容损坏或绑定不符拒绝启动，旧修订忽略。正常停机先停止接收，再按默认 10 秒预算排空待写视图；已开始的数据库调用仍等待返回。预算耗尽或数据库写入失败时统计并记录未保存视图数。异常退出仍可能丢失未提交视图，因此 received 不构成持久确认；历史/事件消费与补发续传仍未接入。单节点每工程暂只承载一条点值流，实测 TLS 回归使用模拟消息。
持久游标和确认仍须由后续纳管会话完成。`forward/v1/resume-from.schema.json`、
`recovery-boundary.schema.json` 和 `data-gap.schema.json` 规定同一已认证会话内
的点值续传请求、固定补发区间 `[replayFrom, replayThroughExclusive)` 及
显式缺口。64 位游标仍使用十进制字符串；`streamId` 标识 v1 点值流分区。
纯 `PointResumeDecider` 校验会话代次、节点实例、工程与期望配置版本，再
根据发送端可信连续保留窗口决定补发或重新快照。请求游标等于保留高水位
表示已追平；过期、超前、上下文变化或窗口不连续均返回 `DataGap`。
越权或无效保留窗口不编码成协议消息。接收方必须已有可信快照和连续性
检查点；发送端还须原子固定补发高水位并保留后续增量。本增量没有真实
缓冲、网络重放、持久游标或原子切换，也不补造离线事件。

`forward/v1/event-batch.schema.json` 定义只读 `EventBatch` 草案，包含 SOE 点位
变化、设备事件和通信事件。逐条事件携带稳定 `eventId`、Forward 事件流
`sequence`、可空设备原生 `sourceEventId/sourceSequence`、来源代次、原有效配置
版本、实时/补发声明、类型化值及质量、独立源时间与接收时间。事件 ID 的
去重范围为 `projectId + nodeId + eventId`，同毫秒多事件仍按不同 ID 和流序号
保留；`sourceEventId` 可保存最长 256 字符的设备原始文本。`EventBatchCodec`
沿用点值线格式的数值/时标/质量验证，限制 1 MiB、1024 条及批内事件 ID
唯一和流序号严格递增。会话闸门核验节点声明的 `eventBatch` 能力、当前
发送配置与工程范围，不能用
`origin=live` 自报值决定是否触发控制。纯 `EventBatchSequenceGate` 以可信事件
检查点校验跨批连续性；旧水位与重叠批次标记为需持久事件 ID 核对，不会
自动丢弃。同一连续批中的补发、旧来源代次或旧配置事件标记为仅隔离历史
路径，缺口及容量耗尽须立即安装待恢复锁定状态。候选下一水位只有在原始
事件与去重记录提交后才能安装。持久事件检查点、去重仓储、原规则版本映射和真实恢复
仍待实现。

`forward/v1/data-ack.schema.json` 定义 SCADA → Forward 的点值/事件流确认
草案：`received` 仅表示连续接收，`locallyPersisted` 声明可恢复输入和去重
记录已提交，`targetCommitted` 逐项列出已完成的业务消费者。每条消息带
同一会话/流身份、半开连续水位 `nextSequence`；后两级须有 `checkpointId`，
目标提交还须有非空且无重复的消费者列表。`DataAckCodec` 编解码并拒绝无效形状，
纯 `DataAckDecider` 拒绝越权、旧会话、超出已发送水位、倒退确认和缺少
受信配置要求的消费者，并分别推进接收、持久及目标提交水位。接收确认
不能推进持久水位；只有可信的本地持久确认或更高等级才可作为发送端
清理缓冲的候选依据。`checkpointId` 和消费者列表只是经认证 SCADA 的
声明，真实存储提交、发送端游标持久化、缓冲清理及崩溃恢复尚未实现。
D3 尚未关闭，Forward 尚未完成联调。

## v1.1 需求修订的契约约束（部分仍待形成 schema）

下表是后续接口冻结必须满足的语义，不表示接口已经实现或线格式已经冻结。当前已实现范围以上文各项的明确说明为准；对应流程见 [接口行为与状态边界](../docs/interfaces/接口行为与状态边界.md)。

| 契约 | 必须表达的语义 | 冻结门槛 |
| --- | --- | --- |
| 导入提交与激活 | `POST /imports/{id}/commit` 只登记已校验、待启用版本，不改变当前运行版本；`POST /projects/{p}/activation-jobs` 单独授权，绑定目标版本及当前版本条件，完成环境绑定后进入发布流程；普通发布路由或重启不能绕过待启用约束 | W7a 工程包基础契约 |
| 事件与恢复 | 事件标识、来源代次、流内顺序、原始配置版本、实时/补发来源、缺口范围及恢复边界；快照不能证明离线期间未发生变化 | D3 数据契约 |
| 持久确认 | 明确 DataAck 确认等级、去重记录与消费检查点的持久边界；确认收到不能充当告警/历史已完成 | D3 数据契约，W5 故障验证 |
| 外部系统控制 | 与 Forward 机器身份分离的系统主体、受信通道绑定、原始请求关联、受限角色范围、授权版本和命令幂等范围；不得信任上级自报管理员身份 | W5 控制契约 |
| 人工审批 | 审批绑定 commandId、目标、类型化参数摘要、配置版本、来源代次、发起者、审批者和期限；变化使审批失效，发送前重新授权 | W5 控制契约 |
| 新增动作/API | project.activate、iam.system.manage、alarm.export、event.export；审批沿用 control.approve，历史导出沿用 history.export。需求 C3 的激活、系统主体、审批和三类查询导出路由须形成 schema 和授权测试 | W2/W5/W7 对应增量 |
| 新增持久化对象 | 系统主体/信任绑定、主体角色范围、审批记录及处理检查点同步 Repository、MySQL 迁移、包参与器和克隆引用重写；审批只恢复历史记录 | 各实体实现与 W7a |

以上字段语义在 schema 冻结时统一命名和编码，并携带 schemaVersion/protocolVersion。新增必需语义必须协商能力；不支持时拒绝对应功能，不把旧消息缺省为已授权、实时数据或允许自动激活。


## 单节点运行配置替换（2026-09-26）

沿用 v1 PrepareConfig / ActivateConfig / ConfigResult 字段，新增协商能力名
`configReplace`。基线为空要求 `configFirstApply`，非空要求 `configReplace`；
派发入口及每次重新授权都核对能力、节点报告实际版本与 SCADA 生效基线。
Prepare 只校验；Activate 对同一工程全量停启，无无缝热更新承诺。
节点恢复原已提交配置后，`failed + ACTIVATION_FAILED + actualRevision=expectedActualRevision`
（非空）才构成已证实失败，不推进 SCADA 生效版本；其余失败、未知、回执丢失仍按
`actual_unknown` 处理。失败终态不可重派，新的尝试需新任务和新授权。
终态失败结束会话并重新快照，成功则在数据库提交后装载新绑定和历史策略。
相关实测见 [二次发布记录](../docs/verification/M1单节点二次发布验证记录.md)。

## 2026-09-26 EventBatch 持久输入接入

既有 v1 EventBatch/DataAck 线字段未改变。实际 TLS 入站现已接入按节点/历史已发布修订的归属与类型校验、MySQL 原始事件和连续水位的事务去重；只有提交完成后回 `locallyPersisted`。每会话一批、接收每批至多 100 条/1 MiB（并受 Welcome 限额约束）、全局待写至多 16 批；当前 Forwarder 每批最多 50 条。确认实例/会话代次/流/已发送水位必须完全匹配，`received` 不触发删除。

事件不触发下游动作，也不宣称消费者 `targetCommitted`；点流仍使用 received。旧文段关于事件“仅 Codec/纯闸门”的描述在原始输入范围已由此次实现替代，消费者恢复、缺口运维与其他数据库仍待完成。详见 [验证记录](../docs/verification/Forward事件持久交接验证.md)。


## 2026-09-27 持久事件历史消费

| 契约/参与器 | 当前边界 |
| --- | --- |
| `project/v1/history-record-policy.schema.json` 的可选 `inputSource` | 缺省 `realtime`；`events` 使用持久事件历史，两来源互斥 |
| [事件历史查询 v1](http/v1/history-event-query.md) | `GET /api/v1/history/events`，读取前/返回前当前会话 `history.read` 点范围授权，稳定事件游标分页、原事件 provenance |
| `event.consumerCheckpoints` | v18 持久消费者行版本/连续进度/选择基线；完整备份记录恢复时重置进度并从原输入重建 |
| `history.eventSamples` | v18 稳定事件键幂等历史结果；仅完整备份保留，导入与克隆丢弃 |

恢复按事件原 `effectiveConfigRevision` 读取已发布策略，先幂等提交历史目标后推进消费者检查点。历史保留原类型、源/接收时标与质量，不复制同点实时增量历史，不触发控制或通知。输入持久确认仍是 `locallyPersisted`；告警/通知消费者未装配，不声明 `targetCommitted`。MySQL 实测结果以本轮测试记录为准；记录参与器不等于完整备份任务编排。

## 发布实际状态核查增量（2026-09-27）

`POST /api/v1/publication-tasks/reconcile` 使用
`http/v1/publication-reconcile-request.schema.json` 与 `publication-reconcile-response.schema.json`。
内部新增 `forward/v1/config-state-query.schema.json` 和 `config-state.schema.json`，
需节点声明 `configStateQuery`。仅原发起者以当前发布/激活权限核查 `actual_unknown`；
完整会话绑定、摘要与版本CAS裁决见 [接口说明](../docs/interfaces/发布实际状态核查.md)。
该增量不重发配置，不扩大到多节点；D3/D4整体仍未关闭。


### 2026-10-03 IEC61850 MMS 协商增量

Forward v1 保持旧九字段欢迎与原点/事件对象；协商节点的欢迎可含 negotiatedCapabilities。含 schema6 SCL 的工件要求 iec61850ResourcesV1 和 iec61850DataV1 同时接受，资源项契约见 `forward/v1/iec61850-resource.schema.json`。HTTP 草稿可选 MMS协议与高级 runtimeModelBase64，仅经现有账号授权、双CAS和节点/点范围核验保存。完整行为见 [IEC61850 纳管契约](../docs/interfaces/IEC61850纳管契约.md)。

## 2026-10-12 监控图与电气场景

`screens/v1/scene.schema.json` 冻结 `schemaVersion=1` 的二维场景，编辑与运行共用；包含稳定图元 ID、布局、点位绑定、状态映射、模板版本、跳转及内嵌 PNG/JPEG 原始资源。未知字段、执行代码、外部 URL、非法绑定/资源和超限输入拒绝。场景 2 MiB、图元 2000 项、资源 16 项/单个压缩文件 512 KiB；图片头声明宽高最多 4096、总像素最多 16 Mi，字节内尺寸由前后端校验，非 JSON schema 的字段约束。实时页面最多订阅 32 个不同绑定点。

2026-10-13 场景 v1 增加可选 `navigation:{placement:"bottom",groupId}`，显式引用外层场景已有的纯导航图元组，不引入第二份跳转目标。该组只包含携带有效 `linkScreenId` 的矩形/文字，禁止主绑定、附加绑定和绑定槽；每个目标恰有一条非空且至多 64 个 UTF-16 码元的文字标签，最多 32 个不同目标，可含当前画面。跨图元分组闭包与标签唯一性由 Web/Server 校验，普通组在没有 `navigation` 时保持原语义。HTTP 与工程包继续引用同一场景 schema；目标授权、同工程修订引用检查和克隆目标重写沿用 `linkScreenId`，无新权限动作、路由或数据库迁移。

`GET/PUT /api/v1/screens/draft` 使用同工程 `screen.edit`，PUT 使用 Origin/CSRF 和工程修订/画面双 CAS；`GET /api/v1/screens/published` 使用 `screen.view` 并由服务端选择当前 `activeRevision`；`GET /api/v1/screens/points` 提供按 `point.read` 过滤的有界点位选择器。画面里的每个绑定点另核 `point.read`，列表省略含无权绑定的画面，详情拒绝。保存草稿不修改运行工程，也不产生控制。

新增画面业务错误 `SCREEN_INVALID`、`SCREEN_BINDING_INVALID`、`SCREEN_LINK_INVALID`（400），`SCREEN_ACCESS_DENIED`（403），`SCREEN_NOT_FOUND`、`SCREEN_NOT_PUBLISHED`（404），`SCREEN_REVISION_CONFLICT`、`SCREEN_VERSION_CONFLICT`（409），`SCREEN_POINT_SCAN_LIMIT`、`SCREEN_SAVE_RESULT_UNKNOWN`（503）。提交结果未知需读取核验，不自动重试。身份、同源和容量复用现有认证错误。

`screens.scenes` v1 包记录参与器覆盖完整工程、完整备份与脱敏模板，原始场景与资源一同编解码，克隆重写引用；不是完整工程包任务已验收的声明。具体载荷、版本、授权、资源与验证边界见 [图形场景接口](../docs/interfaces/图形场景与画面接口.md)与[实现记录](../docs/verification/图形功能实现记录.md)。


## 2026-10-12 告警运行切片

[alarm/v1/rule.schema.json](alarm/v1/rule.schema.json) 登记完整规则的 `schemaVersion=1` JSON：工程/节点、规则 ID/版本、配置修订、稳定逻辑点、来源绑定和通道，以及类型化条件、回差和激活/恢复延时。规则草稿保存使用规则/修订双 CAS，只保存当前基线草稿，不改变运行修订。

[Alarm HTTP v1](alarm/v1/http.md) 登记 `GET/PUT /api/v1/alarms/draft`、`GET /api/v1/alarms/states`、`GET /api/v1/alarms/events`、`POST /api/v1/alarms/ack`。复用 `rule.edit`、`alarm.read` 和 `alarm.ack` 字典项，同一角色绑定同时满足动作和目标点范围；读取返回前、人工确认执行前重新授权。Origin/CSRF、操作者来源、稳定确认身份、状态行版本及失联/重启陈旧装饰见契约与 [接口边界](../docs/interfaces/告警判定与状态边界.md)。16 个 HTTP 在途任务、256 条规则/修订、100 条转换/页是首切片限制，不是容量验收。

`package/v1/alarm-rule.schema.json` 的 `alarm.rules` v1 覆盖 FullProject/FullBackup；`alarm-runtime-state.schema.json` 与 `alarm-transition.schema.json` 分别对应仅 FullBackup 的 `alarm.runtimeStates` 和 `alarm.transitions`。定义克隆重写稳定引用并禁用/清物理节点，运行记录不随普通导入或克隆获得活动资格。点模板会移除来源绑定，因此告警 SanitizedTemplate 参与尚未交付，不输出悬空来源引用。记录参与器不表示完整包任务已实现。

运行消费只接收认证且连续的当前点流，失败不推进状态，快照不补造离线告警；没有新增 Forward 线消息、告警 WebSocket 订阅或 targetCommitted。MySQL 迁移 v20/v21 分别提供规则和运行状态表，仓储验证范围以实库测试为准。实现、预算与验证见 [告警运行切片记录](../docs/verification/SCADA告警运行切片验证记录.md)。

## 2026-10-12 告警隔离历史重建

[恢复契约](alarm/v1/recovery.md) 和 [记录 schema](alarm/v1/recovery-record.schema.json) 登记独立 `alarm-events-v1` 消费者，原规则、原事件和缺口证据；所有记录显式 `complete=false`。首个历史基线、原规则版本、来源、质量和时序资料不足不能补造完整恢复。记录与独立消费位置同事务提交，原始输入连续高水位不能被超前。

`GET /api/v1/alarms/recovery` 必填 `projectId` 与稳定 `pointId`，按 ordinal 有界分页跨保留修订查询，查询前及返回前重新核验同一角色绑定的 `alarm.read` 与点范围。响应不缓存，不返回其他点的计数，不提供历史确认或执行入口。

`package/v1/alarm-recovery-record.schema.json` 对应仅 FullBackup 的 `alarm.recoveryRecords`。`event.consumerCheckpoints` 接受 `history-events-v1` 与 `alarm-events-v1`；完整恢复仍从原始输入起点重新验证，重复证据保留首次处理时间，普通导入/克隆丢弃运行记录。v22 同步 MySQL 迁移，实际证据与未完成边界见 [隔离重建记录](../docs/verification/SCADA告警隔离重建验证记录.md)。当前运行状态与人工确认保持独立，原事件确认仍为 `locallyPersisted`，没有新增 Forward 线消息、RecoveryBoundary、告警 `targetCommitted` 或通知动作。

## 2026-10-12 告警恢复快照与输入游标映射

[边界契约](alarm/v1/boundary.md)、`forward/v1/alarm-recovery-anchor.schema.json` 与 `alarm-recovery-anchor-ack.schema.json` 登记单独协商的 `alarmRecoveryAnchorV1` 能力。仅全 IEC104 纳管快照声明；同一捕获顺序冻结点值快照并读取 SQLite 持久 SOE 游标，SCADA 在当前认证会话中匹配快照摘要及身份后异步持久，再返回精确 ACK。ACK 只确认边界可恢复，不清理 SOE 或提升消费者确认等级。覆盖固定 `soeOnly`，普通值/品质/延时输入和设备历史的完整性未证明。

`GET /api/v1/alarms/anchors` 在读前和返回前按同一 `alarm.read` 绑定的点范围授权，按点索引返回快照证据、原规则指纹及各自输入/消费水位。`pending/covered/gap` 与 `complete=false` 分开表达，不将输入入库当作告警完成。原始 `RecoveryBoundary` v1 及点流续传语义不变。

`package/v1/alarm-recovery-anchor.schema.json` 对应仅 FullBackup 的 `alarm.recoveryAnchors`，普通导入/克隆丢弃，备份解码始终陈旧，不能恢复会话或当前活动执行。v23 同步MySQL 父表和点索引迁移；实现及实际验证见 [恢复边界记录](../docs/verification/SCADA告警恢复边界验证记录.md)。隔离状态安装、全输入覆盖和 `targetCommitted` 仍待后续。

[双边界核对契约](alarm/v1/anchor-replay.md) 与 [响应 schema](alarm/v1/anchor-replay.schema.json) 登记按点只读 `GET /api/v1/alarms/anchor-replay`。从起始原快照重算两个同捕获/事件流/原修订边界之间的 SOE，核对终点原快照；实例可随 TLS 重连变化。返回原规则、候选证据、稳定隔离转换与缺口，始终 `soeOnly / complete=false / installable=false`；同一 `alarm.read` 绑定在查询前、返回前核验，不推进消费者或改写当前确认。复用 v23 归档和原输入，没有新增持久实体，限额及实测见 [双边界隔离核对记录](../docs/verification/SCADA双边界隔离核对验证记录.md)。

## 2026-10-12 同步后告警检查点与核对 v2

[核对 v2](alarm/v2/anchor-replay.md) 与 [响应 schema](alarm/v2/anchor-replay.schema.json) 增加 `GET /api/v2/alarms/anchor-replay`，v1 保持原响应。告警 FIFO 提交同步边界后冻结状态，仓储核验原完整点证据、规则、当前行版本及检查点字节，原子归档 anchor、点索引和规则检查点；旧边界缺少记录时不补配最新状态。

统一身份 Cookie 路径扩为 `/api` 覆盖 v1/v2，安全属性保留；登录和成功 `auth/me` 清除旧 `/api/v1` 路径并设置新 Cookie，退出/无效会话清两路径。重复同名 Cookie 仍拒绝，每个版本逐次核验服务端授权。JSON 身份载荷版本与字段保持。

[检查点 schema](alarm/v1/recovery-checkpoint.schema.json) 及 [包记录](package/v1/alarm-recovery-checkpoint.schema.json) 对应 v24 和仅 FullBackup 的 `alarm.recoveryCheckpoints`。完整发生、确认及 pending 为 `postBoundary` 原证据：新同步会清除旧计时并可能按快照原接收时标重新播种，不能声称断线计时连续。备份保留原证据，普通导入/克隆验证后丢弃；不能进入实时恢复资格。

v2 支持用原 active 状态播种零延时回差，保留原发生与确认，并列起止冻结状态和候选摘要；延时、缺失检查点及输入缺口明确显示。同一真实发生的确认变化独立报告，核对不重放确认操作。所有结果继续 `soeOnly / complete=false / installable=false`，不写当前状态或消费者，不触发通知/动作。实际验证与未关闭范围见 [边界检查点记录](../docs/verification/SCADA告警边界检查点验证记录.md)。

## 2026-10-13 告警显示筛选与保留转换查询

[历史查询契约](alarm/v1/history.md) 及 [查询](alarm/v1/history-query.schema.json)/[响应](alarm/v1/history-response.schema.json) 登记独立 `GET /api/v1/alarms/history`：按稳定逻辑点跨原已发布修订/规则检索真实激活、恢复及确认。明确选择处理时间或原输入接收时间，可限定原修订、规则和转换类型；逐次核验同一 `alarm.read` 绑定与点范围，保留完整原规则和三种时标，不依赖当前活动修订。

分页按不可变 ordinal 有界扫描，公开扫描计数只涉及授权点；过滤后的空页可有继续游标，不提供总数或跨页快照声明。v25 只增加 MySQL 工程/ordinal 索引，不改变原转换格式或 FullBackup 参与器。当前状态提供活动、确认、判定三条件显示筛选，非同步视为不确定，未确认包含正常无发生记录。实现、预算和实测见 [查询筛选记录](../docs/verification/SCADA告警查询筛选验证记录.md)。

## 2026-10-12 通道点表与历史入口

[运行数据浏览契约](http/v1/runtime-data-browser.md)、[目录查询](http/v1/runtime-catalog-query.schema.json)与[目录响应](http/v1/runtime-catalog-response.schema.json)登记目的授权的工程、已发布通道与逻辑点目录，历史用途包含旧点及元数据缺失标识。运行用户无需草稿编辑权限；名称、来源、游标和搜索均按同一角色绑定的点范围过滤，返回前重核。

[点集查询](http/v1/realtime-point-set-query.schema.json)、[响应](http/v1/realtime-point-set-response.schema.json)与[订阅](http/v1/realtime-point-set-subscription.schema.json)新增 GET `/api/v1/realtime/points/set` 和 WS `/api/v1/realtime/points/set/subscribe`，每页最多 32 个跨节点引用、一个连接。旧单点接口不变。实时只读内存分区，撤权影响整组存量连接，慢客户端明确重同步；历史沿用已有持久查询接口，不依赖实时连接。职责、Web 流程与验证边界见[接口说明](../docs/interfaces/运行点表与历史入口.md)。没有新增持久实体或数据库 schema，不增加设备控制能力。

## 身份管理与审计增量（2026-10-13）

用户创建/停用、角色权限与作用范围、系统主体登记、持久身份审计查询及有界 CSV 导出使用 [iam-administration v1](http/v1/iam-administration.md) 与 query/request/response schema。管理写入事务绑定审计、CAS 和授权版本；不强制首次改密。工程包新增目录关系、系统主体和完整备份审计记录参与器；普通导入禁用并清除系统信任绑定，登录会话不可恢复。

## 中心转发配置增量（2026-10-13）

[中心转发 v1](project/forwarding/v1/README.md) 登记目标连接、稳定源点映射、输出地址与发送策略，以及草稿/已发布读取、双 CAS 保存、原操作查证和专用只读源点查询。新增 `forwarding.read`，写入复用 `forwarding.edit`；工作区入口与工程范围由同一绑定同时满足，返回前和提交前重核授权。浏览器不直连纳管节点管理 API，保存不修改 activeRevision。

类型化配置投影为 Framework 原生输出与映射规则，高级工件保存和发布再次核对中心权威。v28 MySQL 迁移与记录级包参与器同步，配置导入禁用并清节点，操作只作备份证据；完整工程包任务仍未完成。实际协议能力、资源预算和结果未知语义见 [接口说明](../docs/interfaces/中心转发配置接口.md)。

## 2026-10-13 控制与运行操作首切片

[控制 v1](control/v1/README.md) 登记工程目标双 CAS/保存查证、已发布目标、命令申请/逐条读取、不同身份审批和发送前取消，以及认证 TLS 的模拟执行请求/回执。新增 `control.read` / `control.edit`；既有 request/approve/cancel 独立授权。默认关闭，发送前持久意图/双方最新授权，Forward 最终期限/版本/来源代次校验，不以普通点 Publish 执行控制。未知不重发，同来源绑定未知不自动解锁；备份命令归档不可执行。

2026-11-20：[控制 v2 配置基础](control/v2/README.md) 增加类型化动作/反馈条件、精确值映射、设备分页、局部草稿修改及紧凑回执契约。场景仅有内部冻结领域模型；协议执行、持久场景和正式设备面板尚未实现，`deviceOperations=false`，旧 v1 禁止降级执行新版目标。按用户要求暂缓其余实施，范围见[接口说明](../docs/interfaces/辅控通用设备操作接口.md)。

本轮真实范围及未交付现场协议、上级控制、互锁与反馈等边界见[实施记录](../docs/verification/SCADA控制与运行操作实施记录.md)和[接口](../docs/interfaces/控制与运行操作.md)。不将模拟回执或记录级包参与器声明为现场控制/完整备份。

## 2026-10-13 历史读取授权修复

历史单点/事件及两种趋势现统一采用[历史读取授权边界](http/v1/history-query-authorization.md)：从受理起有界计入认证、读库和最终重授权，按当前时间核验会话和同绑定点范围；空结果、游标和存储/缩减错误不沿用旧授权。失效/过期返回 401，活动会话失权 403，认证不可用/超时/过旧返回 503。成功 JSON 及历史语义仍沿现有 v1 schema，无新增权限或持久实体。

## 2026-10-13 单点诊断首切片

[诊断 v1](diagnostics/v1/README.md) 登记 `GET /api/v1/diagnostics/point`，从中心已发布目录与认证点分区只读核对单点来源。`diagnostics.read` 与 `workspace.diagnostics.enter` 必须由同一条角色绑定同时覆盖目标点，读取后及基线检查后重授权；不含实际点值或其他点。中心修订、连接期望、Hello 声明和点快照修订分别呈现，失联保留陈旧且版本/身份差异不标当前。没有新增持久实体、迁移或工程包记录；接口及完整诊断缺口见[说明](../docs/interfaces/单点来源与版本诊断.md)。

## 2026-10-13 实际宿主能力协商修复

[能力协商 v1](forward/v1/capability-negotiation.md) 补明确现有可选能力仅取节点声明与
中心实际装配集合的交集；缺少告警持久器不接受恢复锚点，默认关闭控制不接受
模拟控制。双方准备前核验必需扩展已经协商，非空扩展含双方协商标记。线字段、
版本与 ACK 等级不变，未新增实体/用户动作。真实 600 条 SOE 恢复及生产装配验证
见[修复记录](../docs/verification/SCADA恢复能力协商修复与验证记录.md)。

## 2026-10-15 当前工程初始化、点表导入与自动组态

2026-10-16 已发布配置只读浏览：`GET /api/v1/engineering/published/page` 在既有同条工程配置权限下分页读取当前发布修订的通道、点位输入与设备目录；无草稿/配置写入。节点实际状态恒为未核验，旧修订409，返回前重新授权，响应至多4MiB。见[工程契约](project/engineering/v1/README.md#已发布配置分页2026-11-02)及分页响应 schema。

[工程配置 v1](project/engineering/v1/README.md) 登记保留工程的首次初始化、多来源/多文件输入、只读检查、原子生成和提交查证。正式 SCADA Web 使用这些中心接口，原型的浏览器存储与模拟启用不参与正式流程。新增 schema 33 的 `project.engineeringSetups` / `project.engineeringOperations` 参与器，完整工程保留输入附件、映射和生成基线，完整备份另保留不可执行的操作凭证；备份生产注册共 35 项，旧 source 30/31/32 保持原参与器范围。

实际首范围为 UTF-8 CSV/TSV、XLSX 与 IEC104 三种已有点类型；CAD 为可选 ASCII DXF 原始附件，转换与定位仍使用既有编辑器。生成不连接装置、不改变 activeRevision；启用沿既有授权发布。接口、预算、权限和验证记录见[实施说明](../docs/interfaces/工程初始化与自动组态接口.md)。

2026-10-16 DWG 工程输入增量：原件新增 `dwg` 格式，授权临时转换 `POST /api/v1/engineering/cad-convert` 保留版本、摘要与同条工程导入复合授权，不改变 activeRevision。隔离宿主、预算、错误码与依赖配置见 [DWG 转换](project/engineering/v1/DWG转换.md)。


2026-10-17 辅控资料建模：正式三步向导接入工程输入、计划及原子生成，新增可选auxiliaryDraft、PDF原件和同会话有界临时分块上传；schema34扩展输入字段容量，生产参与器仍35项。只生成未发布结构，缺少地址时保留未绑定槽，PDF只按实际证据生成参考平面和唯一文字锚点。见[契约与部署预算](project/engineering/v1/辅控资料建模.md)。

2026-10-18：告警新增[显式整数上下限规则 v2](alarm/v2/整数上下限规则.md)，原浮点规则语义不变；嵌套版本、升级约束与精度边界见该契约。

2026-10-18：新增[告警分级与处置提示 v3](alarm/v3/分级与处置提示.md)。等级、纯文本提示随规则版本保存，旧规则保持未分级；历史、恢复和工程包嵌套规则接受 v1/v2/v3。

2026-10-18：新增[历史告警单扫描页导出](alarm/v1/history-export.md)，使用现有 `alarm.export` 权限并要求与 `alarm.read` 在同一条目标范围绑定上成立。单次读取和回传前重新核验，不提供全量或跨页一致快照。

2026-10-18：新增[当前发生搁置](alarm/v1/shelving.md)；同条 `alarm.shelve` 点范围授权、CAS 和共享审计，状态读取派生期限有效性。站内提示见[接口说明](../docs/interfaces/告警搁置与站内提示.md)。

2026-10-18：控制目标集新增可选[手动场景配置及逐步申请](control/v1/scenes.md)，复用逐设备授权、审批、持久命令和模拟执行链路；普通导入同时停用场景。自动触发增量见[自动场景接口](../docs/interfaces/指定设备自动场景联动.md)；现场协议执行仍未装配。

控制目标 v1 新增可选[设备控制许可条件](control/v1/permissives.md)，配置/命令/工程包共用目标定义；模拟执行边界不变。

2026-10-18 后续增量：控制新增[独立反馈 v1](control/v1/feedback.md)，仅模拟反馈条件核验。

2026-10-23 第二批首切片：新增[人工协议独立反馈](control/v1/protocol-feedback.md)，controlProtocolFeedbackV1与原协议/上下文能力共同协商；目标能力envelope3，原feedback载荷与消息版本保持。协议回执后等待新实时反馈，匹配原因按模拟/协议严格区分，不生成物理动作证明。默认控制关闭，自动主体/协议场景/设定值仍拒绝；见[接口](../docs/interfaces/协议控制独立反馈.md)。

2026-10-23 第二批后续：在既有协议/上下文/独立反馈能力之上，新增`controlProtocolSceneV1`有限场景、`controlAutomaticProtocolV1`显式自动主体、`controlProtocolJournalQueryV1`只读原日志查证及`controlProtocolReleaseV1`双人核查解除。中心`control.automaticProtocolEnabled/protocolReleaseEnabled`与Forward额外CLI开关默认false，不能由工程或浏览器开启；依赖原enabled/protocolEnabled及已认证纳管，见[能力及开关](forward/v1/capability-negotiation.md)。[查证/解除消息](forward/v1/protocol-control-recovery.schema.json)沿原中心控制链路：两个查证GET严格只读，审批每轮120秒且发送前重新核权，节点短grant至多2秒；失联或提交未知继续封锁，按原releaseId和新review核对后收口。解除不改原result_unknown、不重发或续跑原场景，导入/恢复记录仅归档。该软件能力与隔离模拟证据不关闭现场、Windows、国产数据库真实适配或完整恢复验收。

2026-10-18 增量：新增 Forward 内部[协议控制日志 v1](forward/control/v1/protocol-journal.md)，尚未开放网络执行能力。

2026-10-18 增量：Forward 新增内部[协议执行器契约](forward/control/v1/executor.md)，串接持久日志与 Framework，但未开放网络控制消息。

2026-10-18 第三批增量：设备目录增加可选[辅控专用监视 v1](equipment/v1/auxiliary-monitoring.md)，承载消防/安防拓扑、视频巡视关联和专业角色。使用原设备API及工程包，外部平台和专用操作尚未接入。

2026-10-18：新增[协议控制分阶段授权契约](control/v1/protocol-authorization.schema.json)。当前实现内部中心授权状态机与 Forward 回应关联器，产品 TLS 路由与协议执行能力尚未开放；见[接口边界](../docs/interfaces/协议控制分阶段授权.md)。

2026-10-19：新增[告警历史快照导出 v2](alarm/v2/history-export.md)，同一数据库只读一致性快照完成授权点查询的全部扫描，空页续扫、逐页撤权检查、超预算整次拒绝；v1 单页协议保留。

2026-10-19：新增[专用心跳点超时规则 v4](alarm/v4/heartbeat.md)，只有可信实时周期输入启动，超时保留原点证据，来源失效撤销计时，补发不推算历史无输入，定时和心跳转换不触发设备动作。

2026-10-19：新增[同点数值复合条件 v5](alarm/v5/compound.md)，2～8项同类型上下限支持ALL/ANY，各项保留回差；历史/恢复嵌套规则契约同步。复用同点授权、草稿发布和包参与器，不包含跨点组合或条件抑制。

2026-10-19：新增[MMS告警来源约束](alarm/mms-source.md)，复用既有规则载荷，当前高级工件来源校验、告警引用保护及首范围类型检查同步；没有新增协议字段或实体。

2026-10-19：新增[规则检修抑制v2](alarm/v2/maintenance.md)与 `POST /api/v2/alarms/shelve`，复用alarm.shelve授权和状态/审计事务，带原因/有效期；检查点v3与原v1/v2兼容，跨发生抑制并在告警联动发送前复核。

2026-10-19：MMS来源扩展Measurement/Integer模拟量与整数告警，沿用既有int64载荷和规则schema，无新增字段；见[MMS来源约束](alarm/mms-source.md)。

2026-10-20：告警当前状态记录可选[nodeConnection](alarm/node-connection.md)，严格嵌套[schema](alarm/node-connection.schema.json)，提供中心认证节点会话观测；不新增告警发生/历史/控制或持久化格式。

- [节点连接观测持久日志](alarm/connection-journal.md)：复用共享审计事件与完整备份参与器，明确连接代次、中心观测、队列及缺口语义，不等同离线告警状态机。

2026-10-20：新增内部[封存恢复源重开与重新规划](package/v2/stored-recovery-source.md)，从当前 Isolated/Sealed SQL 代次独立认证原始载荷，不依赖已清理的上传或来源密钥；计划绑定当前代次、目标和授权，仍无业务安装或激活资格。隔离单记录预算与捕获对齐为192MiB、每块1MiB，SQL约束通过新增v35迁移扩展，旧迁移及旧封存AAD保持不变；验证范围见[专项记录](../docs/verification/封存恢复源重开与大记录验证-2026-10-20.md)。

2026-10-20：新增[恢复来源跨记录一致性](package/v2/recovery-relations.md)，共用来源投影器核对派生历史与原始事件完整内容、检查点实际所属边界/规则/点证据及对应SQL自然键；临时摘要索引有界，错误来源整次拒绝。无新包字段/实体/动作，既有恢复安装与激活门槛保留；见[接口](../docs/interfaces/恢复来源跨记录一致性.md)与[验证记录](../docs/verification/恢复来源跨记录一致性验证-2026-10-20.md)。

2026-10-20：新增[MySQL恢复排他存储事务](package/v2/recovery-storage-transaction.md)，45表WRITE锁、共享迁移排他锁、同连接最终门禁、回滚和提交结果未知处理。SQL适配器私有原语，无业务安装/HTTP或激活资格；见[接口](../docs/interfaces/MySQL恢复排他存储事务.md)与[实库记录](../docs/verification/恢复排他存储事务验证-2026-10-20.md)。

2026-10-20：新增[恢复持锁授权与目标目录](package/v2/recovery-locked-context.md)，同连接当前人类会话及固定grant、原截止/取消钉住、完整native目录盘点与25个固定查询别名登记；无HTTP/DDL/包格式变化，执行资格保持false，见[接口](../docs/interfaces/恢复持锁授权与目标盘点.md)和[实库记录](../docs/verification/恢复持锁上下文验证-2026-10-20.md)。

2026-10-21：新增[恢复持锁源重验](package/v2/recovery-locked-source.md)，同一排他连接重新认证Sealed源/Isolated任务、密文和typed关系并比较当前目标与原计划；逐块查询结束后复核当前授权/密钥，失败回滚，成功仍无安装/激活资格。见[接口](../docs/interfaces/恢复持锁源与计划复核.md)及[验证](../docs/verification/恢复持锁源重验验证-2026-10-21.md)。

2026-10-21：新增[恢复应用停机门禁](package/v2/recovery-runtime-maintenance.md)：真实Application关闭入口/等待现有工作线程并汇总排空缺口，生命周期/截止/数据库定位门禁与当前SQL授权绑定维护事务，争用原身份实例租约；原对象永久禁止重启。无新HTTP/DDL或执行资格，跨进程/部署维护证明仍保留，见[接口](../docs/interfaces/恢复应用停机门禁.md)及[验证](../docs/verification/恢复应用停机门禁验证-2026-10-21.md)。

2026-10-21：新增[工程/修订类型化写入验证](package/v2/recovery-project-installation.md)：完整认证封存源与原计划后，在维护事务内将新工程写为待启用、按依赖写入修订并读回核对，随后强制回滚；相同目标只读保留，冲突拒绝。当前仅验证35项参与器中的2项，无部分工程提交或用户入口，执行/登记/激活资格仍false，见[接口](../docs/interfaces/恢复工程骨架类型化写入验证.md)与[验证](../docs/verification/恢复工程骨架写入验证-2026-10-21.md)。

2026-10-21：新增[恢复通道与逻辑点写入验证](package/v2/recovery-acquisition-installation.md)，在原维护事务内增加通道、点及来源绑定决策核对，保留协议参数/历史策略及跨修订稳定ID，禁止补写已有修订；当前共4项参与器进行实际SQL读回及强制回滚，无提交/激活资格。见[接口](../docs/interfaces/恢复通道与逻辑点类型化写入验证.md)及[验证](../docs/verification/恢复通道与逻辑点写入验证-2026-10-21.md)。

2026-10-21：新增[恢复配置文档写入验证](package/v2/recovery-configuration-installation.md)，设备目录、画面、工程输入和转发配置增加至8项共同类型化预检/写入/读回；根及嵌入决策一致，设备/画面/转发引用在INSERT前核对。全部成功也强制回滚，无正式提交/激活资格；见[接口](../docs/interfaces/恢复配置文档类型化写入验证.md)及[验证](../docs/verification/恢复配置文档写入验证-2026-10-21.md)。

2026-10-21：新增[恢复告警规则写入验证](package/v2/recovery-alarm-rule-installation.md)，累计9项；原维护事务在全部INSERT前核对规则决策、来源语义和容量，保留条件/版本并逐条读回。成功仍强制回滚，无告警运行或恢复完成资格；见[接口](../docs/interfaces/恢复告警规则类型化写入验证.md)及[本轮验证](../docs/verification/恢复告警规则写入验证-2026-10-21.md)。

2026-10-21：新增[恢复控制目标配置写入验证](package/v2/recovery-control-target-installation.md)，累计10项；核对根/子决策、父版本、设备/许可/反馈/协议与场景来源，并以只读系统主体证据校验自动条件。目标集写入读回，所有成功也强制回滚，不恢复主体信任或执行控制；见[接口](../docs/interfaces/恢复控制目标配置类型化写入验证.md)及[验证](../docs/verification/恢复控制目标配置写入验证-2026-10-21.md)。

2026-10-21：新增[恢复控制历史写入验证](package/v2/recovery-control-history-installation.md)，增加命令及目标保存凭证，累计12项临时写入/读回。原包络重算数据集摘要，双唯一键检查，命令强制归档，凭证保留历史版本；既有工程缺项不补写，成功也回滚。来源命名空间与全部执行/登记/激活阻断保持，见[接口](../docs/interfaces/恢复控制历史类型化写入验证.md)和[验证](../docs/verification/恢复控制历史写入验证-2026-10-21.md)。

2026-10-21：新增[节点连接中断告警 v6](alarm/v6/node-connection.md)，以独立中心认证会话证据复用既有规则/状态/转换和工程包；点位只作授权锚点，null点不造遥信/品质。管理原因和重启缺口不补造事件，双时钟延时、确认/恢复分离，不触发设备动作。接口及验证见[说明](../docs/interfaces/节点连接中断告警.md)。

2026-10-21 条件抑制增量：[alarm/v7](alarm/v7/conditional-inhibition.md) 将同节点已发布规则的条件引用纳入原规则指纹/草稿/工程包；真实状态不变，来源未知或待消费时阻断提醒与告警触发的自动动作，同批变化和发送前许可逐次核验。接口与范围见[自动条件抑制](../docs/interfaces/告警规则自动条件抑制.md)，无新实体/DDL或设备执行路径。

2026-10-21 跨点组合增量：[alarm/v8](alarm/v8/cross-point.md) 定义同节点2～8条普通规则的ALL/ANY组合与独立证据；至少两个实际逻辑点，主点仅为首项查询锚点，received历史按实际触发来源时间。类型/回差/延时沿叶规则，坏质量或待决状态传播不确定。全部来源按同条绑定授权，原包参与器/克隆/完整备份同步；不接自动设备动作，不宣称完整离线重建。接口见[同节点跨点组合告警](../docs/interfaces/同节点跨点组合告警.md)。

2026-10-21：设备目录增加[内置模板版本与迁移](equipment/v1/card-template-lifecycle.md)，原15类v1冻结，显式v2采用稳定角色/槽ID及极性。原目录授权/双CAS/发布/包参与器复用，克隆与来源目录引用同步；自定义模板库和策略自动迁移仍待实施。

2026-10-21：新增[通道当前状态观测](forward/v1/channel-state.md)与[Web投影](alarm/channel-state.schema.json)。channelStateV1经原认证TLS协商，中心限时探测绑定requestId、会话和已发布来源，原Framework统计读取，不增加采集。超时/过期/版本变化显示未知，无新持久实体、控制路径或通道离线告警声明。

2026-10-22：新增[采集通道连接中断规则v9](alarm/v9/channel-connection.md)，复用既有规则/运行/转换/审计与工程包参与器。证据v2保留原受挑战的通道证明；明确断开才计时，未知/停止/过期取消延时，确认独立保留。连续单调窗口及原生MySQL提交前复核阻止过期间隙触发，不进入设备自动动作，详见[接口](../docs/interfaces/采集通道连接中断告警.md)。

2026-10-22：增加[模板角色策略配置工作流](equipment/v1/template-policy-workflow.md)，复用原告警/点表API逐条预览确认，稳定模板/槽/来源与显式极性、同版本重读、双CAS及最小未知结果引用；不新增持久实体或自动发布/多条原子迁移。接口及边界见[说明](../docs/interfaces/模板角色告警与历史策略配置.md)。

2026-10-23：增加[同模板角色策略复用](equipment/v1/template-policy-reuse.md)，同工程/草稿、同模板版本角色之间逐条生成独立目标策略；双方当前来源/版本复核，布尔极性按目标明确转换，新建与替换分开，未知结果只查原目标。沿原rule.edit/point.edit、API和实体，不新增持久继承关系或自动发布，见[接口](../docs/interfaces/同模板角色策略复用.md)。

2026-10-23：新增[模板角色策略批量分发](equipment/v1/template-policy-distribution.md)，同模板角色的单条策略向1～10台目标预检/确认后逐项提交，按已知本批回执推进版本，首错停止、成功保留、未知只查原目标且不续跑。沿原API/权限/CAS与实体，无服务端批次或原子提交声明，见[接口](../docs/interfaces/模板角色策略批量分发.md)。

2026-10-23 累计量只读输入：工程 counter 点接受 IEC104 TI15/TI37，复用整数值、独立 BCR 原始品质、双时标及 realtime 历史。无新增 HTTP/实体/迁移；TI16 部分源时标维持拒绝。见[契约](forward/v1/iec104-counter.md)与[接口及边界](../docs/interfaces/IEC104累计量点表与历史接入.md)。


2026-11-01 运行点位目录增量：`historyRecording` 可选字段为 `unknown|disabled|realtime|events`，表示当前发布配置中的历史策略来源；缺省为 unknown。与 `historySources`（已留存记录来源）分开，不证明写入健康或当前时间窗有记录。沿既有点位目录读取权限与范围返回。

2026-11-02：发布来源响应新增可选 `nodeOnline` 连接提示，正式页面离线时停止进入最终确认；非授权或生效证明，派发继续实时复核。见[发布来源查询](../docs/interfaces/发布来源查询.md)。

2026-11-02 已发布配置新增有界分页 `GET /api/v1/engineering/published/page`：10万点目录预算、每页最多100点、通道/设备/文字筛选、修订固定和同条角色绑定授权。旧整体快照保持兼容；无配置写入或采集转发容量扩张。见[分页契约](project/engineering/v1/README.md#已发布配置分页2026-11-02)。

2026-11-03 集控候选审阅扩展见 [review v1](project/engineering/v1/review.md)：持久处理决定、主归属预检及变更计划复用schema49任务/行；预检不授予生成或发布。

集控运行报表首版契约：[report/v1](report/v1/README.md)，包括有界选点、持久任务、结果分页、Excel和打印授权。

2026-11-19 辅控共用采集衔接：新增可选 [部分首值显示](forward/v1/point-display-subset.md) 和授权 [实时点组摘要](equipment/v1/realtime-group-summary.md)；设备绑定、留史选择复用现有实体与接口，见[衔接说明](../docs/interfaces/辅控共用采集衔接.md)。

2026-11-19 辅控故障隔离续作：统一提交屏障与完整目录单调恢复见 [缺失来源恢复证据](alarm/v9/missing-mono.md)；配置应用独立证明和数据摘要见 [发布证明 v2](project/publication/v2/batches.md#按点隔离的配置证明独立-proof-schemaversion-2)。能力尚未生产广告，实测与未完成项见[接口](../docs/interfaces/辅控按点故障隔离.md)。
