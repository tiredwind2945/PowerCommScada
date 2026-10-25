# features

设备、点表、转发、图元、告警等公共能力与按业务归组的专属模块。共享的是展示和编辑能力，不绕过所属工作区 API，也不直接连接设备或数据库。

`auxiliary/` 拥有辅控固定页面、专属向导、原生渲染器和正式资源；后续 `central/`、`ems/` 在需求确定后增加，复用公共能力。公共设备模块不导入专属业务页面；组合设备与辅控配置的页面归 `workspaces/engineering`。正式模块禁止依赖 `prototypes`、`src/engineering-review` 或 `dev-preview`，演示入口复用正式实现。见 [ADR-0008](../../docs/architecture/ADR-0008-共享能力与业务目录边界.md)。

`screens/` 已提供 SCADA 图形场景模块：工程编辑器、运行只读页面、共同 SVG 渲染、版本化模型/校验、真实 API 客户端和按场景订阅。监控图与电气接线图共用同一场景，配置模板不生成现场数据。它不在独立 Forward 装配，画面与绑定逐次经服务端授权；具体边界见 [模块说明](screens/README.md)。
