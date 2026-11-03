# 集电线路监视 v1

Scene v1 新增可选 collector（schemaVersion=1），保持普通场景结构。stationName 为展示文字，不作为站点身份；身份来自 anchorId 对应普通图元的 equipmentId。devices 每页1–32项，key、groupId、anchorId各唯一；detailElementIds 引用同组普通 value/text 图元，最多32项，运行画布隐藏这些元素，在设备详情显示。其 binding 继续使用既有格式、逐点授权与工程包引用重写。requiredElementIds 指定发布必需绑定；未适用项通过生成输入显式排除，不生成伪绑定。sample 不能作为正式画面发布。

可选 generation 精确保存 schemaVersion=1、templateVersion=1、rows。每行包含 key、variant（single/dual）、notApplicable（角色列表），与 devices 的 key 一一对应；角色限 isolator、lv1、lv2、out1、out2、voltage、current、activePower、reactivePower。不保存第二份点位身份或协议地址。生成结果仍为普通图元，人工调整后不自动重排；再次生成使用新的 screenId。

画面目录项可选 collectorNavigation，包含 schemaVersion=1、stationName、devices 的 key/code/line/branchBox。它是服务端从已授权场景提取的导航摘要，不是独立配置权威。Web 当前画面优先列出设备，其他画面按站点、线路和编号检索并跨页定位；读取目标画面时再次授权。旧目录项和旧画面继续兼容。

总览（排除所有详情元素）最多256个唯一 nodeId/pointId；每设备详情最多32点；整张场景最多1280个唯一引用，仅订阅总览加当前设备详情，最多288点。原无collector场景保持32点。图元2000、单场景2MiB、工程100场景/16MiB限制保持。主状态须显式映射；不推断电气拓扑、带电或控制。

## 画面订阅

GET /api/v1/screens/subscribe?projectId&screenId&revisionId&rowVersion[&deviceKey] 升级为 WebSocket；会话cookie、Origin、screen.view、equipment.read及逐点point.read每次读取/推送核验。由服务端已发布场景解析点集，不接收浏览器点清单。schemaVersion=1；首帧 ScreenSnapshot，后续 ScreenDelta，均含 sequence（十进制字符串）、projectId、revisionId、screenId、rowVersion、deviceKey、points。points 复用点集状态项。每连接200ms合并显示更新，序号缺口/换版/撤权/慢客户端要求重新同步；首次完整快照前不标有效。无变化时每秒仍发送空 ScreenDelta 作为当前授权心跳，浏览器8秒无消息则清除状态并重连。64连接、每连接1MiB发送队列、单帧512KiB，超限关闭并重同步。

帧结构见 [subscription.schema.json](subscription.schema.json)。状态保留类型化值、质量、源/接收时间、来源代次和配置版本；不传通用点集内部 nextSequence/snapshotSequence 游标，游标推进本身不构成值变化。跨节点快照不承诺现场同一时刻采样。每轮点集核验当前权限和出站栅栏，场景读取首次及每10秒复核；发布和范围失效主动关闭连接，点状态版本不匹配也关闭。客户端切站、切图、切设备建立新代次；后台隐藏、退出、卸载释放，恢复可见时重新核验。

沿用既有画面读取的保守授权：场景内全部设备与绑定须可读；任一详情引用无权限时不会下发可泄漏的场景或部分点值。因此当前不提供“总览可读但某设备详情独立隐藏”的部分场景降级。菜单、导航摘要和采集节点身份均不能替代这些权限。

## 原子保存

POST /api/v1/screens/batch：schemaVersion、projectId、revisionId、operationId、expectedRevisionRowVersion、screens（scene、expectedScreenRowVersion）。最多16张、8MiB，同一事务校验引用、双CAS、当前授权并保存全部场景及操作结果。相同operationId与摘要返回原结果，不同载荷冲突。GET /api/v1/screens/batch?projectId&operationId 查询原号；未知不得自动重发或解除全局编辑/发布保护。操作记录纳入完整备份；草稿保存不会发布。

浏览器提交前持久保存 actorId、工程、修订、operationId、输入摘要和预期画面版本，刷新/重新登录从全局工程保护承接。结果查询核对原号、修订和各画面版本；404、查询失败或撤权不能解除未知保护。提交前本地校验或存储失败不会发送，也不会伪造一个已提交任务。服务端请求摘要按规范化输入独立生成，不信任客户端摘要。记录由 schema48 的 project_screen_operations 保存，参与器 screens.operations 仅用于完整备份，普通工程克隆不复制旧操作回执。
