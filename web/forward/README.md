# Forward 内部回归支持

按 [ADR-0009](../../docs/architecture/ADR-0009-统一管理入口与纳管采集部署.md)，正式产品只交付平台 Web。本目录保留遗留管理 API 客户端、纯函数和专项回归，生产模块图禁止依赖这些实现；管理 JSX 和 `web/hosts/forward` 已移除。

统一登录、工程配置、共享点表导入、发布和运行查询位于平台入口，见 [Web 说明](../README.md)。底层本地 API 的兼容测试不表示存在第二套产品页面。原生静态资源测试使用 `tests/forward/web-fixture`，不交付到软件包。
