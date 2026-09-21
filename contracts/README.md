# contracts

跨进程与前后端契约的唯一来源（需求文档 §18）。契约先冻结、再实现：任何接口载荷字段的增删都先改本目录，再改 `server/` 与 `web/`，最后同步 `docs/interfaces`。

## 目录约定

```text
contracts/
├── http/
│   └── v1/         人机 API（/api/v1）的请求与响应 schema
└── forward/        SCADA 与 Forward 之间的内部协议契约（尚未冻结）
```

版本以路径或 `schemaVersion` 字段表达。破坏性变更升版本，兼容性变更走新增可选字段。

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

需求文档 §C2 建议的错误码（`AUTH_REQUIRED`、`ACCESS_DENIED`、`REVISION_CONFLICT`、`NODE_OFFLINE`、`COMMAND_RESULT_UNKNOWN` 等）在对应模块落地时补充，届时必须在实现前先登记到本文件。

## 已冻结契约

| 契约 | 文件 | 实现 | 契约测试 |
| --- | --- | --- | --- |
| health 响应 | `http/v1/health.schema.json` | `server/app`（`HealthService`） | `tests/unit/test_healthservice.cpp` |
| 通用错误载荷 | `http/v1/error.schema.json` | `server/transport`（基础字段；可重试与字段错误待业务路由使用） | 基础字段由 HTTP 集成测试覆盖 |
| 登录请求 | `http/v1/auth-login-request.schema.json` | 待实现；当前仅冻结请求边界 | 待身份 API 增量 |
| 登录成功与当前会话 | `http/v1/auth-session.schema.json` | 工作区/授权纯领域判定已实现，HTTP/会话存储待实现 | `tests/unit/test_authorization.cpp` |

## 待冻结（阻塞后续增量）

- `POST /auth/logout` 的响应与 Cookie 失效行为，以及认证失败/锁定/密码到期的公开错误语义。
- 会话存储、Cookie 属性、密码哈希库和可配置期限（阻塞真实登录 API，不阻塞纯授权判定）。
- 与 Forward 的内部协议首条握手与 `PointUpdateBatch` / `EventBatch` 结构（阻塞 `server/integration/forward`）。

## v1.1 需求修订的契约约束（待形成 schema）

下表是后续接口冻结必须满足的语义，不表示接口已经实现或线格式已经冻结。除 health 外，不新增已交付能力声明；对应流程见 [接口行为与状态边界](../docs/interfaces/接口行为与状态边界.md)。

| 契约 | 必须表达的语义 | 冻结门槛 |
| --- | --- | --- |
| 导入提交与激活 | `POST /imports/{id}/commit` 只登记已校验、待启用版本，不改变当前运行版本；`POST /projects/{p}/activation-jobs` 单独授权，绑定目标版本及当前版本条件，完成环境绑定后进入发布流程；普通发布路由或重启不能绕过待启用约束 | W7a 工程包基础契约 |
| 事件与恢复 | 事件标识、来源代次、流内顺序、原始配置版本、实时/补发来源、缺口范围及恢复边界；快照不能证明离线期间未发生变化 | D3 数据契约 |
| 持久确认 | 明确 DataAck 确认等级、去重记录与消费检查点的持久边界；确认收到不能充当告警/历史已完成 | D3 数据契约，W5 故障验证 |
| 外部系统控制 | 与 Forward 机器身份分离的系统主体、受信通道绑定、原始请求关联、受限角色范围、授权版本和命令幂等范围；不得信任上级自报管理员身份 | W5 控制契约 |
| 人工审批 | 审批绑定 commandId、目标、类型化参数摘要、配置版本、来源代次、发起者、审批者和期限；变化使审批失效，发送前重新授权 | W5 控制契约 |
| 新增动作/API | project.activate、iam.system.manage、alarm.export、event.export；审批沿用 control.approve，历史导出沿用 history.export。需求 C3 的激活、系统主体、审批和三类查询导出路由须形成 schema 和授权测试 | W2/W5/W7 对应增量 |
| 新增持久化对象 | 系统主体/信任绑定、主体角色范围、审批记录及处理检查点同步 Repository、三库迁移、包参与器和克隆引用重写；审批只恢复历史记录 | 各实体实现与 W7a |

以上字段语义在 schema 冻结时统一命名和编码，并携带 schemaVersion/protocolVersion。新增必需语义必须协商能力；不支持时拒绝对应功能，不把旧消息缺省为已授权、实时数据或允许自动激活。
