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

## 待冻结（阻塞后续增量）

- `POST /auth/login` 与 `availableWorkspaces` 的响应形状（阻塞统一登录与工作区选择）。
- 权限键字典与 `authzVersion` 表达方式（阻塞 `server/identity`）。
- 通用错误载荷的完整字段集（`retryable`、字段级错误）。
- 与 Forward 的内部协议首条握手与 `PointUpdateBatch` / `EventBatch` 结构（阻塞 `server/integration/forward`）。
