# ADR-0002：跨仓兼容与 Web 复用

状态：采纳（2026-09-26）。覆盖当前开发组合，发布仍受原有许可、修订锁与验收门槛约束。

SCADA 和 Forward 保持独立产品、进程和仓库；Framework/app 仍负责模型、协议与运行编排。
SCADA `integration/forward` 隔离 Framework 类型。独立进程不等于任意版本可混用：目前
PrepareConfig v1 固定模型 schema 6，且双方校验规范字节，采用配套版本发布。

兼容权威放在 `contracts/compatibility/matrix.json`。Forward 现有依赖锁选择矩阵行，
增加协议 schema/示例及共享 Web 包摘要，发布依赖检查与打包执行同一检查器。原有精确
Framework/SCADA Git 修订、干净源码、共用契约测试和禁止跳过的发布检查继续保留。
新增或升级模型/协议需更新矩阵并完成双方回归；运行中滚动升级、跨模型迁移与多版本矩阵
尚未验收。Forward 持久归属登记升级需要显式离线迁移，不能静默恢复第二配置写入口。

Web 长期路线统一为 TypeScript + React/Vite，与已有 Forward 正式管理端一致；SCADA
当前原生 JS 首切片按业务切片渐进迁移，不重写已验证的身份、工作区分流与发布状态机。
需求中的 Vue3 是实现建议，此 ADR 收敛实现选择，不改变统一 Web 三工作区的产品要求。

先复用 `@powercomm/communication-inputs/v1` 的无框架字段 schema 和执行校验：
SCADA 通过 Qt Resource 装配同一源码，Forward 通过版本化 npm 本地包导入，不复制后分叉。
端口、公共地址、IOA 的约束已实际接入；SCADA 与 Forward 当前公共地址上限差异明确保留。
测试覆盖数值类型、边界与实际客户端拒绝路径。浏览器校验不替代服务端校验/授权。

共享边界不包括会话令牌、权限上下文、正式配置权威、工程发布流程或协议运行对象。
后续通道/点表/诊断组件在相同字段与交互已稳定后按版本化包逐步提取；两个产品的导航与
身份入口仍由各自外壳负责。暂不创建通用插件平台，也不宣称已有整套共享 UI。

当前矩阵、检查命令与升级限制见 [兼容说明](../../contracts/compatibility/README.md)。
