# ADR-0001：在独立 Forward 仓库建设服务

状态：**开发决策已采纳；发布许可与产品责任待确认**。日期：2026-09-23。

## 背景与决定

`powercommforwarder` 当前只有 `QCoreApplication` 入口，没有采集/转发服务；
`powercommframework/app` 已有 `ProjectRuntime`、`ChannelManager`、
`PointRuntimeStore` 和协议 Endpoint。SCADA 停止时原始采集与转发必须继续。

在同级 `powercommforwarder` 仓库建设独立 Forward 服务，链接
`powercommframework/app` 与其 `core` 依赖。SCADA 仓库只保留版本化消息契约、
`server/integration/forward` 适配和纳管状态；不复制外部源码，也不在 SCADA
进程里建立第二条设备连接。

本次核对的**开发基线**：Forward `c328ddf5308067da8f9b4a6a906cb91dd630bd37`，
Framework `ea62b89c1352d9505d89179fa6ce2f76222acc50`。这是本地源码
基线记录，不构成发布版本冻结。Forward 当前 CMake 的默认
`POWERCOMMCORE_SOURCE_DIR=../powercommcore` 与实际同级仓库
`powercommframework` 不一致；实施 W3a 时修正为显式 Framework 依赖，
并把两仓固定修订、Qt profile 和契约测试写入可复现构建记录。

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
