# Forward 协议控制 TLS 联合验证（2026-10-18）

## 实现范围

`ManagedScadaTlsClient` 将已有 `ProtocolControlExecutor` 装入认证 TLS 会话，接收协议命令、发送选择/执行阶段授权挑战、校验回应并上送持久执行结果。使用外部 Framework App 0.8 的 IEC104 分阶段门面和 Forward 专用 SQLite 日志；未新增 SCADA 实体、数据库迁移、用户动作或工程包格式。

日志路径须在连接前显式设置；协商 `controlProtocolV1` 同时要求 `controlContextV1`。普通 Forward CLI 和中心 Application 不声明协议执行能力；没有路径时拒绝开启。原命令与执行摘要保持不变，接收、各阶段授权及发送前重新核对当前会话、修订、来源绑定、质量和实际通道代次。来源代次与通道代次分别校验。

每会话仅一条未决命令，无追加执行队列；执行期间拒绝插入模拟控制与配置准备、激活、状态查询。阶段授权等待上限1500ms；过期、错误关联或拒绝授权不继续发送。断线先撤销授权等待，再停止执行器并回收其专用工作线程。已完成命令重投不发新帧，本次没有两阶段授权时返回待查证，不能伪造本次完成。

当前只接受人类主体离散命令；自动主体、设定值和独立反馈目标暂不接入协议执行。

## 验证环境与结果

Linux、Qt 6.10.0，`linux-forward` 与 `linux-scada` 两配置构建。仅回环地址上的真实 TLS 连接与 IEC104 TCP 模拟服务，日志使用临时 SQLite；没有连接现场设备。中心授权由测试夹具响应，未装配生产 SCADA 派发/IAM/MySQL 流程。

`RuntimeTests::managedProtocolControl` 数据行：

| 场景 | 验证结果 |
| --- | --- |
| 正常及重复命令 | 正常只发送选择、执行两帧；重投无新增帧，结果待查证 |
| 执行阶段撤权 | 只发送选择帧，持久结果未知 |
| 执行阶段断线 | 不发送执行帧，重开日志为结果未知，不自动续发 |
| 错误执行授权摘要 | 不发送执行帧，持久结果未知 |
| 选择授权超时 | 零命令帧，持久拒绝 |
| 执行期间插入配置消息 | 关闭会话，不发送执行帧，重开日志为结果未知 |
| 未开放的独立反馈目标 | 零命令帧 |
| 默认无日志路径 | 不开放协议执行，零命令帧 |

两配置各8个数据场景，加初始化/清理各 **10 passed、0 failed、0 skipped**。独立 Forward 的 runtime、protocol_control_executor、protocol_control_repository 三组 CTest **3/3通过**，总耗时23.39秒。

复现：

```bash
cmake --build --preset linux-forward --target powercommforwarder_runtime_tests -j3
cmake --build --preset linux-scada --target powercommforwarder_runtime_tests -j3
LD_LIBRARY_PATH=/home/epacs/Qt/6.10.0/gcc_64/lib .build/linux-forward/tests/forward/powercommforwarder_runtime_tests managedProtocolControl
LD_LIBRARY_PATH=/home/epacs/Qt/6.10.0/gcc_64/lib .build/linux-scada/tests/forward/powercommforwarder_runtime_tests managedProtocolControl
ctest --test-dir .build/linux-forward -R 'powercommforwarder_(runtime_tests|protocol_control_executor_tests|protocol_control_repository_tests)$' --output-on-failure
```

首次新增测试编译因 `restore` 的 QStringView 参数使用窄字面量失败，改为 UTF-16 字面量后重建通过。日志位于本机 `/tmp/managed-protocol-test-build.log`（首次失败）、`/tmp/managed-protocol-test-build2.log`、`/tmp/managed-protocol-tests.log`、`/tmp/managed-protocol-regression.log`、`/tmp/managed-protocol-scada-build.log`、`/tmp/managed-protocol-scada-tests.log`；临时日志不随仓库提交。

## 剩余边界

中心仍需把上下文查询、持久发送意图、当前权限工作线程、阶段授权与结果/断线审计组成应用流程。`ControlService` 仍拒绝协议目标，未增加生产启用开关。自动场景协议执行、独立反馈核查、Windows、现场互操作与容量验收未完成。`protocol_completed` 只表示协议回执完成，不代表设备物理动作已经核实。

接口见[协议控制中心 TLS 会话](../interfaces/协议控制中心TLS会话.md)。
