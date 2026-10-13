# 单点来源与版本诊断 v1

`GET /api/v1/diagnostics/point?projectId=<稳定工程 ID>&pointId=<稳定逻辑点 ID>`。
查询必须恰好包含两个参数，不接受重复字段、请求体、客户端修订或节点身份。
查询见 [point-query.schema.json](point-query.schema.json)，响应见 [point-response.schema.json](point-response.schema.json)。

读取前和返回前，服务端重新加载当前会话；**同一条角色绑定**必须同时满足
`workspace.diagnostics.enter`、`diagnostics.read` 及该工程/点范围。不同角色的动作、
工作区和范围不能拼接。响应只含该点的已发布来源和诊断元数据，不含点值、设备地址、
凭据、其他点或节点全量统计；诊断读取不授予 `point.read` 或任何设备动作。

`published.revisionId` 来自中心工程当前已发布基线。节点 `expectedRevision` 是当前
认证连接 Welcome 中的工程期望版本，`reportedRevision` 是该连接 Hello 声明的版本，
`snapshot.configRevision` 是最近可信点快照的版本。它们分别呈现，连接声明不等于
查询此刻节点实际配置或物理设备反馈。返回前核对中心基线；查询期间换版返回 409。

只有唯一启用来源才读取相应节点观测；无来源、全禁用或多个启用来源明确报告。
失联可保留陈旧快照，新连接未装完整快照显示待同步。版本、工程/节点、绑定、通道、
来源代次和会话代次不一致均不得显示为当前。`current` 仅表示本次观测的同步状态，
不保证设备在线、数据每秒更新或可控制；品质、源时间与接收时间独立保留。
缺失源时间为 null，不用接收时间替代。64 位代次、序号和秒数使用十进制字符串。

查询使用至多 16 个在途任务、2 个工作线程、20 秒协作式响应预算、2 秒观测等待、64 个
配置来源和 128 KiB 响应上限。配置读取复用运行目录的一致快照、行数与数据库预算。
观测适配失败/超时返回不可用，不伪装为节点离线。每次返回即时读视图，无持续订阅。
响应与错误均 `Cache-Control: no-store`。

错误：400 `DIAGNOSTICS_QUERY_INVALID`；401 `AUTH_SESSION_INVALID`；403
`DIAGNOSTICS_ACCESS_DENIED`；404 `DIAGNOSTICS_POINT_NOT_FOUND`；409
`DIAGNOSTICS_BASELINE_CHANGED`；503 `DIAGNOSTICS_UNAVAILABLE` 或
`DIAGNOSTICS_BUDGET_EXCEEDED`。身份/任务池容量错误沿现有公共错误契约。
此接口不新增持久实体，不推进点/事件确认水位，不执行网络测试、控制或规则。
