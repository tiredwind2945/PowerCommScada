# 历史与 SOE 查询快照导出 v1

`GET /api/v1/history/points-export` 与 `GET /api/v1/history/events-export` 使用原单点查询的工程、点和半开接收时间窗参数。必须从头导出，不接受续页游标，limit 固定 500；时间窗最多 31 天。服务端在所属线程创建一个原生数据库连接，开始只读 REPEATABLE READ 一致快照，在同一连接逐页读取。没有快照工厂时拒绝服务，禁止退化为多个独立分页查询。

每页及返回前重核当前同一条角色绑定同时满足 history.read+history.export（普通历史）或 event.read+event.export（SOE）和精确点/工程范围；不继承祖先读取资格。撤权、停止、快照/索引损坏、SQL错误、超过64页、16MiB紧凑JSON或10秒扫描预算整次拒绝，不返回部分附件。每页最多501条（500条内容及1条终点探测），SQL最多5秒。

成功信封 schemaVersion=1、kind=history|soe、projectId、pointId、from、through、timeZone=UTC、timeBasis=received、generatedAt、producerVersion、complete=true、snapshotConsistency=repeatableRead、pageCount、sampleCount、samples。原值/源质量/独立源与接收时标/来源/修订/补发标记保留；导出不证明设备离线期间输入完整，不触发告警、通知、控制或恢复安装。固定附件名，不采用用户文本。

后续聚合与保留接口见同目录契约；自由报表设计器、报表排程、电量结算不在本增量。
