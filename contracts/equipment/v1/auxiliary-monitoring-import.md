# 专用监视接入清单 v1

该文件是正式设备编辑器的有界批量输入，不是新 HTTP API、完整工程包或厂商协议。先在已有工程建立设备/逻辑点，再用稳定 ID 明确角色、极性、消防拓扑、防区和视频/巡视目录关系。格式见 [JSON Schema](auxiliary-monitoring-import.schema.json)。UTF-8 JSON，最多512KiB、128台设备，禁止未知字段、重复对象键、未知版本及深度超过16层。

根为 `{schemaVersion:1,kind:"auxiliaryMonitoringImport",projectId,devices:[{equipmentId,auxiliaryMonitoring}]}`。`auxiliaryMonitoring`沿目录v1全部字段与引用要求；每个signal额外必填`pointId`和`unit`，单点`activeValue`必须为JSON布尔，false是有效的显式极性。`pointId:""`只可保留/建立未绑定槽，不会解除已有绑定。导入不通过点名、槽名、外部ID、IOA或IP识别设备/逻辑点。

输入只可更新当前工程已有设备。对输入列出的设备，用清单完整替换专用配置；未列出的设备保留。保留原设备、安装位置、类别、属性、所有原槽与绑定。不存在的slotId按明确角色及unit建立新槽，已有槽必须兼容；非空pointId必须来自同草稿已读取的可读点表，且实际类型/单位一致。已有槽的逻辑点不同则整批拒绝，不能借批量导入改绑、解绑或删除原逻辑点；新设备/点/采集来源的建立走原工程流程。

完整构建候选目录后统一校验跨设备/站点/主机/区域引用、极性、预算及原目录约束，任一失败整批拒绝。预览列出完整专用配置的前后值、新槽/绑定、角色移除、类型/拓扑/外部ID/关联变化。应用须绑定当前本地目录内容及当前同版本核验对象；输入、目录、权限上下文或核验证据改变后旧预览失效。

应用只更新浏览器本地草稿，将清单涉及设备置为pending，不自动保存、改变activeRevision或启动现场/转发/规则。signal的pointId/unit用于本地校验与既有slots/pointBindings，不写入auxiliaryMonitoring的HTTP结构；正式保存仍沿原设备目录双CAS、当前同条权限、审计、结果未知查证与独立发布。复用equipment.edit等既有配置权限，无新持久实体、DDL、包字段或执行权限。导入清单本身不加入工程包，产生的目录仍由原参与器保存。
