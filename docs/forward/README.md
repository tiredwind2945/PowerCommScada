# Forward 服务文档

Forward 负责采集、运行映射和转发，源码位于 [server/forward](../../server/forward/README.md)，通信与编排链接外部 PowerCommFramework。节点侧适配位于 `server/forward/integration/scada`，中心侧在 `server/integration/forward`。

普通采集转发实例通过本机 Web 接入，辅控和集控通过 SCADA 管理受管节点。统一构建和组件安装见[产品打包说明](../../packaging/product/README.md)，底层专项测试见 [tests/forward](../../tests/forward/README.md)。

- [采集与转发](../modules/采集与转发.md)
- [配置归属维护](configuration-authority.md)
- [采集转发遥控、遥调实施计划](采集转发控制实施计划.md)
- [本机服务 API](../../contracts/forward/local/v1/README.md)及[旧管理 API](../../contracts/forward/management/v1/README.md)
- [受管协议](../../contracts/README.md)及 [Forward 迁入决定](../architecture/ADR-0003-单仓模块化与Forward迁移.md)

迁入前的要求和验收位于[专项需求原稿](PowerCommForwarder需求设计文档.md)及 [acceptance](acceptance/)。归档中的版本、命令和结果均对应原实施环境。
