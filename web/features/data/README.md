# 运行数据浏览

`DataBrowser({context})` 装配在 SCADA 运行监控中，`context` 包含 `epoch`、`visible`、`mode=realtime|history`、`onSessionExpired`，可用 `projectId` 与 `onProjectChanged(projectId)` 同步外壳工程选择。工程目录独立按 `point.read` 或 `history.read` 授权，不要求编辑权限。目录和实时点集契约见 `contracts/http/v1/runtime-data-browser.md`。

页面按工程名称选择、节点分组通道树、全部点位与跨通道点名搜索组织。点表每页 8/16/32 行，当前页已启用且唯一来源的点共用一个 WebSocket；后台不可见时取消请求和订阅，返回重新授权。旧修订、断线和未实时确认的值不显示为当前有效。切换工程、目的、通道和页会清除旧选择、值与历史侧栏。

历史模式不创建实时连接，目录含旧点与元数据缺失点。历史按钮、右键菜单、Shift+F10 打开同一操作入口，历史侧栏支持自定义起止时间、两种记录来源、100 条有界原始页与完整游标续读。最多四点对比沿用实时增量趋势接口，事件历史保留单点查询。浮点样本绘制散点，其他类型按原值显示，保留修订、来源、质量与独立源/接收时间。

图元定位可传 `context.openPoint={nonce,projectId,nodeId,pointId,history}`；组件按当前目的目录核对精确稳定点，不任意使用模糊搜索结果。ID 只在高级详情出现，支持复制。此模块不连接设备、数据库或 Forward 本地管理 API；不在独立 Forward 入口装配。

运行点位详情统一提供“点位信息 / 诊断”页签。宿主通过 `context.canDiagnose` 装配诊断模块；当前目录的实际工程、点位及生效修订直接传给诊断组件，归档点不提供当前诊断。详情关闭、切点、切换修订、会话与可见性变化时取消旧查询，不改变原点表筛选或分页。辅控设备诊断可通过 `context.openPoint.diagnostics=true` 打开同一详情页签，原设备返回上下文保留。诊断读取独立接受服务端授权，不用实时值权限替代，接口不返回点值。
