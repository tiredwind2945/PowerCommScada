# 中心计算普通告警增量

规则schemaVersion=10，显式sourceKind=calculated，增加definitionSha256和dependencies冻结传递闭包，保留projectId/configRevision/ruleId/ruleVersion/pointId、severity/guidance和普通条件字段；不含nodeId/bindingId/channelId。SQL采集专属列为NULL，不注册伪Forward节点。旧规则schema和fingerprint字节保持。

首切片仅booleanEquals、analogHigh/Low、integerHigh/Low，激活/恢复延时均0；值类型严格Boolean/int64/float64，不经double转换整数。禁止跨点/复合/抑制/心跳/连接规则引用计算告警，不增加通知、控制或自动化资格。

状态及转换显式sourceKind=calculated和calculationEvidence原结果，包括定义摘要、executionId/sequence、依赖/证据/calculatedAt；不使用采集点二进制容器，不输出虚构来源标识。首次、重启/失步、执行代次切换和可信内部boundary上下文标记的实际快照重建结果只建立baseline，无历史转换。随后同execution的连续有效增量才允许普通激活/恢复；缺号、过期、坏质量/null、定义不匹配、未知提交结果闭锁并失步，不能凭快照补造离线告警。

规则保存/发布核对同修订的实际计算定义与闭包；当前告警查询、历史/导出/确认均要求同条当前绑定覆盖结果及依赖，提交前复核。确认保留原occurrence/操作人/审计；恢复和补发不得驱动通知或设备动作。完整备份保留中心证据，克隆重写点/依赖引用并关闭规则，旧Forward原始观测恢复不得接收中心来源。

`boundary` 是中心运行时的内部可信上下文，不接收客户端批准字段，也不由证据集合中仍保留的静态snapshotBoundary输入推断；一个静态输入不阻断另一输入的连续实时更新。
## 首次发布前的定义证明

`GET /api/v1/calculations/draft` 在原工程配置授权下增加 `metadataBasis="savedDraftDefinition"` 与 `definitionMetadata`。每项仅含 sourceKind、projectId、configRevision、pointId、definitionSha256 和完整传递依赖；由服务端对保存的类型化定义计算，绑定同一修订 CAS，不读取实时值，不需要已发布运行图。告警来源选择优先使用该证明，保存规则时仍在事务中重验原定义摘要和依赖。

该元数据不授予实时值、历史、订阅或输出权限。实际当前值预览继续检查可信运行图及同一条角色绑定覆盖结果与全部依赖。旧服务缺少元数据时保留旧受保护预览解释，不将缺失证明当作授权。
