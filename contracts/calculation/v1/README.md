# 中心计算点 v1

本契约定义工程修订内、服务器执行的无状态计算；不是任意脚本接口。配置和预览只修改草稿，运行只装载当前已发布版本。输出以 `projectId + pointId` 标识，来源为 `calculated`，不得同时配置现场采集来源，不伪造 node/channel/binding。

配置包含 `schemaVersion:1`、`projectId`、`revisionId`、`definitions`。每项包含 `pointId`、`valueType`（boolean/int64/float64）、`unit`、`maxSkewMillis`、`inputs`、`expression`。输入声明 pointId、nodeId（计算依赖为空串）、valueType、unit、maxAgeMillis。现场输入以认证分区为权威；同工程多节点由唯一中心执行者计算。

表达式为有界 JSON AST：常量 `{op:"constant",valueType,value}`，引用 `{op:"ref",pointId}`，其余 `{op,args}`。支持 add/subtract/multiply/divide、abs/min/max/clamp、equal/notEqual/less/lessEqual/greater/greaterEqual、and/or/not、if。int64 常量和结果使用十进制字符串，float64 必须有限；不隐式转换数值类型。divide 只接收 float64。溢出、除零和不可表达值返回计算错误，不返回正常零值。

add/subtract/比较/极值/分支要求单位一致；multiply 至多一侧有单位，divide 的除数无单位。输出单位必须与推导结果相同；不存在标签式单位换算。if 的未选择分支仍参与依赖、权限和品质闭包。

开发保护上限：每工程256输出、每式16个直接输入、128 AST节点/8层、计算依赖DAG最长16层、每输出传递依赖最多64点、配置2MiB。输入maxAgeMillis为显式正整数，maxSkewMillis为显式非负整数，均不超过一天。不承诺对应容量。

运行输入附带中心接纳单调位置、当前修订/源代次/流证据、原始值/品质与双时标。缺失、不同修订、非当前分区、过期或偏差超限使结果不可用；坏品质、test/substituted不被清除。结果源时标为空，单独保存calculatedAt和依赖证据。首快照仅建当前基线，补发不能成为实时派生输出或控制触发。

读取结果必须由同一条当前角色绑定覆盖结果及全部传递依赖。撤权、安全图变化和实例租约失效影响缓存、订阅和最终发送。计算不会自动获得控制/联动资格。

派生传输为独立协商能力；未具备Framework正式外部输入/失效门面和节点能力时拒绝含派生路由的发布，不降级删除字段。接纳回执不表示远端持久送达。失联或租约到期撤销待发旧好值，原始采集转发继续。

## 持久历史来源

计算历史使用同一 `/api/v1/history/points`、`points-export`、`aggregate`、`trends`，样本为上述原始 `sourceKind=calculated` 结果对象，包含 executionId/sequence、定义摘要、依赖、证据和 calculatedAt；不增加采集node/instance/stream/binding/channel/sourceGeneration。value=null保留计算失败，不能填零或false。计算与采集样本在同接收/计算时间排序时，采集先于计算，计算按executionId/sequence稳定排序。新计算游标只含seconds/nanos/sourceKind=calculated/executionId/sequence，续读参数为afterSeconds/afterNanos/afterSourceKind/afterExecutionId/afterSequence；旧采集游标和载荷保持原义。来源变更前的已保留历史仍可查询。

schema41新增calculated_history_samples，避免把中心伪装成采集节点或修改旧采集主键。结果/传递依赖必须由同条当前绑定共同覆盖；逐页和最终返回重验，历史证据中的依赖也受同一约束。历史保留配置的kind=history同时保护/清理采集和计算历史，冻结摘要、基线及retainedFrom语义一致；原始输入不删。计算历史仅纳入FullBackup，配置克隆不复制运行历史；旧包参与器范围不扩大。

HTTP：GET/PUT `/api/v1/calculations/draft`、GET `published/sources/operations/point`；POST `preview` 仅使用当前认证快照作无副作用预览，响应分别标明draftRevisionId及各结果input configRevision。WS `/api/v1/calculations/subscribe?projectId=...&pointId=...` 每次推送当前授权，最多32连接、每连接1MiB；慢端发ResyncRequired。wire dependencies不含结果自身；服务端授权仍将结果和全部依赖放在同条grant。

实时列表可使用 WS `/api/v1/calculations/points/subscribe`，查询参数仅含 `projectId` 及 URL 编码的 `pointIds` JSON 字符串数组，1～100 个唯一合法点 ID，原始查询上限 8192 字符。连接与原单点连接共享 32 个客户端上限和每连接 1 MiB 发送预算；不接受客户端消息。服务端一次读取会话，先检查所有输出点权限，再为每个已就绪结果按原规则核验完整依赖及入口权限，响应前复核授权与安全图；任一点失权整组拒绝。未就绪结果保留 `{pointId, point:null}`，不伪造当前值。

帧为 `{schemaVersion:1, messageType:"CalculatedPoints", states:{schemaVersion:1, projectId, points:[{pointId, point}]}}`。非空 `point` 是原计算结果去掉 `dependencies` 与 `evidence` 的列表摘要，其余字段和原类型语义不变；详情仍使用原单点接口读取完整证据。完整摘要响应上限 512 KiB；服务端以 100ms 窗口合并变化，每两秒复核授权，断连后客户端清除该组值并有界重连。此连接是按展示范围复用，不用于事件或历史记录。

派生输出持续以原已完成发布任务的initiatedBy重验当前账号及同条project.publish/point.read全闭包；不用退出前缓存会话续发。每500ms重载证明、1000ms过期，250ms续租。ScopeRuntime当前安全图/独占实例租约及最终发送栅栏缺一即停发；节点按1000ms单调租约撤销。被拒绝或失效的wire executionId不重开，本切片需重建认证会话或显式重启后重新建立当前值同步。
