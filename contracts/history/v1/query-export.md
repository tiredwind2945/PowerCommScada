# 历史与 SOE 查询快照导出 v1

`GET /api/v1/history/points-export` 与 `GET /api/v1/history/events-export` 使用原单点查询的工程、点和半开接收时间窗参数。必须从头导出，不接受续页游标，limit 固定 500；时间窗最多 31 天。服务端在所属线程创建一个原生数据库连接，开始只读 REPEATABLE READ 一致快照，在同一连接逐页读取。没有快照工厂时拒绝服务，禁止退化为多个独立分页查询。

每页及返回前重核当前同一条角色绑定同时满足 history.read+history.export（普通历史）或 event.read+event.export（SOE）和精确点/工程范围；不继承祖先读取资格。撤权、停止、快照/索引损坏、SQL错误、超过64页、16MiB紧凑JSON或10秒扫描预算整次拒绝，不返回部分附件。每页最多501条（500条内容及1条终点探测），SQL最多5秒。

成功信封 schemaVersion=1、kind=history|soe、projectId、pointId、from、through、timeZone=UTC、timeBasis=received、generatedAt、producerVersion、complete=true、snapshotConsistency=repeatableRead、pageCount、sampleCount、samples。原值/源质量/独立源与接收时标/来源/修订/补发标记保留；导出不证明设备离线期间输入完整，不触发告警、通知、控制或恢复安装。固定附件名，不采用用户文本。

后续聚合与保留接口见同目录契约；自由报表设计器、报表排程、电量结算不在本增量。

## 纳管 SOE 缺口诊断使用的单点查询

辅控与集控的「日志与事件 → 事件」使用既有 `GET /api/v1/history/events`，
沿用点位授权、时间窗与游标。单点页的样本可带 `centerIngestedAt`：
`{seconds: 字符串, nanos: 整数}` 或 null。非空仅表示当前中心已提交的原始入站记录之
本地入站时间（不是设备时标、精确事务提交时钟或主站送达回执）。身份必须同时匹配
工程、节点、流、序号和事件 ID；旧数据、移除的原始入站记录及恢复包不生成此字段的证据。
设备断线和 Forward 到中心断线仍用原工程审计接口。只有同节点、采集接收时间落在
中心观测的断线窗口内、且中心入站时间不早于重连的已留史样本，才可显示有补传入库证据。
节点与中心时钟偏差影响窗口对照。不得把任何局部证据当作整段完整性证明。

`retainedFrom` 仍为该点明确清理后的保留水位，不表示最早实际样本。SOE 游标早于此水位，
或页面读取期间水位变化导致返回了已过期行，返回 HTTP 409 / `HISTORY_EVENT_CURSOR_EXPIRED`；
不推进游标。未过期的查询仍可读取现存记录。快照导出格式不增加中心本地诊断字段。
