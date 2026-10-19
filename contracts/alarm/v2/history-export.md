# 告警历史快照导出 v2

`GET /api/v2/alarms/history-export`，查询条件复用 history v1（单工程、单稳定逻辑点、最多31天窗口及原修订/规则/转换类型/时间依据）。只接受 `afterOrdinal=0`、`limit=100`（均可省略）。v1 单页导出保持兼容。

服务端在线程所属连接内开启 MySQL REPEATABLE READ、READ ONLY、WITH CONSISTENT SNAPSHOT 事务，连续扫描至终点。过滤空页继续扫描；并发提交不进入本次快照。成功响应 schemaVersion=2，包含 projectId、pointId、consistency="databaseSnapshot"、complete=true、recordCount、scannedCount、pages；pages 是按游标连续衔接的 v1 history 响应，从0开始，只有末页 nextAfterOrdinal=null。保留原规则、输入证据、操作者和三种时标；complete 仅指该数据库快照中此查询的保留转换，不证明现场事件无缺口。

最多64个扫描页、16MiB紧凑JSON，扫描总期限10秒（在途单页SQL另限5秒）。超过任一预算整次失败，不下载部分文件；用户应缩小范围。不是持久后台任务，不提供跨请求续传。复用既有有界HTTP工作池，不创建实体或DDL。每页及返回前按当前同一角色绑定复核 alarm.read+alarm.export 和点范围，停止/撤权/数据库错误整次丢弃；事务始终结束，输出不暴露其他点计数。下载文件名 alarm-history-snapshot.json，沿用禁止缓存响应。
