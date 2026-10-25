# 统一 Web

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
