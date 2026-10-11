# ADR-0001：在独立 Forward 仓库建设服务

状态：**仓库归属决定已被 [ADR-0003](ADR-0003-单仓模块化与Forward迁移.md) 替代（2026-10-11）**。原决定日期：2026-09-23；发布许可与产品责任仍按相应门槛确认。

以下正文和实施记录保留原分仓语境。Forward 产品实现现单源迁至本仓 `server/forward/`，旧 `powercommforwarder` 不再维护；独立进程、外部 Framework 复用、配置唯一权威、授权和版本化契约边界继续有效。

## 背景与决定

ADR 制定时 `powercommforwarder` 只有 `QCoreApplication` 入口，没有采集/转发服务；
`powercommframework/app` 已有 `ProjectRuntime`、`ChannelManager`、
`PointRuntimeStore` 和协议 Endpoint。SCADA 停止时原始采集与转发必须继续。

在同级 `powercommforwarder` 仓库建设独立 Forward 服务，链接
`powercommframework/app` 与其 `core` 依赖。SCADA 仓库只保留版本化消息契约、
`server/integration/forward` 适配和纳管状态；不复制外部源码，也不在 SCADA
进程里建立第二条设备连接。

ADR 制定时的**开发基线**：Forward `c328ddf5308067da8f9b4a6a906cb91dd630bd37`，
Framework `ea62b89c1352d9505d89179fa6ce2f76222acc50`，不构成发布版本冻结。
当时 Forward CMake 的默认 `POWERCOMMCORE_SOURCE_DIR=../powercommcore`
与实际同级仓库 `powercommframework` 不一致。2026-09-24 的 W3a 首个切片已改为
`POWERCOMMFRAMEWORK_SOURCE_DIR`，链接 Framework/core+app，使用 Framework
`ac90f0f` 和 Qt 6.10.0/Linux 构建。仍需固定跨仓发布版本、Qt profile 和契约测试。

## 边界

- Forward 是独立进程，独立模式和纳管模式复用同一运行内核；模式变更必须
  经显式登记、接管或退出，不能由 SCADA 连通性自动决定。
- 纳管后正式工程配置由 SCADA 唯一持有，Forward 只保存已授权运行子集。
  SCADA 失联时继续最后有效的**原始**采集/转发，不开放第二配置写入口；
  SCADA 派生点失效，控制请求不能使用过期授权直通。
- 机器身份、项目归属、配置版本和协议能力先于点值流校验；旧版本、未知
  必需能力或恢复语义不兼容时拒绝纳管。D3 契约是两仓共同测试来源。
- 发布包、许可证、Qt HTTP/TLS 入口及维护责任仍由 D2/产品负责人确认。
  本 ADR 不授予对外发布许可。

## 交付次序

1. 在 `contracts/forward` 冻结握手、配置、快照/增量、事件与确认语义。
2. 在 Forward 仓库修正依赖并实现最小模拟采集服务和同份契约测试。
3. SCADA 经 `server/integration/forward` 纳管，验证唯一采集、断线恢复和
   停止 SCADA 后原始链路继续。

未解决：具名产品/发布负责人、正式版本号和许可结论登记为 D2 待办；
D3 的事件、持久确认和快照内容尚未冻结。

## 实施记录（2026-09-24）

Forward 仓库 `f7e70d5` 已有显式本地 schemaVersion 6 工程装载、预检、`ProjectRuntime`
启动与 SIGTERM 停止；模拟端点与独立进程生命周期测试通过。这是 W3a 的运行时装配切片，
没有纳管握手、版本化配置持久化、北向点值流、恢复和管理 API。
独立采集转发及 SCADA 停止后链路继续的跨进程验收尚未完成，不能据此关闭 W3a/W3b。
后续 Forward `2004331` 与 SCADA 共用 v1 示例，完成握手声明编码、响应严格解码的
跨仓线格式互验；传输层机器认证、纳管会话与配置下发仍待实现。
