# 工程配置工作区

当前使用流程见[工程配置与备份](../../../docs/modules/工程配置与备份.md)、[采集与转发](../../../docs/modules/采集与转发.md)和[辅控建站与监控](../../../docs/modules/辅控建站与监控.md)。

- `ProjectSetup.jsx` 组织公共采集、点维护、编辑草稿和保存生效入口。宿主在 `web/hosts/scada/views.jsx` 装配组件并提供当前授权的版本上下文。
- `AuxiliaryEquipmentWorkspace.jsx` 组合辅控设备配置与位置。两页签共用选择、待核对信息和编辑上下文，设备与位置按各自版本保存。
- `ForwardBackupPanel.jsx` 组织工程或本机配置备份入口，由宿主适配契约与当前草稿。
- 画面编辑器在 `web/features/screens`，图纸和运行位置配置在 `web/features/auxiliary/engineering`。

工程配置评审使用独立 [engineering-review](../../dev/engineering-review/App.jsx) 或[建站原型](../../dev/prototypes/project-setup-review/README.md)。预览使用本地示例。
