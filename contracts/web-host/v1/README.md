# Web 宿主契约 v1

2026-11-15：固定业务现同时约束服务端能力装配、节点协商和 Web modules；未选择时只运行公共维护服务。首次选择持久化后重建装配，Web 等待 `runtimeReady`，不重复提交。下文早期“仅呈现”的说明由[业务运行契约](business-runtime.md)取代；权限与安装组件范围保持。

统一外壳的宿主由服务端组合根决定，不接收查询参数、请求头或浏览器存储选择宿主。契约主版本是字符串 `1`，与部署包、工程包、Forward 内部协议版本分开。

## GET /api/v1/web/host

公开、只读、no-store。响应包含 `schemaVersion: "1"`、`webContractVersion: "1"`、`hostKind: "forwardLocal" | "scada"`、`authKind: "bearerToken" | "sessionCookie"`、`serviceVersion`。不包含工程、用户、凭据、节点拓扑。宿主类型与编译的 Web registry 或契约主版本不匹配时停止装配，不降级到演示或另一宿主。

## GET /api/v1/web/business（SCADA）

公开、只读、no-store，无查询参数或正文。服务启动配置可由部署人员显式指定 `businessPresentation` 为 `forward`、`auxiliary` 或 `central`；响应为 `{"schemaVersion":"1","state":"fixed","business":"auxiliary","writable":false}`（业务值为配置值）。未指定时返回 `{"schemaVersion":"1","state":"unconfigured","business":null,"writable":false}`。配置类型或值不合法时启动失败，不静默回退；固定值限制工程快捷初始化、保存、检查和生成的业务类型，不改变安装场景、组件或授权。2026-11-02 增加可选 `businessSelection: {instanceId,directory}`，在部署方预置私有存储及有效实例 grant 后，首次登录可通过 `POST /api/v1/web/business` 固定业务；查询增加 version，未选择时 writable 为 true，固定后 false。操作结果未知只查询原 operationId。显式 businessPresentation 始终优先，默认未启用存储的服务仍只读。正文、授权与存储边界见 [首次选择契约](business-selection.md)。Forward 本地宿主仅支持采集转发，不提供本接口。

## GET /api/v1/web/context

Forward 复用现有 Bearer 管理鉴权，SCADA 复用当前 Cookie 会话。SCADA 可提供 `projectId`；提供时按当前会话重新校验该工程访问，不回显未授权工程。失败沿用宿主现有错误格式及 401/403。

响应包含 `schemaVersion: "1"`、`hostKind`、`configAuthority: "localForward" | "scadaProject"`、`workspaces: [{id,name,entryPath}]`、`modules: string[]`。SCADA 另含原身份接口的 `authzVersion`；Forward 不伪造用户或该版本。`modules` 是已装配且当前工作区可见的能力提示，不构成动作或数据范围授权。未知能力默认不可用。业务 API、下载与订阅仍逐次校验。

隔离试用时，部署可显式设置 `patrolUdpSimulation: {projectId, nodeId, remotePort?}`（端口默认 9300，允许 1–65535）：必须启用身份服务、HTTP 与受管 Forward 入口均监听 `127.0.0.1`，且节点证书登记包含该工程。只有当前会话有相应工程角色绑定及配置工作区时，SCADA context 才可选返回 `patrolUdpSimulation: {projectId, nodeId, remoteAddress: "127.0.0.1", remotePort}`；其值只提供受限本机模拟提示，并非写入或发布授权。浏览器只对同一工程及该节点生成候选映射；正式部署默认无此字段。模拟索引不是现场协议点号的证明，接收端存在或兼容性亦未由该字段证明。

该试用配置还可显式设置 `simulatedInputDeclared: true`（可选布尔值，默认 false）。这是部署方对该工程采集源用于模拟测试的声明，并非系统验证或实时数据质量标记；启用后对应授权 context 才包含同名字段，实时数据页仅在所选工程匹配时展示声明。切换工程、撤销授权或刷新上下文时按当前声明重新判断。

Forward 唯一工作区为 `{id:"forward",name:"采集转发",entryPath:"/"}`；管理服务仅在独立模式开放，纳管后不因中心失联开放本地写入。SCADA 工作区来自原工作区服务，零项显示无入口，单项直入，多项必须选择，不能由角色数、深链接或历史记录决定。

公共模块 ID：`acquisition`、`points`、`forwarding`、`configuration`、`communication`。Forward 专属能力：`localRuntime`、`localLogs`、`localQueues`、`localStorage`。SCADA 按已授权工作区装配 `monitoring`、`equipment`、`screens`、`alarms`、`history`、`control`、`identity`、`pointDiagnostics`；不能将这些名称解释为所有动作均已支持。

## 页面与状态边界

两宿主请求同源。SCADA 不接收节点本地管理地址、令牌或证书。Forward 编辑结果分为 `buffered` 和 `draftPersisted`；中心草稿写入保持修订及实体双 CAS。保存、检查、受理、发布、实际生效分开。结果未知只查询既有任务/操作，不盲目重发。原业务 DTO、稳定标识、高级扩展及版本令牌必须无损保留。

会话/工程/修订切换递增本地代次并取消旧请求、轮询与订阅，拒收迟到结果。退出清理内存凭据。菜单与能力提示不代替服务端授权。

## 静态资源契约 v1

每份资源生成 `web-build.json`：`schemaVersion: "1"`、`webContractVersion: "1"`、`hostKind`、`modules`、`documentRoutes`、`assets`（`url`、`mimeType`、`sha256`）。宿主按清单提供精确资源；未知文档/资源/API 均不作为 SPA 首页。Forward 不包含 SCADA 专属图、样式、模块或演示数据。SCADA 原生辅控渲染器是正式业务模块，不因来源目录名而当作演示删除。

统一Web开发包在部署清单v2的 `build.webHostContractVersion` 声明字符串 `1`，安装器据此核验Forward内层清单。该字段是增量兼容信息，不改变部署格式或工程包版本；无此声明的旧v2开发包仍按原边界处理。

## 2026-10-28 业务呈现选择（无新增线字段）

SCADA 登录页的业务选择为浏览器当前会话内的呈现意图，不加入登录请求，不选择 hostKind/configAuthority，不授予能力。采集转发呈现使用服务端 modules 的子集；辅控/集控复用现有工作区及已发布工程方案。零/单/多工作区仍以未经业务筛选的服务端 workspaces 数量决定。切换业务清理旧请求与视图，并先检查未保存和待核验任务；会话恢复不恢复业务或工作区选择。独立 Forward 仍只有本地工作区，不承接 SCADA 业务跳转。

系统信息首版：Scada documentRoutes 新增 `/system-info`。它复用当前账号已有的工程或诊断维护工作区，不新增可选工作区，不依赖活动工程修订。context 的 `systemInfoReadable` 布尔值由服务端当前授权计算，前端在授权刷新时比较该值；隐藏入口不代替 `/api/v1/system/*` 的逐次鉴权。详见[系统信息接口](../../http/v1/system-info.md)。
