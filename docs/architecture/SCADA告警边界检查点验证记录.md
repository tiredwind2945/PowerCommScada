# SCADA 告警边界检查点验证记录

实施：2026-10-12；收尾验证：2026-10-13（北京时间）。接续 [双边界只读核对](SCADA双边界隔离核对验证记录.md)，按用户指定继续告警模块。保持 EV8000-belta 的值处理、告警服务、持久归档及人机查询职责分离；业务实现留在本仓模块，Framework 和独立 Forward 采集进程边界不变。

## 1. 结果与语义

新增不可变同步后检查点及只读核对 v2。告警 FIFO 先完整提交同步边界，再冻结每条原规则的运行状态；仓储重核已发布修订、完整规则集、原点证据、运行行版本和完整字节，单事务归档 anchor、点索引及全部检查点。首个增量仍等待精确归档 ACK。确认、陈旧或换版先改变状态时安全拒绝归档，不能换取最新状态补配；v23 旧 anchor 保持 `StateCheckpointMissing`。

`postBoundary` 表示本次同步后真实基线。源码核对及领域用例确认：`prepareBoundary`、`prepareStale`、`restoreStale` 清除旧 pending；新边界可能按快照点的原 `receivedTime` 重建 pendingSince，不能称为断线前计时连续。归档保存实际 pending 和确认原证据；历史 synchronized 位只是当时事实，实时恢复仍调用独立的陈旧路径。

`GET /api/v2/alarms/anchor-replay` 从冻结 active 播种零延时回差，保留真实起始发生与确认，区间内激活使用稳定隔离身份。checkpoint 来源恢复可引用合法非哈希旧发生 ID；不同来源的发生 ID 不按字符串比较设备状态。确认变化明确报告，延时或输入阻断时同一真实发生的原确认差异也独立保留。延时仍 `unsupported`，只展示原起止 pending；旧记录缺失不回退到当前状态或快照猜测。

页面并列原起止检查点与候选摘要，校验选中边界、身份、点流游标和完整点证据。v1 路由、报告 schema 与无回差快照核对语义保留。读取前及返回前仍核验当前同一 `alarm.read` 绑定与目标点范围；隔离核对不写状态、人工确认或消费者位置。

真实浏览器发现旧身份 Cookie 只覆盖 `/api/v1`，导致 v2 不能携带会话。新 Cookie 路径为 `/api`，Secure/HttpOnly/SameSite 不变；登录和成功 `me` 清旧路径并设置新路径，退出/无效会话清两路径，重复同名 Cookie 仍拒绝。浏览器用原服务端签发令牌重现旧路径，仅修改 Cookie 存储来测试正常 `me` 迁移；没有伪造登录、授权或业务状态。

所有结果固定 `coverage=soeOnly, complete=false, installable=false`。点证据/端点一致也不证明中间普通值与品质完整，不授予同步、安装或控制资格，不触发通知/动作。正式字段见 [v2 契约](../../contracts/alarm/v2/anchor-replay.md) 与 [响应 schema](../../contracts/alarm/v2/anchor-replay.schema.json)。

## 2. 持久化与预算

v24 新增 `alarm_recovery_checkpoints`：anchor/rule 唯一，按工程/逻辑点/ordinal 查询，保留原完整状态、规则指纹、行版本与 SHA256。MySQL 已运行迁移和仓储回归；KingbaseES/DM 同步表与独立索引输入，未在真实国产库验证。

`alarm.recoveryCheckpoints` v1 仅参与 FullBackup，依赖 `alarm.recoveryAnchors`、`alarm.rules` 和 `project.logicalPoints`。包往返保留原 pending、确认、类型、原始质量及独立时标；普通导入/克隆验证后丢弃，不将归档灌入当前告警。记录级 codec/参与器不代表完整 ZIP 工程包或一致备份任务已经实现。

单检查点最多 128 KiB，每节点最多 256 个。FIFO capture 按 256 × 128 KiB 加原点预算计入现有 64 MiB/128 工作项队列，capture 等待上限 10 秒；拒绝或失败进入现有撤销来源/重新同步流程。核对限额沿用 1000 条全流事件、8 MiB 原输入、256 条规则、4096 条转换/缺口与 4 MiB 报告。全流输入私下检查，公开结果仅包含授权目标点。

## 3. 本次验证

环境：Ubuntu 24.04、GCC 13.3、Qt 6.10.0、CMake 3.28.3、Debug `linux-scada`、MySQL 8.0.46、Chrome `/opt/google/chrome/chrome`。所有数据库均为脚本新建的临时数据目录/随机回环端口，结束关闭并删除，不使用现有工程库或现场设备。

```sh
QT_ROOT=/home/epacs/Qt/6.10.0/gcc_64 cmake --preset linux-scada
cmake --build --preset linux-scada -j 4
ctest --preset linux-scada -R '^(powercommscada_unit_|powercommscada_web_|powercommscada_integration_application|powercommforwarder_(runtime_tests|durable_event_queue_tests|iec61850_soe_tests|scada_managed_iec61850_tests))' --output-on-failure -j 4
python3 tests/tools/run_alarm_rule_mysql.py --build-dir .build/linux-scada --runtime-test --recovery-test --anchor-test
POWERCOMMSCADA_LOOP_EVENTS=1 POWERCOMMSCADA_ALARM_REPLAY_ARTIFACT=/tmp/powercommscada-alarm-replay/report-v2.json python3 tests/tools/run_minimal_loop.py --build-dir .build/linux-scada --alarms --browser /opt/google/chrome/chrome
python3 tests/contracts/validate_alarm_anchor_replay.py /tmp/powercommscada-alarm-replay/report-v2.json
```

完整构建通过。新检查点 codec/包 5 个业务用例与 v2 核对 12 个业务用例覆盖完整时间/质量、pending/确认保留、无副作用精确冻结、回差播种、缺失证据、非哈希原发生身份、命名空间差异、确认变化、延时/质量阻断及容量；新增 HTTP/Web 用例覆盖严格版本、目标点范围、同绑定授权、返回前撤权及非法证据拒绝。

真实 MySQL 四组通过：规则 8253 ms、运行 4546 ms、隔离恢复 4731 ms、边界/检查点 11156 ms。边界用例覆盖不存在运行行、完整规则集、游标/raw 质量伪造、同版本字节改变、行版本/生效修订变化、子表触发故障全事务回滚、重试保留原 capturedTime、旧边界不回填、目标范围、换版后历史读取、记录损坏拒绝，以及运行/转换/消费者保持不变；保留此前 QMYSQL 多线程连接生命周期专项回归。

最终所选 93/93 CTest 通过，12.42 秒；包括上述告警与原有 Web/Application/Forward 回归。身份新增 3 个业务用例验证旧路径正常迁移、重复 Cookie 拒绝、两路径失效清理及取消/异常 continuation 的秘密守卫析构。异步原始令牌使用既有 `SecretValue`，正常返回立即擦除，回调被跳过仍由析构清理。

完整 MySQL 探针和真实 Chrome 闭环通过。页面正常点击“告警 / 实时数据”选项卡，不操作隐藏控件；旧 Cookie 路径经正常 `me` 迁移后 v1/v2 共用唯一会话。第二次发布后仅重启 SCADA，Forward 继续唯一采集；两个不同 TLS 实例的原检查点身份、序号与完整点证据匹配，v2 核对及 v1 兼容查询通过，核对前后当前确认/活动态/行版本不变。双方再次重启后 checkpointId 和转换 ID 保持，退出清理 Cookie，存量订阅和 v2 查询失权。生产链路保留 9 条唯一 SOE，6 条原来源事件历史，Forward 持久队列清空。

脚本捕获实际生产 v2 响应，正式 Draft 2020-12 schema、点范围、区间与 checkpoint 发生引用验证通过；三个新增记录/响应 schema 的结构检查、JS/Python 语法及 `git diff --check` 通过。首次浏览器运行暴露旧选项卡步骤与 Cookie 路径限制，修复后按上述完整命令重新通过；并行点浏览夹具改用合法的禁用绑定，构建依赖补齐，不修改外部 Framework 校验约束。未以并行画面或数据模块的变更作为本告警切片的交付声明。

## 4. 未关闭范围

真实浏览器夹具仅布尔 IEC104 点；回差、待定计时与旧 ID 的证据来自领域/仓储测试，不能当作模拟量现场或真实设备延时验收。SOE-only 输入没有完整普通值/品质覆盖；完整离线延时、隔离状态安装、告警 targetCommitted、通知、完整包任务、国产库、容量及长稳均待后续。模块继续 `Skeleton`，完整 P4/M2 和 T59～T61 不因该增量关闭。
