# PowerCommSCADA 架构 Wiki

[项目简介与截图](../../README.md) · [English portfolio](../../README.en.md) · [源码架构视图](../architecture/架构视图.md)

PowerCommSCADA 面向变电站采集转发、电力辅控和集控。三种业务共用一个 React Web 应用和点表维护组件；现场协议由 Forward 进程处理，SCADA Server 负责工程、授权及运行数据服务。通信和运行编排复用外部 PowerCommFramework，不在 Web 或中心服务中再实现一套协议栈。

## 按你关心的问题阅读

| 问题 | 章节 |
| --- | --- |
| 三套业务为何能共用 Web？中心和节点怎样划分？ | [01 · 总体架构与模块边界](01-architecture.md) |
| 一个现场点从设备到点表、上级系统和历史库走哪几条路？ | [02 · 采集、转发与实时数据](02-data-flow.md) |
| 为什么「已保存」「已发布」和「节点已生效」要分别核对？ | [03 · 工程配置与发布](03-publication.md) |
| 预置、直控、协议回执和独立反馈有哪些不同？ | [04 · 控制、权限与故障边界](04-control-and-trust.md) |
| 怎么部署、排障，以及哪些能力有实测记录？ | [05 · 部署、运维与验证](05-operations-and-qa.md) |

## 一张图看清主链路

```mermaid
flowchart LR
    IED["现场设备 / IED"] -->|"IEC 104；纳管模式也支持 IEC 61850 MMS"| F["Forward：采集、映射、转发"]
    F -->|"IEC 104 数据上送"| M["上级系统"]
    F -->|"纳管双向 TLS：点值、SOE、运行状态"| S["SCADA Server：工程、授权、运行数据"]
    S -->|"纳管双向 TLS：配置发布、已授权控制"| F
    S <-->|"HTTP / WebSocket"| B["React Web"]
    S --- DB[("MySQL：纳管业务")]
```

普通采集转发模式不走图中的纳管中心路径。本机 Web 通过 Unix 套接字管理 Forward，使用 SQLite 保存本机配置。纳管控制必须从已认证的中心入口进入；**上级明文 IEC 104 只收数，并未开启下令**。

## 推荐的 5 分钟阅读路线

1. 在 [项目 README](../../README.md) 看实时点表和辅控站区截图。
2. 顺着 [数据流](02-data-flow.md) 看同一逻辑点如何服务不同消费者。
3. 看 [发布](03-publication.md) 与 [控制](04-control-and-trust.md) 的失败场景；这是区分「配置写进了数据库」和「系统可以信赖结果」的关键。
4. 到 [验证索引](../verification/README.md) 检查测试条件、样本和原始证据。隔离测试、现场投运与正式交付分别核验。
