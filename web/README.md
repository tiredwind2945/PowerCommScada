# 统一 Web

2026-10-29 入口调整：采集转发和辅控在工程工作区与配置能力可用时，进入业务直接打开快捷配置，其他情况按授权显示可用入口；切换保留未保存保护。见[记录](../docs/architecture/业务固定与快捷配置-2026-10-29.md)。

2026-10-29 统一导航续轮：工作区与 SCADA 工程模块使用同一侧栏，保留切换门禁与两宿主权威；原多工作区选择入口已由上述决定调整。见[评审与记录](../docs/architecture/三业务统一导航评审与调整-2026-10-29.md)。

2026-10-29 采集转发增量：Forward 设备点表支持启用的 IEC104/MMS 采集通道内新增点与输入绑定，使用既有完整工程 writer，显式保存、校验与应用。范围和验证见[记录](../docs/architecture/采集设备内新增点位与输入绑定-2026-10-29.md)。

一个 React AppShell、一个根依赖锁、两份静态宿主装配。Forward 用本地内存管理令牌，SCADA 用原账号会话与逐次授权；页面请求当前同源服务，不在 SCADA 浏览器中直连节点。

```sh
npm --prefix web ci
npm --prefix web run build
npm --prefix web run verify:build
npm --prefix web test
npm --prefix web run test:forward
npm --prefix web run test:sites
```

手动构建生成 `web/dist/forward` 和 `web/dist/scada`。统一 CMake 构建只调用一次根构建，生成 `.build/linux/web/{forward,scada}`；Forward 安装静态目录，SCADA 用生成清单在构建阶段嵌入 QRC。不要再在 `web/forward` 执行 npm；该目录只保留本地宿主业务模块及其回归测试。

`app` 拥有登录、工作区、账号和路由；`hosts` 按服务端契约适配身份及配置权威；`features/common` 与版本化 `shared` 组件复用采集/点表/绑定/配置工作台。`hosts/scada/views.jsx` 挂载实际业务视图，跨业务流程归 `workspaces`。原生 SCADA 业务 controller 与辅控渲染器由宿主挂载/更新/销毁，不拥有第二套登录或浏览器路由。

正式构建生成资源 URL/MIME/摘要清单及实际模块图。Forward 禁止 SCADA 专属模块和演示数据；不能只通过菜单隐藏裁剪。未知文档、资源和 API 不回退首页，资源与宿主/契约不匹配时停止装配。

开发交互演示单独运行，未连接实际服务：

```sh
npm --prefix web run dev:preview
npm --prefix web run build:preview
```

演示资源仅在 `dist/dev-preview`，不参与生产构建或安装。正式辅控渲染器、样式、卡片与资产归入 `features/auxiliary`；工程评审和原型入口反向复用它们，两个生产宿主的模块图均禁止原型/评审/演示目录。公共设备模板与兼容校验归 `features/equipment`，组合辅控配置的编辑页面归 `workspaces/engineering`。后续集控、EMS 专属模块在 `features` 同层按实际需求增加，复用相同公共能力。目录规则见 [ADR-0008](../docs/architecture/ADR-0008-共享能力与业务目录边界.md)。真实能力以对应专项记录为准，目录整理不提升控制、恢复或容量成熟度。

2026-10-28：登录业务选择已接通现有工作区；按原授权工作区数量分流。`app/business-context.mjs` 只决定呈现，`WorkspaceNavigation` 统一导航分组；`features/common/AcquisitionPage.jsx` 为两宿主共用采集页，领域编辑器分别保留本地工程与中心草稿语义。浏览器夹具回归可在正式 Web 构建后运行 `node tests/tools/run_business_entry_browser.cjs`（仓库根目录）。范围见[整合记录](../docs/architecture/业务入口与公共采集页面整合-2026-10-28.md)。

同日续轮：`features/common/ForwardingWorkflow.jsx` 统一两宿主转发四步导航。Forward 分开输入/输出绑定，按 Client/Receiver 与 Server/Sender 划分通道；配置仍完整保存到本地草稿。SCADA 继续使用双 CAS 与原操作查证。隔离组件浏览器回归为 `node tests/tools/run_forwarding_workflow_browser.cjs`；具体证据与限制见上述整合记录续轮章节。

2026-10-29：Forward 配置管理增加模块导航，与 SCADA 共用 `features/common/configuration-navigation.mjs` 的切换门禁和样式；草稿缓冲跨模块保留，未完成表单禁止切走，单一待查证操作可返回所属模块。见[本轮记录](../docs/architecture/工程配置模块导航与编辑保护-2026-10-29.md)。

同日续轮：Forward 运行通道可按稳定 ID 和角色进入对应草稿配置，并返回原运行页面。最新草稿读取完成后才定位；缺失、重复或角色改变明确提示。来源上下文仅在当前宿主内存保留，配置能力撤销后清理。见[联动记录](../docs/architecture/运行通道与工程草稿联动-2026-10-29.md)。
