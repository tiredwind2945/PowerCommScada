# 辅控与集控运行报表 v1

辅控与集控均装配同一报表页面和服务，使用当前工程与原逐次授权；采集转发不装配报表，不记录业务历史。页面隐藏或业务不支持时不挂载报表读取与轮询。

平台 `/api/v1/reports`：GET 按 projectId 分页列出当前用户任务；POST JSON 创建（action=create）、取消（cancel）、删除（delete）。创建包含 schemaVersion=1、projectId、operationId、kind=hourly|statistics|alarms|soe、fromDate/throughDate（含首尾北京时间日期）、pointIds（1～100唯一稳定ID）、toleranceMinutes（1～60，默认5）。最长31日。statistics按日分段并提供全窗汇总。

GET `/api/v1/reports/task?projectId&operationId` 查原任务；`/rows?projectId&operationId&offset` 返回最多100行；`/download` 返回xlsx；`/print` 返回最多2000行的打印数据且要求导出授权。列表每页20个，以after操作号续查。所有响应禁止缓存，逐次会话、当前精确点范围和依赖授权；只有创建者可访问。创建/读取沿用history.read、alarm.read、event.read；导出与打印要求同条绑定的对应export权限。

创建操作号幂等，相同号不同请求409，结果未知只查原号。状态queued/running/completed/failed/cancelled/interrupted/deleted。重启不续接快照；未完成任务中断。完成结果冻结，迟到数据只能显式新建任务重算。删除保留最小原号回执，不允许复用操作号。任务和结果块参加完整备份，工程克隆丢弃；恢复运行中状态为interrupted。

固定时区Asia/Shanghai，原接收/计算时间查询，源时标独立保留。整点前最近记录（含整点）必须在容差内且质量good/fresh、非test/substituted，否则缺数；不绕过最近坏值。有效格数不是采集完整率。最近记录、类型/来源/修订/单位变化分段；离散量无均值。当前未结束周期只统计生成时刻之前。历史清理边界、未启用历史和断段均显式呈现。

统计按原 `central-report-v2` 的分段口径计算。每个整点按最近记录所属分段计入该段的预期格数。无可用分段的整点单列，日行的小时证据逐段归属，全窗汇总按段累计。有效离散格照常计数，有有效离散格且无数值均值时，状态为 `nonNumeric`。全窗汇总沿用同一状态语义。已完成任务保留生成时冻结的算法版本与结果。

新生成的整点、统计和 SOE 报表标记为 `central-report-v3`。按冻结的秒＋纳秒保留起点判断清理影响：整点在保留起点之前，或前值容差与已清理区间相交且没有保留下来的候选值，标识 `retainedGap`，不填值。保留区间内确实无样本时仍为普通缺数。统计日行和区间汇总均提供 `retainedSlots`（清理影响格数，计入预期格数，不计入有效格数）；只要存在有效值，原数值/非数值状态不变，同时单列影响格数。全无有效值时区分全部清理与部分受清理影响。SOE 若命中独立清理过的时间段，返回覆盖缺口提示行而非伪造事件。网页、Excel 和打印共用已冻结的结果；过去生成的报表不会随历史到期改变，重新生成才反映当前保留范围。

每实例1执行/10等待；500行/次、总500万扫描行/2GiB载荷/120秒；结果10万行、xlsx32MiB，超限整次失败，无部分附件。所有存储与导出均审计；最终出站执行权限版本与安全图栅栏。

## 有界目录与结果证据

`GET /api/v1/reports/catalog/projects?kind=...` 返回当前可读的唯一已发布工程候选（最多2个用于识别多工程异常），不提供工程切换控件。`GET /api/v1/reports/catalog?projectId=...&kind=...&after=...&q=...` 返回最多100个已授权点位与 `nextAfterPointId`；数据库每批最多500行，稀疏授权可以返回空页和后续游标。检索使用受限参数绑定，计算定义的依赖范围同步检查。报表选点不使用先装载全部历史目录的旧快照接口。

目录可选 `selected=1`，在数据库分页前仅筛出已发布修订中配置了历史策略的逻辑点；响应每个点的 `historySelected` 表示是否配置策略，并非当前历史写入健康状态。定时报数和统计页面默认使用此筛选，用户可关闭以查看曾留史的其他点；告警与 SOE 明细不默认套用筛选。报表冻结时另按工程开关和留史容量判断缺数状态，既有样本仍可读取。

辅控与集控的冻结容量均按已配置历史策略数量判断，最多 50000 点；接入但未选留史的点不计入该上限。辅控旧策略的实时/事件来源不被报表或选点入口改写。

计算点冻结当前定义依赖，执行时继续合并实际历史证据中的依赖；同一角色绑定必须覆盖根点、依赖、读取和（需要时）导出动作。只读查询支持现有可信继承策略；导出仍是精确范围，不借继承扩权。

告警包含既有运行记录和已经持久化的恢复记录/恢复缺口，分别标识 `runtime`、`replay`，不触发重建。集控留史点的设备实际上送 SOE 独立记录并供 SOE 明细使用，保留原始 `origin`；一般实时变化不会凭空生成 SOE。网页、Excel和打印保留质量、来源和原修订；统计证据页展开各日小时取值，极值证据独立保留。

完成结果包含 `scannedRows`、`readBytes`、`elapsedMillis`，便于诊断预算；均为十进制文本。额外结果内存限128MiB，单工作表XML限128MiB，Excel单元格文本不超过32767 UTF-16单元；超限失败不截断。典型错误为 `REPORT_TIME_BUDGET`、`REPORT_SCAN_ROWS_LIMIT`、`REPORT_SCAN_BYTES_LIMIT`、`REPORT_RESULT_BUDGET`、`REPORT_FILE_BUDGET`、`REPORT_PERMISSION_CHANGED`、`REPORT_REVISION_CHANGED`。

数据库 schema51 新增 `report_tasks`、`report_chunks`、`report_audit`。三个 `report.*` 包参与器仅属于 FullBackup；完整备份捕获和恢复源目录核验连续块/结果摘要，克隆不携带报表。解码恢复运行中任务为 interrupted，保留原号；此规则不授权运行恢复任务、重新计算或工程发布。
