# 集电线路监视 v1

Scene v1 的可选 `collector`（schemaVersion=1）使用普通图元。`stationName` 为展示文字，设备身份来自 `anchorId` 对应图元的 `equipmentId`。`devices` 每页 1～32 项，`key`、`groupId`、`anchorId` 各唯一。`detailElementIds` 引用同组普通 value/text 图元，最多 32 项，运行画布隐藏这些元素，在设备详情显示。其 binding 继续使用既有格式、逐点授权与工程包引用重写。

`requiredElementIds` 引用本页存在且带 `bindingSlot` 的图元。槽位可不绑定，未绑定项不占点数，运行时无有效读数。发布时每台设备须有真实设备身份，已绑定的开关须按采集点配置明确分合含义。隔离样板 `sample` 禁止发布。

[CSV 导入](../../../docs/interfaces/集控高密度接线图.md#制图与身份)只接受十列 `key,code,line,branchBox,equipmentId,variant,role,nodeId,pointId,notApplicable`。仅录入设备时后四列全空。指定角色时同时填写节点和点 ID，或将 `notApplicable` 设为 `true` 并留空两个 ID。不适用的角色不生成槽位。

可选 generation 精确保存 schemaVersion=1、templateVersion=1、rows。每行包含 key、variant（single/dual）、notApplicable（角色列表），与 devices 的 key 一一对应；角色限 isolator、lv1、lv2、out1、out2、voltage、current、activePower、reactivePower。不保存第二份点位身份或协议地址。生成结果仍为普通图元，人工调整后不自动重排；再次生成使用新的 screenId。

画面目录项可选 collectorNavigation，包含 schemaVersion=1、stationName、devices 的 key/code/line/branchBox。它是服务端从已授权场景提取的导航摘要，不是独立配置权威。Web 当前画面优先列出设备，其他画面按站点、线路和编号检索并跨页定位；读取目标画面时再次授权。旧目录项和旧画面继续兼容。

集电总览（排除所有详情元素）最多 256 个唯一 nodeId/pointId，每设备详情最多 32 点。整张集电场景最多 1280 个唯一引用，仅订阅总览加当前设备详情，最多 288 点。普通场景无 collector，所有主绑定与附加状态一起去重后最多 256 点。图元 2000、单场景 2 MiB、工程 100 场景/16 MiB 限制保持。

设备导航的 `anchorId` 与 `wire` 可选的 [`startAnchor`、`endAnchor`](../../../docs/interfaces/图形场景与画面接口.md#连线端点与母线接点) 各自独立。连线只引用本地图元的[编号端子](terminals.json)或母线位置，不参与点位订阅，不推断电气拓扑、带电状态或控制权限。

## 画面订阅

GET /api/v1/screens/subscribe?projectId&screenId&revisionId&rowVersion[&deviceKey] 升级为 WebSocket。普通画面必须省略 deviceKey，响应中的 deviceKey 为空字符串。集电场景可指定本页设备 key。服务端从已发布场景解析点集，不接收浏览器点清单。握手检查 Origin 和会话 cookie，读取与推送复核会话、screen.view 及逐点 point.read。集电订阅、带有设备引用或 CAD 底图的画面还要求同一条 screen.view 角色绑定满足 equipment.read。

schemaVersion=1，首帧 ScreenSnapshot，后续 ScreenDelta，均含 sequence（十进制字符串）、projectId、revisionId、screenId、rowVersion、deviceKey、points。points 复用点集状态项。每连接 200 ms 合并显示更新，序号缺口、换版、撤权、慢客户端要求重新同步。首次完整快照前不标有效。无变化时每秒发送空 ScreenDelta 作为当前授权心跳，浏览器 8 秒无消息则清除状态并重连。64 连接、每连接 1 MiB 发送队列、单帧 512 KiB，超限关闭并重同步。普通点表的独立点集接口仍限 32 点。

帧结构见 [subscription.schema.json](subscription.schema.json)。状态保留类型化值、质量、源/接收时间、来源代次和配置版本；不传通用点集内部 nextSequence/snapshotSequence 游标，游标推进本身不构成值变化。跨节点快照不承诺现场同一时刻采样。每轮点集核验当前权限和出站栅栏，场景读取首次及每10秒复核；发布和范围失效主动关闭连接，点状态版本不匹配也关闭。客户端切站、切图、切设备建立新代次；后台隐藏、退出、卸载释放，恢复可见时重新核验。

沿用既有画面读取的保守授权：场景内全部设备与绑定须可读；任一详情引用无权限时不会下发可泄漏的场景或部分点值。因此当前不提供“总览可读但某设备详情独立隐藏”的部分场景降级。菜单、导航摘要和采集节点身份均不能替代这些权限。

## 原子保存

POST /api/v1/screens/batch：schemaVersion、projectId、revisionId、operationId、expectedRevisionRowVersion、screens（scene、expectedScreenRowVersion）。最多16张、8MiB，同一事务校验引用、双CAS、当前授权并保存全部场景及操作结果。相同operationId与摘要返回原结果，不同载荷冲突。GET /api/v1/screens/batch?projectId&operationId 查询原号；未知不得自动重发或解除全局编辑/发布保护。操作记录纳入完整备份；草稿保存不会发布。

浏览器提交前持久保存 actorId、工程、修订、operationId、输入摘要和预期画面版本，刷新/重新登录从全局工程保护承接。结果查询核对原号、修订和各画面版本；404、查询失败或撤权不能解除未知保护。提交前本地校验或存储失败不会发送，也不会伪造一个已提交任务。服务端请求摘要按规范化输入独立生成，不信任客户端摘要。记录由 schema48 的 project_screen_operations 保存，参与器 screens.operations 仅用于完整备份，普通工程克隆不复制旧操作回执。

## 一次接线图模联合批次

集控草稿列表可附加 `requireComplete=true`。请求须省略 `screenId`。仅在有权读取所有画面时返回 `complete: true`，缺少任意画面范围时返回 403。普通列表保持授权过滤。

集控工程的 `POST /api/v1/screens/batch` v1 支持可选 `wiringUpdate`。联合保存要求同一工程级角色绑定具备 `screen.edit`、`equipment.read`、`equipment.edit`、`project.edit`、`project.structure.edit`、`point.edit`、`point.read`。同样核验联合结果查询与回滚。普通批次保持既有权限和字段。

联合保存时提交 `wiringUpdate: {schemaVersion:1,expectedDirectoryRowVersion,directory}`，目录必须已存在，除一次接线和显式追加的无绑定待组态设备外不改变其他目录内容。默认提交 1～16 个已保存的画面及各自正整数版本，请求总计不超过 8 MiB。事务内检查当前工程修订、目录、画面版本和最终全修订引用。成功结果额外携带字符串 `directoryRowVersion`。操作回执内部的 `wiringBefore` 只用于受保护的事务回滚与完整备份，不通过 HTTP 返回。其版本为 1，包含保存前的 `directory` 和按回执顺序排列的 `screens` 场景数组。

回滚使用新操作号、原操作者、同一工程修订、原操作成功后的工程和目录版本及 `screens: []`，提交 `wiringUpdate: {schemaVersion:1,expectedDirectoryRowVersion,rollbackOf}`。服务端核对原操作和当时的画面行版本后恢复内容，版本继续递增，响应增加 `rollbackOf`。任一检查失败整批撤销。已发布内容不参与。结果未知时查原批次号。

### 整站拆图的联合新建

联合批次 v1 在正向 `wiringUpdate` 中可显式增加 `createScreens:true`。此时 1～16 张画面全部为新建，所有 `expectedScreenRowVersion` 必须为字符串 `"0"`，禁止混入更新。原目录仍须存在。其余授权、引用、容量、原号重放和并发条件同已有联合保存。新建和其回滚结果都带 `createdScreens:true`，正向每张 `rowVersion` 为 `"1"`，内部 `wiringBefore.screens` 为等长的 null 数组。回滚仍只提交原操作号与版本。服务端仅在原操作者、同一修订最新版本且所有新图仍为原行版本时，按原回执在同一事务内移除该批新图并恢复目录。回滚结果的各行 `rowVersion` 为 `"0"` 表示已不存在，工程版本仍按每图一次和目录一次推进。旧批次不带任何新标记。

[站型模板 v1](station-template.schema.json) 是本地交换文件，上限 1 MiB、64 个方案、合计 512 台设备。模板用局部序号表示共享节点，仅记录接线方式、版本、间隔、预留、回路编号、电压、角色及显示需求。接线端序由对应版本的方案规则重建。导入时校验角色、节点共享、设备数量和电压，目标设备、槽、点和来源须重新匹配。模板本身不随联合请求上传。参见[双母线示例](examples/double-bus.station-template.json)。
