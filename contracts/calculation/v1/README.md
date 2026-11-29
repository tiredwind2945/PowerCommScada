# 中心计算点 v1

本契约定义工程修订内、服务器执行的无状态计算；不是任意脚本接口。配置和预览只修改草稿，运行只装载当前已发布版本。输出以 `projectId + pointId` 标识，来源为 `calculated`，不得同时配置现场采集来源，不伪造 node/channel/binding。

配置包含 `schemaVersion:1`、`projectId`、`revisionId`、`definitions`。每项包含 `pointId`、`valueType`（boolean/int64/float64）、`unit`、`maxSkewMillis`、`inputs`、`expression`。输入声明 pointId、nodeId（计算依赖为空串）、valueType、unit、maxAgeMillis。现场输入以认证分区为权威；同工程多节点由唯一中心执行者计算。

表达式为有界 JSON AST：常量 `{op:"constant",valueType,value}`，引用 `{op:"ref",pointId}`，其余 `{op,args}`。支持 add/subtract/multiply/divide、abs/min/max/clamp、equal/notEqual/less/lessEqual/greater/greaterEqual、and/or/not、if。int64 常量和结果使用十进制字符串，float64 必须有限；不隐式转换数值类型。divide 只接收 float64。溢出、除零和不可表达值返回计算错误，不返回正常零值。

add/subtract/比较/极值/分支要求单位一致；multiply 至多一侧有单位，divide 的除数无单位。输出单位必须与推导结果相同；不存在标签式单位换算。if 的未选择分支仍参与依赖、权限和品质闭包。

开发保护上限：每工程修订4096输出、每式16个直接输入、128 AST节点/8层、计算依赖DAG最长16层、每输出传递依赖最多64点、配置16MiB。输入maxAgeMillis为显式正整数，maxSkewMillis为显式非负整数，均不超过一天。不承诺对应容量。

运行输入附带中心接纳单调位置、当前修订/源代次/流证据、原始值/品质与双时标。缺失、不同修订、非当前分区、过期或偏差超限使结果不可用；坏品质、test/substituted不被清除。结果源时标为空，单独保存calculatedAt和依赖证据。首快照仅建当前基线，补发不能成为实时派生输出或控制触发。

读取结果必须由同一条当前角色绑定覆盖结果及全部传递依赖。撤权、安全图变化和实例租约失效影响缓存、订阅和最终发送。计算不会自动获得控制/联动资格。

派生传输为独立协商能力；未具备Framework正式外部输入/失效门面和节点能力时拒绝含派生路由的发布，不降级删除字段。接纳回执不表示远端持久送达。失联或租约到期撤销待发旧好值，原始采集转发继续。

## 持久历史来源

计算历史使用同一 `/api/v1/history/points`、`points-export`、`aggregate`、`trends`，样本为上述原始 `sourceKind=calculated` 结果对象，包含 executionId/sequence、定义摘要、依赖、证据和 calculatedAt；不增加采集node/instance/stream/binding/channel/sourceGeneration。value=null保留计算失败，不能填零或false。计算与采集样本在同接收/计算时间排序时，采集先于计算，计算按executionId/sequence稳定排序。新计算游标只含seconds/nanos/sourceKind=calculated/executionId/sequence，续读参数为afterSeconds/afterNanos/afterSourceKind/afterExecutionId/afterSequence；旧采集游标和载荷保持原义。来源变更前的已保留历史仍可查询。

schema41新增calculated_history_samples，避免把中心伪装成采集节点或修改旧采集主键。结果/传递依赖必须由同条当前绑定共同覆盖；逐页和最终返回重验，历史证据中的依赖也受同一约束。历史保留配置的kind=history同时保护/清理采集和计算历史，冻结摘要、基线及retainedFrom语义一致；原始输入不删。计算历史仅纳入FullBackup，配置克隆不复制运行历史；旧包参与器范围不扩大。

HTTP：GET/PUT `/api/v1/calculations/draft`、GET `published/sources/operations/point`；POST `preview` 仅使用当前认证快照作无副作用预览，响应分别标明draftRevisionId及各结果input configRevision。WS `/api/v1/calculations/subscribe?projectId=...&pointId=...` 每次推送当前授权，最多32连接、每连接1MiB；慢端发ResyncRequired。wire dependencies不含结果自身；服务端授权仍将结果和全部依赖放在同条grant。

实时列表可使用 WS `/api/v1/calculations/points/subscribe`，查询参数仅含 `projectId` 及 URL 编码的 `pointIds` JSON 字符串数组，1～100 个唯一合法点 ID，原始查询上限 16384 字符。连接与原单点连接共享 32 个客户端上限和每连接 1 MiB 发送预算；不接受客户端消息。服务端一次读取会话，先检查所有输出点权限，再为每个已就绪结果按原规则核验完整依赖及入口权限，响应前复核授权与安全图；任一点失权整组拒绝。未就绪结果保留 `{pointId, point:null}`，不伪造当前值。

帧为 `{schemaVersion:1, messageType:"CalculatedPoints", states:{schemaVersion:1, projectId, points:[{pointId, point}]}}`。非空 `point` 是原计算结果去掉 `dependencies` 与 `evidence` 的列表摘要，其余字段和原类型语义不变；详情仍使用原单点接口读取完整证据。完整摘要响应上限 512 KiB；服务端以 100ms 窗口合并变化，每两秒复核授权，断连后客户端清除该组值并有界重连。此连接是按展示范围复用，不用于事件或历史记录。

`GET /api/v1/calculations/points/availability` 返回 `{schemaVersion:1, projectId, configRevision, points:[{pointId, current}]}`，当前有效点可附带运行值类型 `kind`。请求包含 `projectId`、`revisionId` 和 URL 编码的 `pointIds` JSON 数组，1～100 个唯一合法点 ID，查询上限 16384 字符。复用点集的逐点及完整依赖授权和出站栅栏；任一点拒绝则整批拒绝。请求修订与当前发布修订不一致时返回 409。已就绪结果须有值、良好、新鲜、非测试且非替代才计为 `current:true`。未就绪结果计为 `false`，响应不含点值、时标或依赖。

派生输出持续以原已完成发布任务的initiatedBy重验当前账号及同条project.publish/point.read全闭包；不用退出前缓存会话续发。每500ms重载证明、1000ms过期，250ms续租。ScopeRuntime当前安全图/独占实例租约及最终发送栅栏缺一即停发；节点按1000ms单调租约撤销。被拒绝或失效的wire executionId不重开，本切片需重建认证会话或显式重启后重新建立当前值同步。

配置载入后生成不可变计算计划，复用拓扑顺序、传递依赖与定义摘要；每次求值仍核对输入修订、来源、质量及时效。运行进程内所有已载入工程合计仍受4096定义预算限制。该数量不等于每秒计算吞吐承诺。

计算计划同时保存节点限定的输入反向依赖和沿全部计算路径取最严值的输入时效。
已验证配置内容不变时复用计划；来源改变仅重算直接及传递依赖输出，单调期限到达仍使相关结果不可用。
未受影响结果保留原计算时间、序号、原输入证据及执行身份，不靠重新读取快照刷新输入年龄。

`executionId` 的资格绑定到工程、修订和具体计算输出，不是工程级共同资格。
单个来源缺失、首值到达、绑定/通道/来源代次或所属流身份变化，只更换其反向闭包输出的身份，
并关闭旧身份的异步计算告警/派生输出凭据。新首值及来源恢复标记为边界，不把基线当实时变位。
真实品质变化仍逐条按原序号处理，不将坏品质样本丢弃或改写为缺失。
撤权、配置加载失败、显式工程失效、停止与公共计算 FIFO 丢失保留整体执行栅栏；
队列失证后不会靠定时重读重新开放资格。

以上是计算消费者的内部隔离，不改变现有输入可信门禁。完整辅控点级传输与恢复能力
见[点及依赖隔离约束](../../forward/v1/point-dependency-isolation.md)；该能力尚未开放生产协商，
显示子集不能据此成为计算输入，发布也不能据此跳过当前完整证据要求。

覆盖证据消费者使用同一有界 FIFO（128 批、8192 条、16 MiB），入队前验证完整目录、
会话及连续序号，按原顺序处理 observation、baseline 和范围失效。入队时立即撤销
范围反向闭包内的旧执行资格；多次排队失效均消费完毕前不得重新开放该输出。
新资格使用新身份，已撤销的资格对象不复活。健康输出的身份和输入年龄保持。
消费者持有独立的已接收/已消费游标，周期时效检查不能从最新视图越过尚未消费的
范围变化。来源恢复只建计算基线，不把范围通知写成采样证据。新接口未装配前，
仍不得声明双端生产能力已可用。
