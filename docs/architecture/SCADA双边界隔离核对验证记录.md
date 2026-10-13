# SCADA 双边界隔离核对验证记录

日期：2026-10-12｜状态：本切片构建、实库与浏览器验证通过｜成熟度：`ModuleMaturity::Skeleton`

本增量接续 [恢复边界](SCADA告警恢复边界验证记录.md)，将已归档快照用于原规则隔离计算与终点核对。组织上参考 EV8000-belta 的 `vobs/app/alarm/alarm_srv` 告警处理、确认处理和输出分工；实现仍遵循本仓 `alarm` 纯领域计算、Repository 数据访问、`app` 授权装配与 Web 展示边界，不复制旧数据库或协议对象。

## 1. 边界方向与原证据

快照是 `eventNextSequence` 前已捕获输入的终点，不能用最新快照补算之前的变化。本切片从起始快照建立隔离基线，重算 `[start.eventNextSequence,end.eventNextSequence)`，再比较结束快照。两个边界必须同工程/稳定点/节点、原修订、事件流和 `captureId`，原点绑定和原规则指纹集合一致；来源代次变化报告缺口。Forward 现行连接每次生成新 instanceId，因此实例、TLS 会话、点流与快照 ID 可不同；运行捕获身份承担这一段连续性约束。

原规则和快照从 v23 带摘要的目标点索引读取，按精确 ordinal 取证。只读事务重核调用者的边界证据，再私下读取整个事件流的受限序号窗口，以保留其他点占据的序号；返回计数、规则和转换仅属于获授权目标点。不存在全工程点表扫描或把 SQL 句柄传给业务模块。

## 2. 隔离计算与不能推断的状态

首版只计算没有延时和回差的可确定原规则。起始快照已有异常只建立隔离现态，不补造历史激活；其后恢复引用 `snapshot` 来源的稳定发生身份。区间内激活引用原事件的稳定身份。源代次改变、绑定/类型错误、接收时间回退、坏质量、修订变化与连续序号缺口明确呈现，不能跨缺口生成转换。

延时计时和回差状态不足分别报告 `DelayStateMissing` / `HysteresisStateMissing`。点证据比较保留类型、原质量、来源代次及源/接收时标；候选和终点并列，不以结束快照覆盖候选资料。即使一致，仍为 `coverage=soeOnly, complete=false, installable=false`，不能证明普通当前值、全部品质变化、延时输入或设备未上送历史完整。

计算每次重新读取原证据，不持久化新实体，不推进 `alarm-events-v1`，不写当前活动态、确认、已有历史记录或执行资格，也不发送声音、通知或设备动作。v23 迁移和既有 FullBackup 参与器继续保存原边界、输入及规则，本切片没有新增库表或包记录。

## 3. 入口与限额

[双边界核对契约](../../contracts/alarm/v1/anchor-replay.md) 与 [响应 schema](../../contracts/alarm/v1/anchor-replay.schema.json) 先登记 `GET /api/v1/alarms/anchor-replay`。此读取动作复用权限字典中的 `alarm.read`，查询前与返回前按同一角色绑定核对目标点范围，并再次确认工程未禁用。原修订归档不要求它仍是当前 activeRevision。

运行页从已查得的同点边界选择起止记录，展示原条件、候选/结束快照、隔离转换和缺口；切换工程/点、401/403 或查询失效清除旧核对结果。没有安装恢复状态或确认预览记录入口。

| 项目 | 限额 |
| --- | --- |
| 原事件窗口 | 最多 1000 个输入、8 MiB 原字节 |
| 原规则 | 最多 256 条目标点规则 |
| 输出 | 最多 4096 条转换、4096 条缺口、4 MiB 响应 |
| HTTP | 复用 16 个在途任务的受限池 |
| 数据库 | 连接归属执行线程；生产默认连接/读/写 3/5/5 秒，读取事务 10 秒预算 |

浏览器第一次复核在二次发布后、尚未调用新核对入口时出现多条 `QMYSQLDriver::qServerInit` 失败，随后 SCADA double-free 退出；第二次复核也出现初始化失败，但继续到选择器定位阶段。没有取得首个退出的堆栈，不能将 double-free 的具体堆位置认定为已证明。

核对本机 Qt 6.10.0 源码 `qtbase/src/plugins/sqldrivers/mysql/qsql_mysql.cpp` 1083～1150，驱动构造/析构使用未同步的普通全局连接计数，计数归零会结束客户端库。本机插件实际链接 `libmysqlclient.so.21`。Qt SQL 注册表持有数据库副本，仓储释放局部句柄后，驱动最终在 `removeDatabase()` 内析构；`addDatabase()` 则在 Qt 注册表锁之前构造驱动。并行仓储创建/销毁在这一层存在明确数据竞争，即使身份后端保留连接也不能避免计数更新丢失。

新增适配器私有 `MySqlDriverRegistration`，只用同一个互斥锁串行驱动注册/移除，19 个既有适配器文件的 38 处调用统一经过它。连接打开、查询、关闭和事务继续各自线程执行，不借出连接、不串行所有 SQL，也不修改 Qt 或 Framework。实库追加 8 个同时起跑线程 × 30 轮、每轮两种生产仓储的创建/查询/销毁，核对消费者位置、版本及状态字节不变。本修复消除该源码已证实的竞争；浏览器重验结果按下表记录，不额外宣称已还原首次崩溃堆栈。

## 4. 验证

测试使用 Ubuntu 24.04 / GCC 13.3 / Qt 6.10.0 Debug、一次性回环 MySQL 8.0.46、Chrome 及 IEC104 模拟设备；不访问现场或既有业务数据库。

| 检查 | 结果 |
| --- | --- |
| 构建和受影响回归 | 完整 `linux-scada` 构建通过；所选 SCADA unit/Web/Application 与四个 Forward 目标 83/83 通过，12.28 秒。首次扩大回归时同期图形组件用例失败，最终同范围全部通过 |
| 纯领域原规则、序号窗口、缺口与稳定身份 | 17 项业务用例通过；含 Qt 前后置 19 passed / 0 failed / 0 skipped，188 ms。覆盖不同实例配对、起始快照不补造激活、快照来源恢复、其他点序号占位不泄漏、原规则变化、缺口不跨越、品质/代次/时钟/绑定/类型/修订、终点不覆盖候选、稳定身份、伪造枚举/计数及容量 |
| HTTP / Web 范围、撤权及响应核验 | HTTP 33 项业务用例通过，本轮新增 6 项；Web 21 项通过，本轮新增 5 项。覆盖同一绑定点范围、查询/工程复核期间撤权、跨保留原修订、404/409/413、伪造报告拒绝、严格布尔与原规则/转换关联、切换结果清除 |
| MySQL 原归档按点取证、连续范围及不推进消费者 | 四组真实 MySQL 8 告警规则/运行态/隔离重建/边界综合回归均通过，无跳过；分别 9379 / 4603 / 4985 / 12573 ms。边界用例覆盖精确点/工程/ordinal、摘要篡改及伪造视图、不同捕获 Conflict、空/缺失/连续窗口、1000 条和 8 MiB 拒绝、消费者不变；8 线程 × 30 轮 × 两种生产仓储的并行生命周期回归通过 |
| 生产两进程 / Chrome 双边界核对 | 真实 MySQL 探针与生产 SCADA/Forward 模拟 IEC104 链路通过。页面选择不同 TLS 实例但同捕获/原修订的两个边界，候选与终点原规则条件一致，明确 SOE 覆盖不足且不可安装；前后当前活动/确认/发生身份及状态行版本不变。重复核对和双方再次重启后转换 ID 不变，退出会话后核对 401；保留 9 条唯一 SOE、6 条事件历史及 Forward 队列排空断言 |
| 契约、语法及 diff 检查 | 实际生产报告经 `validate_alarm_anchor_replay.py` 通过本地 JSON Schema、目标点/区间/唯一身份检查；新 schema 自校验、Python/浏览器脚本语法及 `git diff --check` 通过 |

复现最终增量：

```sh
cmake --build --preset linux-scada -j4
ctest --preset linux-scada \
  -R '^(powercommscada_unit_|powercommscada_web_|powercommscada_integration_application|powercommforwarder_(runtime_tests|durable_event_queue_tests|iec61850_soe_tests|scada_managed_iec61850_tests))' \
  --output-on-failure -j4
python3 tests/tools/run_alarm_rule_mysql.py --build-dir .build/linux-scada \
  --runtime-test --recovery-test --anchor-test
POWERCOMMSCADA_LOOP_EVENTS=1 \
POWERCOMMSCADA_ALARM_REPLAY_ARTIFACT=/tmp/powercommscada-alarm-replay/report.json \
python3 tests/tools/run_minimal_loop.py --build-dir .build/linux-scada \
  --alarms --browser /opt/google/chrome/chrome
python3 tests/contracts/validate_alarm_anchor_replay.py /tmp/powercommscada-alarm-replay/report.json
```

最终浏览器正常完成发布、双边界核对、重启、撤权和优雅停止，未再次遇到上述初始化失败/异常退出。选择器添加明确可访问名称后精确页面定位通过；没有接口拦截、页面状态注入或预置已发布工程。上述短测不代表已完成多线程容量或长稳验收。

完整输入保留、包含延时/回差/确认的可信起始告警检查点、隔离状态安装、消费者 `targetCommitted`、通知和完整工程包任务仍待后续；国产库、现场设备、容量与长稳没有新增实测结论。完整 T59～T61 / P4 / M2 仍未关闭。
