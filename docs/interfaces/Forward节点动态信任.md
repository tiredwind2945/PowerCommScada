# Forward 节点动态信任

详细字段和失效契约见[节点信任 v1](../../contracts/forward/v1/node-trust.md)。启用是在既有 `forwardIngress` 配置中添加 `"nodeTrustMode": "database_v1"`；原有证书路径、注册节点及身份数据库仍必需，不新增页面确认。

正式 `Application` 使用 `createMySqlForwardNodeTrustRuntime` 组装仓储工厂，传入认证工作线程的独占租约证明；启动时同步核对登记集合，运行后由单后台线程刷新。只有证据读取失败会使启动失败；合法的缺失/关闭凭据允许服务启动，但相应节点不能连接。`ForwardIngress` 为每次握手获取当前代次的证明，`ForwardTlsSession` 持有该证明直到断开。

```mermaid
sequenceDiagram
    participant M as 内部身份维护
    participant T as 节点信任缓存
    participant D as 节点身份数据库
    participant S as TLS 会话
    M->>T: 获取变更栅栏
    T->>T: 失效旧证明，拒绝后续交接
    M->>D: CAS 写凭据/授权及审计
    M->>T: 释放栅栏
    T->>D: 后台重读当前版本
    D-->>T: 事务后凭据及授权
    S->>T: 原证明检查
    T-->>S: 拒绝旧代次
    S->>S: 关闭，恢复后重新握手
```

数据库故障、停机、租约失效及迟到回调都不重开旧会话。未改动现有服务启动配置，未提供绕过人类发布/控制授权的接口。实测范围见[验证记录](../verification/节点动态信任与TLS撤权-2026-11-03.md)。
