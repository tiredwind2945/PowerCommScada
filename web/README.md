# 统一 Web

一个 React AppShell、一份根依赖锁、一份正式 Web 资源。浏览器由本机或 SCADA 服务提供登录、配置和运行数据；服务端按安装业务和当前授权决定页面能力。

| 目录 | 职责 |
| --- | --- |
| `app` | 登录、路由、账号与公共外壳 |
| `hosts` | 本机与 SCADA 的能力、认证、请求生命周期及模块装配 |
| `workspaces` | 工程配置、运行监控和调试维护 |
| `features` | 设备、采集与转发、告警、辅控固定页与集控画面等 |
| `shared` | 公共解析和交互组件 |
| `forward` | 遗留管理 API 适配与专项回归 |
| `dev` | 独立原型和评审预览 |

```sh
npm --prefix web ci
npm --prefix web run build
npm --prefix web run verify:build
npm --prefix web test
```

手动构建输出 `web/dist/scada`。CMake 在构建目录生成 `web/scada` 并嵌入服务资源。正式模块不得依赖预览、原型或演示目录。独立预览使用 `npm --prefix web run dev:preview` 或 `npm --prefix web run build:preview`，打包输出在 `web/dist/dev-preview`。

辅控桌面浏览器回归使用正式 `v2/runtime.mjs`、正式样式和 `AuxiliaryView` 集成夹具。启动本机 Vite 后，可运行 `node tests/e2e/run_business_layout_browser.cjs http://127.0.0.1:5173`。这些用例使用隔离内存数据。

各业务流程见[模块文档](../docs/README.md)，页面组件与交互见[统一 Web 界面设计规范](../docs/architecture/统一Web界面设计规范.md)。
