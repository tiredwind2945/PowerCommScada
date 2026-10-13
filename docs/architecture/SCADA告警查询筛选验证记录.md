# SCADA 告警查询筛选验证记录

日期：2026-10-13（北京时间）。接续 [边界检查点增量](SCADA告警边界检查点验证记录.md)，继续用户指定的告警模块。参考 EV8000-belta 的告警处理/确认、事件历史存储、查询适配与编辑界面分工；保持本仓领域、Repository、HTTP 和统一 Web 分离，未复制外部 Framework 或重新采集设备。

## 1. 交付范围

当前已授权状态增加活动、确认、判定三条件 AND 显示筛选。非同步始终为不确定；“未确认”包括没有发生实例的正常记录，筛选不改变当前状态或确认资格，计数只来自已授权集合。

新增 `GET /api/v1/alarms/history`，按稳定逻辑点查询保留的真实激活、恢复和人工确认，可跨原已发布修订及规则，或指定原修订/规则/转换类型。旧 `/events` 当前修订单规则查询、`/recovery` 隔离重建及 v1/v2 核对保持语义。查询不要求旧规则仍存在于当前修订，不写当前状态、确认、消费者或任何通知/设备动作。

时间依据明确为处理时间（默认）或原点输入接收时间，窗口 `[from,through)` 最多 31 天。确认实际操作时间是 processedTime，它沿用的点输入接收时间可能更早；不以源时间替代任何时标。每条响应包含完整原规则、发生与转换 ID、操作者、类型化点值、原始质量，以及源/接收/处理时间。

查询前及返回前按当前同一角色绑定核验 `alarm.read` 与点范围，并重核工程未停用。SQL 先经原发布规则限定目标点，再逐行核验完整原规则指纹、关联列与载荷归属。后端或客户端误返异点、非法类型/序号/游标/扫描计数均拒绝。

## 2. 扫描与持久化边界

按不可变 ordinal 升序扫描，最多实际消费 256 个目标点候选、8 MiB 原载荷，返回最多 100 条/4 MiB。SQL 设 5 秒执行上限，QDeadline 与线程归属校验保留；最多 16 个 HTTP 在途任务、2 个仓储工作线程。SQL 为匹配目标点仍可能检查额外索引/规则行，不能把结果扫描上限宣称为数据库容量或全工程扫描量证明。

scannedThroughOrdinal 为最后实际消费位置；未消费的预算外候选留到下一页，nextAfterOrdinal 指向该消费位置。过滤后的空页可续读，不能据此称没有历史；无候选时游标等于请求位置且没有继续位置。条件编辑清空旧结果及续读条件，下一页复用冻结条件，只改变游标；页面不自动无限扫描。各页即时读取，没有跨页一致快照或总量声明。

v25 仅添加 `alarm_transitions(project_id,ordinal,config_revision,rule_id)` 查询索引，三库同步输入；原实体、载荷和 FullBackup 参与器不变，不新增派生时标列、回填或包格式。MySQL 通过真实迁移/查询验证后登记；KingbaseES/DM 仍仅迁移输入，不声明真实适配可用。

正式字段见 [历史契约](../../contracts/alarm/v1/history.md)、[查询 schema](../../contracts/alarm/v1/history-query.schema.json) 和 [响应 schema](../../contracts/alarm/v1/history-response.schema.json)。

## 3. 验证

环境：Ubuntu 24.04、GCC 13.3、Qt 6.10.0、CMake 3.28.3、Debug `linux-scada`、MySQL 8.0.46、Chrome `/opt/google/chrome/chrome`。使用新建临时 MySQL 数据目录、随机回环端口和模拟 IEC104，结束关闭并清理，不使用既有工程库或现场设备。

```sh
QT_ROOT=/home/epacs/Qt/6.10.0/gcc_64 cmake --preset linux-scada
cmake --build --preset linux-scada -j 4
ctest --preset linux-scada -R '^(powercommscada_unit_|powercommscada_web_|powercommscada_integration_application|powercommforwarder_(runtime_tests|durable_event_queue_tests|iec61850_soe_tests|scada_managed_iec61850_tests))' --output-on-failure -j 4
python3 tests/tools/run_alarm_rule_mysql.py --build-dir .build/linux-scada --runtime-test --recovery-test --anchor-test
POWERCOMMSCADA_LOOP_EVENTS=1 POWERCOMMSCADA_ALARM_HISTORY_ARTIFACT=/tmp/powercommscada-alarm-history/report.json python3 tests/tools/run_minimal_loop.py --build-dir .build/linux-scada --alarms --browser /opt/google/chrome/chrome
python3 tests/contracts/validate_alarm_history.py /tmp/powercommscada-alarm-history/report.json
```

新增领域 7 个业务用例覆盖 int64 时标极值及无溢出窗口、纳秒半开边界、确认实际处理/原接收时间差、旧修订、过滤空页续读、越范围/错序/重复/不可能扫描计数拒绝，以及 decimal/raw 质量/不可信源时标无损。新增 7 个 HTTP 与 7 个 Web 用例覆盖严格参数/响应、同绑定点范围、返回前撤权、工程停用、跨原修订和空页游标、显示筛选与状态分离。

完整 SCADA 配置/构建与 Web 生产资源构建通过；所选 97/97 CTest 通过，13.05 秒，包括新增领域/HTTP/Web 与现有应用及 Forward 回归。首次编译补齐原规则编码声明的直接 include 后统一构建通过。

真实 MySQL 四组通过：规则 8466 ms、运行及历史查询 9994 ms、隔离恢复 7122 ms、边界/检查点 14066 ms。新增查询用例覆盖原/当前发布修订、已禁用旧规则保留、其他点/工程及草稿排除、两种时间依据与确认时间、同刻多转换分页、可选过滤、256 条空匹配扫描续读、载荷与原指纹不符拒绝、只读计数/线程及四列索引。空库迁移至 v25 并重复执行无额外迁移；保留此前 QMYSQL 多线程连接生命周期专项回归。测试耗时不是容量或查询性能承诺。

完整 MySQL 探针与真实 Chrome 闭环通过。浏览器通过可见选项卡和控件验证当前三条件筛选不改状态，换版后原确认/激活/恢复仍可读，切换两种时间依据并保留完整原规则与三种时标，单条分页不丢不重；双方重启后原转换 ID 稳定，退出后历史查询为 401。核对前后当前活动、确认、发生及状态行版本保持，原 v1/v2 隔离核对继续通过。生产链路保留 9 条唯一 SOE 和本次 7 条原来源事件历史，Forward 持久队列清空；该样本计数不作完整输入覆盖声明。

实际生产历史响应为 6455 字节、原 `loop-revision` 4 条转换（恢复/激活/确认/恢复），扫描数 4。本地正式 Draft 2020-12 schema、完整原规则/点范围、选定时窗和扫描游标检查通过；同轮捕获的 v2 检查点响应正式 schema 也通过。两个新增 schema 结构、JS/Python 语法及 `git diff --check` 通过，不拦截 API 或注入业务状态。共享树中的并行画面/数据模块变更保留，不作为本告警切片的交付声明。

## 4. 未关闭范围

REQ-ALM-03 仅推进状态、点、原规则/版本、转换类型与时间检索。等级、站点、设备筛选、画面/诊断定位、批量确认、权限化搁置、声音和导出仍待建设。大窗口高效查询、保留清理、一致快照、完整补发/延时/状态安装、targetCommitted、国产库、完整包任务及容量长稳均分别验收；模块继续 Skeleton，完整 P4/M2/T59～T61/T65 未关闭。
