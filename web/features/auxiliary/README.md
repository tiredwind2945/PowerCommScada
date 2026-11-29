# 辅控业务页面

[辅控建站与监控](../../../docs/modules/辅控建站与监控.md)汇总现行操作、设备匹配和位置图规则。

- `v2/` 为正式监控渲染器、样式和操作 UI。`AuxiliaryView` 通过工作区装配站区总览、子系统与位置视图，统一 AppShell 管理身份和路由。
- `projection.mjs` 与 `device-cards/` 将已发布设备目录、稳定绑定和点值投影到卡片。专属类型和角色按[卡片契约](../../../contracts/equipment/v1/auxiliary-cards.md)解释。
- `engineering/` 包含建站步骤、设备匹配和 PDF 导入交互，设备工作区位于 [workspaces/engineering](../../workspaces/engineering/README.md)。
- 运行位置使用[辅控位置契约](../../../contracts/auxiliary/locations/v1/README.md)，只读取当前授权的已发布图纸和绑定。
- 设备详情从公共服务读取告警、SOE 和趋势。相关语义见[辅控专用监视与子系统关联](../../../docs/interfaces/辅控专用监视与子系统关联.md)。

评审和演示入口可以引用正式组件。正式资源依赖边界见 [ADR-0008](../../../docs/architecture/ADR-0008-共享能力与业务目录边界.md)。
