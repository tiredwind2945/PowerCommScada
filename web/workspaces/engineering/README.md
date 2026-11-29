# 工程配置工作区

当前使用流程见[工程配置与备份](../../../docs/modules/工程配置与备份.md)、[采集与转发](../../../docs/modules/采集与转发.md)和[辅控建站与监控](../../../docs/modules/辅控建站与监控.md)。

- `controller.js` 管理工程和草稿选择、编辑退出拦截、发布任务核查及轮询。同一会话内切换工作区时，工程页停止轮询、取消请求并卸载编辑器，保留草稿和发布引用。会话或授权代次变化时重置旧状态。Web 宿主提供会话、能力清单、路由以及运行页跳转回调。
- `ProjectSetup.jsx` 组织公共采集、点维护、编辑草稿和保存生效入口。工作区向编辑器提供当前授权的版本上下文。
- 快捷发布和高级派发共同跟踪同一个单节点任务。高级查询可查看其他任务，当前任务仍由发布恢复流程跟踪。手工创建只保存待授权任务，派发须通过单独的确认动作。
- `AuxiliaryEquipmentWorkspace.jsx` 组合辅控设备配置与位置。两页签共用选择、待核对信息和编辑上下文，设备与位置按各自版本保存。
- `ForwardBackupPanel.jsx` 组织工程或本机配置备份入口，由工作区提供当前草稿上下文。
- 画面编辑器在 `web/features/screens`，图纸和运行位置配置在 `web/features/auxiliary/engineering`。

工程配置评审使用独立 [engineering-review](../../dev/engineering-review/App.jsx) 或[建站原型](../../dev/prototypes/project-setup-review/README.md)。预览使用本地示例。
