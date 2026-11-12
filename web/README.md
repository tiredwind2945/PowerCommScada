# 统一 Web

新增或修改页面遵循[统一 Web 界面设计规范](../docs/architecture/统一Web界面设计规范.md)，优先复用现有共享组件；规范为后续实现的基准，现有页面尚需逐步收敛。

2026-11-02：正式实现统一为 app/hosts/workspaces/features/shared；已移除 web/src。原型、评审和预览集中到 web/dev；features/shared 禁止反向依赖 app/hosts/workspaces，构建及测试持续检查。详情见[目录收敛记录](../docs/verification/项目目录职责收敛-2026-11-02.md)。

2026-10-29 入口调整：采集转发和辅控在工程工作区与配置能力可用时，进入业务直接打开快捷配置，其他情况按授权显示可用入口；切换保留未保存保护。见[记录](../docs/verification/业务固定与快捷配置-2026-10-29.md)。

2026-10-29 统一导航续轮：工作区与 SCADA 工程模块使用同一侧栏，保留切换门禁与两宿主权威；原多工作区选择入口已由上述决定调整。见[评审与记录](../docs/verification/三业务统一导航评审与调整-2026-10-29.md)。

2026-10-29 采集转发增量：Forward 设备点表支持启用的 IEC104/MMS 采集通道内新增点与输入绑定，使用既有完整工程 writer，显式保存、校验与应用。范围和验证见[记录](../docs/verification/采集设备内新增点位与输入绑定-2026-10-29.md)。

按 [ADR-0009](../docs/architecture/ADR-0009-统一管理入口与纳管采集部署.md)，一个 React AppShell、一个根依赖锁、一份平台 Web。账号登录、工程配置、点表导入和发布统一使用平台服务；Forward 是纳管执行进程。下方日期记录描述历史行为。

```sh
npm --prefix web ci
npm --prefix web run build
npm --prefix web run verify:build
npm --prefix web test
npm --prefix web run test:forward
npm --prefix web run test:sites
```

手动构建仅生成 `web/dist/scada`，CMake 构建生成 `.build/linux/web/scada` 并嵌入 SCADA QRC。构建会清理旧的 forward 生成目录，软件包不含本地 Web。`web/forward` 仅保留内部 API 客户端及专项回归，不拥有页面或 npm 入口。

`app` 拥有登录、工作区、账号和路由；`hosts` 按服务端契约适配身份及配置权威；`features/common` 与版本化 `shared` 组件复用采集/点表/绑定/配置工作台。`hosts/scada/views.jsx` 挂载实际业务视图，跨业务流程归 `workspaces`。原生 SCADA 业务 controller 与辅控渲染器由宿主挂载/更新/销毁，不拥有第二套登录或浏览器路由。

正式构建生成资源 URL/MIME/摘要清单及实际模块图。正式模块图禁止依赖已撤销的 Forward 宿主、本地管理实现和演示目录。未知文档、资源和 API 不回退首页，资源与宿主/契约不匹配时停止装配。

开发交互演示单独运行，未连接实际服务：

```sh
npm --prefix web run dev:preview
npm --prefix web run build:preview
```

演示资源仅在 `dist/dev-preview`，不参与生产构建或安装。正式辅控渲染器、样式、卡片与资产归入 `features/auxiliary`；工程评审和原型入口反向复用它们，正式模块图禁止原型/评审/演示目录。公共设备模板与兼容校验归 `features/equipment`，组合辅控配置的编辑页面归 `workspaces/engineering`。后续集控、EMS 专属模块在 `features` 同层按实际需求增加，复用相同公共能力。目录规则见 [ADR-0008](../docs/architecture/ADR-0008-共享能力与业务目录边界.md)。真实能力以对应专项记录为准，目录整理不提升控制、恢复或容量成熟度。

2026-10-28：登录业务选择已接通现有工作区；按原授权工作区数量分流。`app/business-context.mjs` 只决定呈现，`WorkspaceNavigation` 统一导航分组；`features/common/AcquisitionPage.jsx` 为两宿主共用采集页，领域编辑器分别保留本地工程与中心草稿语义。浏览器夹具回归可在正式 Web 构建后运行 `node tests/e2e/run_business_entry_browser.cjs`（仓库根目录）。范围见[整合记录](../docs/verification/业务入口与公共采集页面整合-2026-10-28.md)。

同日续轮：`features/common/ForwardingWorkflow.jsx` 统一两宿主转发四步导航。Forward 分开输入/输出绑定，按 Client/Receiver 与 Server/Sender 划分通道；配置仍完整保存到本地草稿。SCADA 继续使用双 CAS 与原操作查证。隔离组件浏览器回归为 `node tests/e2e/run_forwarding_workflow_browser.cjs`；具体证据与限制见上述整合记录续轮章节。

2026-10-29：Forward 配置管理增加模块导航，与 SCADA 共用 `features/common/configuration-navigation.mjs` 的切换门禁和样式；草稿缓冲跨模块保留，未完成表单禁止切走，单一待查证操作可返回所属模块。见[本轮记录](../docs/verification/工程配置模块导航与编辑保护-2026-10-29.md)。

同日续轮：Forward 运行通道可按稳定 ID 和角色进入对应草稿配置，并返回原运行页面。最新草稿读取完成后才定位；缺失、重复或角色改变明确提示。来源上下文仅在当前宿主内存保留，配置能力撤销后清理。见[联动记录](../docs/verification/运行通道与工程草稿联动-2026-10-29.md)。
