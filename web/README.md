# Web 工作区

目标是一套完整 Web 应用，包含公共采集转发配置及 SCADA 页面；`FORWARD` 构建只装配公共模块，`SCADA` 构建加入 SCADA 业务。页面、外壳和视觉规范统一，宿主适配分别遵守独立 Forward 与 SCADA 的身份及配置权威。决定与待实现范围见 [ADR-0004](../docs/architecture/ADR-0004-统一Web与产品能力裁剪.md)。下述两个现有入口是过渡实现，尚未完成统一构建和能力装配。

当前 SCADA Web 采用一个应用外壳、统一登录和三个工作区。首个纵向切片使用无第三方运行时依赖的 HTML/CSS/JavaScript，并作为 Qt Resource 随服务端打包：已实现 `/login`、会话恢复、零/单/多工作区分流、工作区占位外壳和安全退出。它只消费服务端身份契约，不在浏览器硬编码角色或权限，也不把会话/CSRF 令牌写入 localStorage。

| 路径 | 入口 | 职责 |
| --- | --- | --- |
| `shell/` | `/login`、`/workspaces` | 登录、零/单/多工作区分流、公共布局、工程上下文、任务中心 |
| `workspaces/ops/` | `/ops` | 运行画面、点值、告警、SOE、趋势和受控操作 |
| `workspaces/engineering/` | `/engineering` | 草稿、通道/点表、设备、画面、规则、发布与工程包 |
| `workspaces/diagnostics/` | `/diagnostics` | 健康、日志、链路、受限诊断及维护任务 |
| `features/` | 无独立入口 | 通道、点表、转发、场景等共享业务组件；不能持有数据库或设备连接 |
| `forward/` | Forward 服务根路径 | 独立转发部署的 React/Vite 管理端，含真实连接入口和显式演示模式 |
| `shared/` | 无独立入口 | 版本化通信输入、通道、点位及绑定组件，供本仓两个应用复用 |

路由只影响导航，不形成授权。每个 API、任务、下载和订阅由服务端按动作与数据范围验证。工作区选择只由服务端返回的有效工作区数量决定。

当前工程工作区已有草稿、IEC104 通道/点位和授权发布切片；运行工作区已有单点监视与有界历史查看，调试工作区仍是占位。具体范围见各目录 README，不能将切片当作完整业务能力。

Forward 的既有管理端已迁入 `forward/`，以后在本仓维护，依赖通过 `file:../shared/*`
引用本仓共享包，不再依赖兄弟 Forward 仓库。独立 Forward 服务使用该管理端，SCADA
使用统一登录与三工作区；合仓不改变服务端授权、配置归属或工作区数量分流规则。
Forward Web 的构建与测试见 [forward/README.md](forward/README.md)，输出为
`forward/dist/client/`，与 SCADA 原生外壳及共享组件构建分开。

长期实现路线为 TypeScript + React/Vite，收敛为同一产品应用；当前原生 JS 外壳按切片迁移。先复用 `shared/communication-inputs/` 版本化无框架包：两个宿主共享端口、公共地址和 IOA 约束，身份、事务及发布语义差异通过适配显式保留。共享包不持有身份、权限或配置写入状态。[ADR-0002](../docs/architecture/ADR-0002-跨仓兼容与Web复用.md) 记录了原跨仓复用背景；当前源码已在单仓维护。组件、图表、场景库仍须逐项锁定版本、许可证和离线资源策略，迁移保持登录契约、工作区数量分流与 CSP/同源安全边界。
