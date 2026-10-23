# Forward 本地宿主业务模块

本目录保留管理 API 客户端、完整配置编辑/应用/回执、通信维护及专项回归。登录、账号、导航和页面入口由 `web/app` 唯一外壳提供；宿主注册在 `web/hosts/forward`，公共采集工作台及版本化输入/UI组件由两宿主复用。

依赖安装、构建与测试只在仓库根 `web` 执行，见 [统一 Web 使用说明](../README.md)。CMake完整构建生成两宿主资源，Forward安装目录不包含SCADA业务或演示资源，现场无需Node.js。

演示代码和数据已移至 `web/dev-preview`，使用根 `dev:preview` / `build:preview`，不会进入正式构建。原Sites Worker仅保留为独立开发预览工具；不提供管理API，不安装到产品，不作为真实业务验证。

独立Forward本地工程权威、内存管理令牌、专用SQLite持久化保持原边界。纳管Forward不开放本地配置写入，SCADA浏览器只使用中心工程接口；能力成熟度仍以 [Forward专项记录](../../docs/forward/README.md) 为准。
