# Forward 管理 Web

本目录是迁入的独立管理实现，属于过渡入口。用户已确定 [统一 Web 目标](../../docs/architecture/ADR-0004-统一Web与产品能力裁剪.md)：公共采集转发页面与完整 SCADA 共用应用外壳和视觉规范，独立转发版仅裁剪 SCADA 部分。该整合尚未实施；下述构建命令和入口描述仍对应当前可运行实现。

这里是统一 PowerCommSCADA 仓库中的 Forward 独立服务 React/Vite 管理端源码。它由原
PowerCommForwarder 管理端迁入，后续在本目录维护。它负责配置、状态查看、点表、日志与诊断交互，
不承担工业协议解析、持久化或长期运行状态机。

页面默认进入连接页，真实管理工作区通过 `src/api/` 消费 `api/` 的 REST/WebSocket；
演示必须由用户显式选择，连接失败不回退为演示。仅转发部署使用本管理端；完整 SCADA
部署的统一登录与三工作区仍由 `../shell/`、`../workspaces/` 提供。身份与配置权威边界
由各自服务端执行，合仓不将 Forward 本地管理授权替代为 SCADA 工程授权。

通信字段校验及通道、点位、绑定组件从本仓 `../shared/` 的版本化 npm 包复用，先执行公共
端口/公共地址约束，再交服务端预览。`package.json` 和 lockfile 的 `file:../shared/*`
引用只依赖本仓，不需要检出旧 Forward 仓库。交付包只包含编译后的静态资源，不需要
现场安装 Node.js。

在本目录执行：

```bash
npm ci
npm run dev
npm run build
npm run test:sites
npm run test:management
```

生产构建的浏览器静态资源位于 `dist/client/`，供 Forward 服务静态资源安装使用。
`dist/server/` 与 `dist/.openai/` 保留原 Sites 预览和托管构建格式；Sites Worker 只提供
静态文件和应用路由回退，不实现管理 API。`test:sites` 需在 `build` 后执行。

本次迁移保留既有 UI、真实管理入口和显式演示模式，不扩展原服务能力；协议、持久化和
纳管运行边界见 [实施评审与计划](../../docs/architecture/实施评审与计划.md)。
