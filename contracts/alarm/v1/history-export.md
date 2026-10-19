# 历史告警单扫描页导出 v1

`GET /api/v1/alarms/history-export` 使用 history-query.schema.json 的全部查询参数，响应为 history-response.schema.json 的无损 JSON，HTTP `Content-Disposition: attachment; filename="alarm-history-page.json"`、`Cache-Control: no-store`。失败使用既有告警 JSON 错误格式，不带附件头。

要求当前有效会话，且同一角色绑定同时授予 `alarm.read`、`alarm.export` 和目标工程/点范围；禁止跨角色拼接。读取前与响应生成前均重新授权，并重新检查工程未停用。不得导出此前浏览器缓存代替服务端授权。

仅导出一次有界扫描页：查询时间窗最多 31 天，最多 100 条匹配记录（沿现有服务端上限校验），保留 query、scannedCount、scannedThroughOrdinal、nextAfterOrdinal、原规则 v1/v2/v3、类型化值/质量和各时标。序号/64位整数保持字符串。空页也可有后续扫描游标。没有全量、跨页一致性或历史完整性声明。

Web 重新使用已展示页的查询参数请求导出，并验证完整历史响应，再保存 JSON 附件；重新查询时新增保留记录可能使内容与此前展示页不同。文件名固定，不取用户文本。JSON 不执行处置提示、不把其转换为电子表格公式。此接口只读取保留转换，不触发告警、通知、控制或激活恢复。

2026-10-19：正式运行页改用 [v2 一致性快照导出](../v2/history-export.md)，此 v1 端点保持单页语义兼容。
