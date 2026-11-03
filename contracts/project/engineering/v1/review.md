# 候选差异处理与生成计划 v1

这是暂存任务的可选增量，旧记录不增加授权。仅completed、当前资料/草稿双版本一致的任务可处理；沿用创建者、同条完整组态权限、CSRF、CAS、提交前/出站复核。

POST `staging/decision` 请求：schemaVersion:"1",projectId,taskId,expectedTaskRowVersion,pointId,choice（auto/keep_current/use_source/delete）,ownerEquipmentId（空表示沿用/自动匹配）。auto无owner清除旧决定。delete只接受source_removed；采用来源要求candidate存在。当前为空时keep_current表示维持人工移除，不新增。

决定作为行内可选decision保存：schemaVersion:1,choice,ownerEquipmentId,actorUserId,taskRowVersion,decidedAt。与任务版本/审计同事务，任何决定变动清除旧计划；未知结果先GET原任务并重新读页，不自动重发。

GET `staging/owners?projectId&taskId&expectedTaskRowVersion` 返回外层schemaVersion:"1",projectId,task及owners（最多2000项equipmentId,name,stationName,areaName），只用于选择当前目录中设备。设备槽引用不等于主归属。

POST `staging/review` 请求：schemaVersion:"1",projectId,taskId,expectedTaskRowVersion。按500行分页扫描完整候选，并核对当前设备目录/主归属、画面、告警、转发、计算和控制引用。最终选择构成全局输入/绑定/物理端点索引；发现重复、未处理冲突、归属缺失/歧义、被引用的删除或类型/输入修改、安全主归属变更等阻断。新增设备可用明确站点/设备编码生成稳定归属候选，不推断缺少资料的线路/间隔。

结果保存在任务可选reviewPlan：schemaVersion:1,taskRowVersion,readyForGeneration, generationEligible:false,counts（added/modified/kept/deleted/unresolved）,pointCount,blockerCount,blockers（最多20项code/pointId/message）,contentSha256,createdAt。readyForGeneration仅表示本轮预检通过；既有运行模型/设备目录容量及安全图发布校验仍须在后续生成阶段完成。

读取计划必须同时核对当前基线；旧计划只能作为历史证据。已有候选工作流的central修订不能由旧整体生成接口绕过本流程，后续需独立实现计划消费。所有决定均不自动修改草稿、主归属、安全图或现场。

复用schema49现有JSON载荷与FullBackup参与器，新增字段均可选；没有新增表。旧任务/行仍按原格式往返；完整备份校验决定主体、任务版本及计划计数，普通导入/克隆继续不复制旧任务。部署需同时更新服务端及Web。

## 预算与一致性

核对按500行读取候选、500行读取主归属/告警、10张读取画面（单张不超过2MiB），任务最多200000行；主归属最多100000项、告警100000条、画面2000张、引用点200000项，绑定身份/有效输入各400000项，设备目录沿用2000节点预算。超过预算拒绝，不截断后报告通过。HTTP沿用单个在途工程请求和240秒截止，分块重新授权；不在协议回调中读库。目录编码先索引，避免逐点扫描整个目录。未声明固定RSS或生产吞吐保证。

项目及修订锁冻结核对基线，直接核验锁定的修订版本，再读取候选/引用；提交前重新授权。计划摘要绑定顺序候选（含处理决定）与目录，作为审阅证据；不替代生成阶段对全部模型、主归属、节点和运行预算的最终检查。处理审计的changesDigest同时包含任务及修改行摘要。完整备份校验行决定的主体与任务创建者相同，决定版本不高于任务版本；过期计划不从当前任务查询返回。

默认：新增/来源修改采用来源；人工修改和来源移除保留现状；冲突必须显式处理。全局输入检查只对最终保留的启用输入执行，绑定身份唯一性包括停用绑定。设备槽、画面、告警、转发、计算和控制引用均保守核对；引用存在时删除、类型/单位/输入变更阻断。主归属选择不会直接更改可信范围。
