# SCADA 告警恢复边界验证记录

日期：2026-10-12｜状态：本切片构建、实库与浏览器验证通过｜成熟度：`ModuleMaturity::Skeleton`

本增量承接 [隔离历史重建](SCADA告警隔离重建验证记录.md)，补上点值快照与持久 SOE 游标的可信映射。采集仍为唯一 Forward，Framework 继续外部链接，不复制协议对象或再次连接设备。接口先登记于 [恢复边界契约](../../contracts/alarm/v1/boundary.md)，新增能力 `alarmRecoveryAnchorV1`；旧点流续传与 `RecoveryBoundary` v1 不改变语义。

## 1. 同一顺序与持久游标

此前 `ManagedPointSource` 与 `SoeEventCollector` 分别订阅 PointRuntimeStore，两个订阅之间没有原子交付顺序。现在可支持的纳管工程由同一个来源回调先交接原 SOE 捕获，再更新当前点流；独立 SOE 采集与不能使用该点流的工程保留原采集边界。捕获在运行启动前装配，避免运行开始后才订阅。

冻结 PointStreamJournal 快照后，同一 owner turn 立即向 SQLite 工作线程排入 FIFO 游标请求，保留已冻结字节，后续输入进入既有有界增量缓冲。游标不是状态缓存或普通 probe：它读取事务内的事件流 ID、确认起点、下一序号和失败代次，校验已保留区间连续性，并能事务建立尚无事件的空流。没有修改 SQLite schema 或把 Forward 接到 SCADA 业务库。

每次运行捕获装配生成 `captureId`。投影、入队、持久队列操作或运行诊断失败使捕获资格失效；配置、来源代次、捕获身份、会话变化和超时取消边界。运行诊断覆盖生产 ingest 的队列拒绝，仍不能证明设备未上报的事件或外部直接 Store 调用被拒绝之前的历史。

能力只对全 IEC104 纳管快照声明；IEC61850 或混合来源沿用既有点值/SOE 路径。覆盖固定为 `soeOnly`，只包含实际接受并捕获的 SOE，普通当前值、所有品质变化及延时规则输入完整性尚未证明。

## 2. 接收校验与持久回执

Forward 在快照之后发送 `AlarmRecoveryAnchor`，携带当前会话、工程修订、点流/快照 ID、分块摘要、点流序号和持久事件范围。首个点值增量需要快照 received ACK 与精确边界持久 ACK 都已满足；边界 ACK 不删除 SOE 队列、不改变 DataAck 等级。

SCADA 只接受已认证且协商能力的当前会话，与刚安装的不可变完整快照逐项核对身份、修订、序号及摘要。协商会话同一工程只允许一个初始快照和边界；第二次 BeginPointSnapshot 要求重建 TLS 会话，防止沿用旧边界放行新点流。边界在途时不能发送新的配置准备或实际状态查询。

ForwardIngress 用有界工作池异步持久化，提交完成后在 owner 线程再次核对会话与快照再回执。停止/换代丢弃过期回调，容量拒绝、持久失败或提交未知撤销会话，没有“收到边界即保存成功”的路径。

`MySqlAlarmRecoveryAnchorRepository` 事务加锁生效工程/已发布修订，逐点重核启用来源、节点、通道、协议类型及原规则指纹清单；完整点集合由 TLS 的已发布归属表和快照验证器负责，仓储不另做全工程无界扫描。父记录和按点索引证据原子提交，摘要保护父头、快照和点/规则索引；相同证据重试消重，修改证据的重试拒绝。

新空事件流从 1 开始，不造出已收到的数据；如果 Forward 已删确认前缀而 SCADA 当前保留水位更低，查询明确报告缺口，快照不被解释为补齐了离线事件。

| 边界 | 显式限制 |
| --- | --- |
| wire anchor | 16 KiB、严格 18 字段；持久 ACK 严格 10 字段 |
| 快照 | 4096 点，编码最多 8 MiB；单点索引最多 32 KiB |
| 原规则 | 每个节点快照最多 256 条原启用规则 |
| 声明补发范围 | 最多 10000 条，含空范围；不代表源事件完整性 |
| Forward 缓冲 | 复用 4096 点增量、256 待写与 64 队列请求限制；超限/失败取消边界，不合并原 SOE |
| SCADA 边界持久任务 | 最多 16 个在途任务；拒绝/失败撤销对应会话，pending/rejected/failed 纳入健康检查 |
| 查询 | 复用告警 HTTP 16 个在途任务，单页 1～100 个目标点边界，有稳定 ordinal 游标 |

连接由执行任务线程创建、使用和释放；生产连接/读/写默认 3/5/5 秒，仓储事务检查 10 秒预算。上述是实现限额，没有容量或长稳结论。

## 3. 按点归档与恢复资格

`GET /api/v1/alarms/anchors` 必填工程与稳定点 ID，读前及返回前按同一角色绑定核验当前 `alarm.read` 与点范围。索引查询只读取目标点及其原规则指纹，不返回其他点、规则或总量。页面分别展示原快照/规则、声明事件范围、SCADA 已入库水位、告警消费者位置和 pending/covered/gap。

`covered` 只表示声明的 retained SOE 范围已在 SCADA 持久输入中，不表示告警已完成，更不表示全输入恢复完整；响应明确 `complete=false`。当前活动态与确认继续走既有实时管线，归档边界不安装当前状态，不发声音、通知或设备动作。

三库同步 v23 父表/点索引迁移输入。`alarm.recoveryAnchors` 参与 FullBackup，保存快照与原规则映射；普通导入/克隆验证后丢弃，备份解码始终陈旧。仅有包记录参与器，不声称 ZIP/ZIP64 一致备份任务或三库矩阵完成。

## 4. 验证

环境为当前工作树、Ubuntu 24.04 / GCC 13.3 / Qt 6.10.0 Debug / MySQL 8.0.46 / 本机 Chrome。真实数据库和浏览器运行器只创建一次性回环实例及 IEC104 模拟设备，不操作现场或既有业务数据库。

| 检查 | 结果 |
| --- | --- |
| 完整 linux-scada 构建 | `cmake --build --preset linux-scada -j4` 通过 |
| 独立 linux-forward 构建 | `cmake --build --preset linux-forward -j4` 通过，配置明确 `SCADA=OFF, Forward=ON`；Forward 未链接 SCADA 告警/身份/工程业务目标 |
| SCADA/Forward 所选回归 | 排除同期图形枚举用例后 76/76 通过，11.71 秒；包含全部 SCADA unit/Web、Application 及四个受影响 Forward 目标。扩大到 77 项时，图形 `powercommscada_web_screens_model` 因契约新增 drawicon 枚举尚未与前端 kinds 同步失败；本增量未修改该图形实现 |
| 恢复边界领域/契约/归档 | 9 项业务用例通过，含旧 EndPointSnapshot hex 摘要与新边界原始字节的接口衔接回归、独立序号、严格字段、当前快照匹配、包往返及陈旧恢复 |
| HTTP / Web 权限与按点视图 | HTTP 27 项业务用例通过，本轮新增 6 项；Web 16 项通过，本轮新增 5 项。覆盖查库前/返回前撤权、同一绑定范围、严格查询、目标点证据及 `complete=false` |
| Forward 顺序、持久游标与精确回执 | 新增 3 项队列/共享捕获用例及 1 项综合 TLS 用例通过；综合用例覆盖点 ACK 单独不足、精确边界 ACK 后放行、不清理 SOE、错误回执/超时/代次变化/投影失败取消。既有 IEC61850 用例通过 |
| 真实 MySQL 边界事务、原规则/点归属、失败/重试、点范围、水位和归档 | `--only-anchor-test` 通过：1 项综合业务用例，含 Qt 前后置 3 passed / 0 failed / 0 skipped，4451 ms；验证原子回滚、当前生效版本、原规则与来源、重试消重、点/工程隔离、独立水位、缺口、摘要篡改和备份陈旧。既有规则、运行态、隔离重建实库回归亦在 v23 上通过 |
| Chrome 模拟 IEC104 边界回执、原快照/规则、独立水位、二次发布与重启 | 生产两进程与真实临时 MySQL 链路通过；按点归档保留原值/规则、输入与消费者位置分离，确认不变，发布换版及双方重启后原边界唯一且保留原修订，退出后查询 401；同时保留 9 条唯一 SOE、6 条事件历史及 Forward 队列排空的既有断言 |
| 契约/语法及 git diff --check | 三份新 JSON 契约解析、Python 运行器与浏览器脚本语法检查、`git diff --check` 通过 |

复现本切片：

```sh
cmake --build --preset linux-scada -j4
cmake --build --preset linux-forward -j4
ctest --preset linux-scada \
  -R '^(powercommscada_unit_|powercommscada_web_|powercommscada_integration_application|powercommforwarder_(runtime_tests|durable_event_queue_tests|iec61850_soe_tests|scada_managed_iec61850_tests))' \
  -E '^powercommscada_web_screens_model$' --output-on-failure -j4
python3 tests/tools/run_alarm_rule_mysql.py --build-dir .build/linux-scada --only-anchor-test
POWERCOMMSCADA_LOOP_EVENTS=1 python3 tests/tools/run_minimal_loop.py \
  --build-dir .build/linux-scada --only-browser --alarms \
  --browser /opt/google/chrome/chrome
```

浏览器联调发现旧快照结束接口以 64 字节 hex 文本表示摘要，而新边界领域值使用 32 字节原始摘要。安装快照时统一 `fromHex()` 后重验完整浏览器链路，领域回归固定该跨接口行为。MySQL 夹具的 JSON 绑定改为 UTF-8 字符串，当前版本冲突改用另一有效已发布修订，避免夹具先违反数据库 active 工程约束。

完整输入覆盖、可信起始检查点播种、隔离重建状态核对与安装、告警消费者 `targetCommitted`、通知和完整包任务仍待后续。国产库、现场设备、容量及 72 小时长稳另行验收；告警模块保持 Skeleton，完整 T59～T61 / P4 / M2 均未关闭。
