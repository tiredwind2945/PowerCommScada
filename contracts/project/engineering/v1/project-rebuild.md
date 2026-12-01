# 工程重建

本机辅控实例可停运并清除当前工程配置，随后以待启用工程进入建站向导。工程标识、安装业务、账号、凭据、历史与审计保留。旧修订的历史凭证仅用于原记录的核验和授权。

## 请求

`POST /api/v1/engineering/project-rebuild` 使用当前会话、同源校验和 CSRF 校验。调用者须具备当前工程的部署管理权限。请求字段如下。

| 字段 | 约束 |
| --- | --- |
| `schemaVersion` | 字符串 `"1"` |
| `projectId` | 当前工程稳定标识 |
| `operationId` | 客户端生成的操作标识 |
| `expectedProjectRowVersion` | 工程目录返回的版本，使用十进制字符串 |
| `expectedActiveRevisionId` | 工程目录当前发布修订，未发布时为 `null` |
| `confirmation` | 字符串 `"重建工程"` |

受理后返回 202。调用者用 `GET /api/v1/engineering/project-rebuild?projectId=…&operationId=…` 核对原操作。仅提供工程标识时读取最新回执，当前无回执时返回 `idle`。响应包含 `schemaVersion`、`projectId`、`operationId`、`status` 和 `code`。操作状态值为 `accepted`、`rebuilding`、`completed` 或 `failed`。服务恢复且原操作完成后，应用重新读取工程上下文并打开建站向导。

重建要求实例管理器能够停止全部相关采集和平台进程。任务仍在执行、现有命令结果待核验、工程基线变化或存在实例外管理节点时，操作须拒绝或暂停。失败时保留原操作状态；客户端查询原操作的结果。

## 本机采集转发

`POST /api/forward-local/v1/rebuild` 使用本机管理员会话、同源校验和 CSRF 校验。请求包含数值 `schemaVersion: 1`、UUID `operationId`、当前配置代次字符串 `expectedGeneration` 和确认词 `confirmation: "重建工程"`。

空配置及旧草稿清理在同一事务中提交，生成新的配置代次。使用原 `operationId` 作为 `draftId` 查询 `GET /api/forward-local/v1/draft`。回执保存已发布状态、基础代次、结果代次和配置摘要。客户端核对原回执，再通过 `configuration` 和 `status` 核对空配置及实际代次，完成后返回采集配置起点。
