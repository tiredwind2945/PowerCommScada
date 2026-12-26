# 容量组件基线

本目录使用真实 `PointPartitionStore`、`HistoryTrendReducer` 和 MySQL 历史仓储建立组件基线。它不是完整 SCADA 的百万点、实时延迟、无损或72小时长稳验收，不放宽4096点/分区、快照、订阅、查询和清理预算。普通 CTest 不运行负载，基准不安装到产品组件。

## 构建

使用根统一构建，不增加产品 profile。先设置`QT_ROOT`为本机Qt6.10套件目录，性能对照必须使用相同 Release 工具链：

```bash
cmake -S . -B .build/capacity/release -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DQt6_ROOT="$QT_ROOT" \
  -DPOWERCOMMSCADA_BUILD_CAPACITY_BENCHMARKS=ON
cmake --build .build/capacity/release --parallel 2 --target \
  powercommscada-realtime-benchmark powercommscada-trend-benchmark \
  powercommscada-history-mysql-benchmark
```

为比较优化前后，先将原实现三个 `.cpp` 按仓库相对路径保存到独立目录，并记录 SHA256；也可以从明确的 Git 基线逐文件读取。配置时额外传入 `-DPOWERCOMMSCADA_CAPACITY_BASELINE_SOURCE_DIR=<原源码树绝对路径>`，构建同名 `-baseline` 目标。基线只用于基准可执行文件，不替换产品库；新旧版本使用同一基准、头文件和依赖，适用于本轮没有接口变化的实现优化。跨接口变更应分别构建完整版本，不混用头文件。

## 实时与趋势

```bash
python3 tests/acceptance/run_capacity_baseline.py \
  --binary-dir .build/capacity/release/tests/performance \
  --output .build/capacity/component-run-001 --repetitions 3
```

目录必须不存在，以保护已有证据。有基线目标时增加 `--compare-baseline --baseline-source-dir <原源码树>`；每轮交替基线/候选顺序并串行执行。两个版本先复制到同一个实际可执行路径，固定测试 `QT_HASH_SEED=0`，避免文件名长度影响启动分配布局；这些不是产品默认设置。支持 `--case <矩阵id>` 精确复跑。`--allow-debug` 仅用于功能冒烟，不能与 Release 结果比较。每个子进程默认60秒截止；失败保留原始输出，综合结果保持 `complete=false`。

输出包括机器信息、构建类型、原/新源码及二进制摘要、参数、原始 JSON、stderr、子进程最大RSS及耗时。趋势输出摘要必须新旧一致；实时基准独立核对全部最终点值、流序号和保留旧快照。不会把失败/拒绝的操作计入成功吞吐。

`capacity-matrix.json` 固定本轮矩阵：

| 路径 | 负载与计量 |
| --- | --- |
| 实时 | 1千/4096/10万/100万点，单分区最多4096点；1/64/256点批次；旧快照保留；装载、调用延迟p50/p95/p99、含批次构造的吞吐、仅apply吞吐及RSS分别记录 |
| 趋势 | 32000原始样本、256/512桶、浮点与大整数、品质/来源断点、明确预算拒绝；另含999样本select对照；生成和聚合计时分开 |

百万点为250个4000点的组件分区，未通过正式节点准入、工程发布、协议、告警、持久化和浏览器。更新是无节拍的有界负载，不能代替需求D6中的持续U、峰值Upeak及延迟SLA；保留旧快照也不代表并发读线程测试。趋势的长时间窗只是32000样本分布，不证明高密度多年查询或已具备持久预聚合。

## 真实 MySQL

```bash
python3 tests/acceptance/run_capacity_mysql.py \
  --binary .build/capacity/release/tests/performance/powercommscada-history-mysql-benchmark \
  --output .build/capacity/mysql-candidate-001.json \
  --label candidate --samples-per-case 1024 --repetitions 1
```

用相同参数再运行 `-baseline` 二进制，结果写入另一个新文件。默认先跑1024样本/组合、1轮的有界基线；扩大样本或轮数须单列参数和截止，不能把未完成的任务计为通过。本机2048样本/组合、3轮的首次任务超过600秒，原失败证据保留。仅创建新的 `/tmp` MySQL8实例并回环监听，不接受已有地址/账号，不读取mysql默认配置，不借用现场环境；结束停止并清理实例。必须已有本机原生MySQL8工具和Qt QMYSQL插件，缺失明确失败。固定并读回持久化设置与版本；不使用兼容数据库代替真实MySQL。

测量1/64/256/1024条批次、1/64/1024点分布、首次写入与同内容重放。耗时包含编码、事务与提交，样本生成及观察查询在计时外；记录每批延迟、实际SQL计数与持久行数。1024点分布覆盖大批各点仅一次的路径，不能将同点重复样本的收益泛化到全部负载。校验同键不同内容冲突、整批回滚、大整数/品质/双时标往返、无序批中的最早保留边界及跨调用重新读取保留头。2026-10-25 基线测量的是逐样本查重和插入。当前仓储在一个事务内分组查重，只对缺失样本执行多行 INSERT，吞吐和延迟需使用这一版本另行测量。

若需针对批量路径重复采样，可追加`--bulk-only --repetitions 3`，仅测64/256/1024条批次。前后必须使用相同profile与参数；不与full profile混算。每次另有32000条跨3650天的独立单点稀疏样本，真实RR游标分页读取及聚合各3次，报告实际扫描字节与正式HTTP字节预算的关系。

## 演进门槛

先用以上结果定位CPU、快照复制/析构、分配和SQL往返，再扩展到完整服务的N/U/Upeak/E/H/C/S/F/R矩阵、实际磁盘开销与72小时长稳。

运行分区见[集控组态与报表](../../docs/modules/集控组态与报表.md#分区运行)。本记录只覆盖进程内存视图和对应负载。

## 集控持续更新首切片

[产品工程目标](central-capacity-targets.json)覆盖10万/50万/100万点全点1Hz、业务并发及峰值，是尚未验证的开发目标。[持续组件探针矩阵](realtime-sustained-matrix.json)仅执行进程内PointPartitionStore，10秒短时探针不等于30分钟稳态、完整服务或72小时长稳，也不执行产品目标里的E/H/C/S/F/R。

```bash
cmake --build .build/capacity/release --target powercommscada-realtime-sustained-benchmark -j 4
python3 tests/acceptance/run_realtime_sustained.py \
  --binary-dir .build/capacity/release/tests/performance \
  --output .build/capacity/central-sustained-v1 --repetitions 1
```

工具按绝对时间开放环计划给定速率，来不及处理时显式计拒绝或待排空，不通过放慢输入隐藏积压。按固定分区属主设1/4写线程和2个并发读者，混合bool/double/int64/精确uint64并校验全部点与旧视图。写线程并行只是组件候选模型，不代表当前生产Ingress已并行化；积压是虚拟计划，不是实际TLS接收载荷队列。

结果分开记录稳态/排空、批次计划释放到完成/apply延迟、每批最早点的拼批等待、每秒窗口、RSS及计数守恒。`scheduledToApplied`按点数加权但起点是整批计划释放，不含拼批等待；`batchEarliestPointAssemblyWait`单列每批最早点的计划等待，不能把前者称作逐点产生到完成。`complete/validated=true`表示证据完成且语义通过；`capacityTargetMet=false`仍是有效的过载/延迟超标证据，runner不会把它冒充达标。20ms门槛只用于批次释放到完成，另要求各读者实际跨写验证、在排空期限内完成；`systemAcceptance`恒false。`--help`列出资源上限，普通CTest只验证证据核验器，不自动运行负载。

### Release 高密度月报

Linux GNU 工具链打开 `POWERCOMMSCADA_BUILD_TESTS` 和 `POWERCOMMSCADA_BUILD_CAPACITY_BENCHMARKS`。保留优化前构建的月报探针，再构建优化后的同名探针和 `powercommscada_integration_mysql_reports`。

```bash
python3 tests/acceptance/run_monthly_report_capacity.py \
  --seed <Release集成测试目录>/powercommscada_integration_mysql_reports \
  --baseline <原Release性能目录>/powercommscada-report-monthly-benchmark \
  --candidate <新Release性能目录>/powercommscada-report-monthly-benchmark \
  --output <新的结果目录>
```

运行器新建 MySQL 8，100 个点在 31 天内各产生每分钟一个整数样本，共 4,464,000 条。两份二进制共用同一份历史。120 秒为仓储到工作簿的计时窗口，超时后单列诊断全量运行。每次运行记录 SQL 准备/缓冲读取/游标和驱动取列、点值 JSON 构造、历史载荷解码、聚合、100 行批次写入、XLSX、MySQL 表计数及可用语句摘要。聚合时间包含其中的写入，剩余时间包含取列后的类型转换、交叉校验、来源归并和证据转换。最终行摘要和固定生成时刻的工作簿摘要用于比较，诊断耗时及中间行数均单列。正式 HTTP 任务的授权复核、计算依赖收集和 120 秒超时需另外用 HTTP 入口衡量。

需要同库测正式 HTTP 任务时，同一命令增加 `--http-baseline <原Release集成测试>` 和 `--http-candidate <新Release集成测试>`，两份文件均为支持 `POWERCOMMSCADA_REPORT_HTTP_DATASET_UUID` 的 `powercommscada_integration_mysql_reports`。运行器在隔离实例里调用正式提交与任务查询处理器，记录原版超时或完成、候选终态与提交至读到终态的时间。身份后端采用测试会话，工作线程使用生产期限和实际 MySQL。

## 辅控断线恢复

使用同一 Release 构建目录中的 SCADA、Forward、模拟器和 Google Chrome。各轮串行运行，输出使用新目录。验收程序自行创建和清理私有 MySQL，不连接现有业务库。

```sh
mkdir -p .build/recovery-round-1
python3 tests/acceptance/run_minimal_loop.py --only-browser --browser /usr/bin/google-chrome \
  --build-dir "$BUILD" --auxiliary-mixed smoke \
  --auxiliary-mixed-evidence "$PWD/.build/recovery-round-1/auxiliary.json"
python3 tests/performance/summarize_auxiliary_recovery.py .build/recovery-round-1/auxiliary.json
```

从发起 SCADA 异步启动计时，分别记录 HTTP 就绪、首点 current、两个桌面端各自首个完整可信点集帧、连续三次追平以及含恢复后 30 秒观察的完成耗时。每端必须在同一帧收到订阅的全部 32 个物理点，工程、节点、逻辑点和发布修订匹配，均为 current，品质有效且新鲜，排除测试值和替代值。取两端较晚时刻与 60 秒目标比较。smoke 完整追平上限 120 秒，停源后的精确对账和清理仍须通过。超时或失败时保留未到达指标为空。

诊断轮可以单独设置以下变量后运行相同命令。计时日志按时间戳分段汇总，各阶段计数包括重放，净持久进度以同一流相邻样本的中心序列水位差为准。诊断轮与关闭计时日志的正式样本分开报告，勿提交包含运行环境信息的原始日志。

```sh
export QT_LOGGING_RULES='powercommscada.recovery.dispatchTiming.debug=true;powercommscada.recovery.inputTiming.debug=true;powercommscada.recovery.inboxTiming.debug=true;powercomm.forward.observationTiming.debug=true'
```

### MySQL 分项对照

在 Linux 上选择同一份 Release 构建。目录内需要 `server/app/powercommscada-server`、`server/forward/powercomm-forwarderd` 和 `tests/integration/powercommscada_minimal_loop_fixture`。使用 MySQL 8 的服务端和客户端、桌面 Chrome 及本仓 Playwright 依赖。每轮在新建的私有 MySQL 上按上面的 smoke 负载执行。对照输出目录必须尚不存在，且应有足够的本地磁盘空间。使用已有 Release 产物时从最后一条命令开始，先把 `BUILD` 指向对应目录。完整分组、实测数据和适用限制见[参数分项对照](../../docs/verification/MySQL恢复参数分项对照.md)。

```sh
# 按仓库构建说明准备 Qt、PowerCommFramework 和 Web 依赖后执行
BUILD="$PWD/.build/recovery-release"
cmake --preset linux -B "$BUILD" -DCMAKE_BUILD_TYPE=Release
cmake --build "$BUILD" --target powercommscada_minimal_loop_fixture
npm ci --prefix tests/e2e

python3 tests/performance/benchmark_mysql_recovery.py \
  --build-dir "$BUILD" --browser /usr/bin/google-chrome \
  --output .build/innodb-comparison \
  --profiles stock redo io buffer managed
```

每个名称选择一组固定启动参数，名称可按需重复。缺省顺序与示例一致。仅运行某一组也可给 `run_minimal_loop.py` 的混合场景传 `--mysql-recovery-profile 名称`。旧容量组在该入口仍使用独立的 `--mysql-capacity-profile`，两者互斥。所有组都要求 `innodb_flush_log_at_trx_commit=1` 和 `sync_binlog=1`，明确设置的参数会在创建混合点表前回读。开启 binlog 与否另见 `log_bin`。

| 名称 | 相对参照组的变化 |
| --- | --- |
| `stock` | 私有库 `--no-defaults`，除明确持久性要求外取当前 MySQL 默认 |
| `redo` | stock，仅 redo 容量设为 256 MiB |
| `io` | stock，仅后台 I/O 容量与上限设为 2000 / 4000 |
| `buffer` | stock，仅缓冲池设为 512 MiB |
| `flush` | stock，脏页目标 25%、低水位 15%、平滑周期 5 |
| `odirect`、`fdatasync` | stock，分别只改为 O_DIRECT 或只启用 fdatasync |
| `direct` | stock，同时采用 odirect 和 fdatasync |
| `redo-io` | stock，同时采用 redo 与 io |
| `buffer-redo` | stock，同时采用 buffer 与 redo |
| `capacity` | stock，同时采用 buffer、redo、io、flush、direct |
| `managed` | 模拟实例托管库的 64 MiB 缓冲池、关闭 binlog、64 MiB 最大数据包 |
| `managed-redo`、`managed-io`、`managed-redo-io` | 以 managed 为参照叠加对应组，保持其缓冲池和 binlog 设置 |
| `managed-capacity` | 以 managed 为参照采用完整 capacity，缓冲池改为 512 MiB，仍关闭 binlog |

对照工具不接受现有数据库地址，不继承服务程序替换变量。每轮前后核对三份程序的 SHA-256，串行等待清理完成。返回码 0 表示全部通过，1 表示有已记录的负载失败，2 表示比较未完成，130 表示被中断。有失败时通过的样本不能代替整个序列。

- `index.json` 记录程序散列、顺序、每轮状态、实际生效参数与分段速率。`comparison.csv` 便于逐轮比较，空值表示未到达或无计数。时间单位为毫秒，文件平均写用时为微秒。`lastPendingPhase` 标明积压取停源前（`liveEnd`）或失败时（`failure`）。`sourcePhase` 标明源完成量取停源后（`stopped`）或失败时。`rawCount` 是停源排空后读到的原始记录数。仅当全轮通过且与累计源完成量一致时，`conserved` 才记录对账通过的条数。
- 每轮子目录中保留 `log`、`auxiliary.json`、两份清理回执及 `stats.json`。中断后索引会记录已获得的清理结果，缺失回执不能视为清理成功。原始证据留在本机。
- `measurements.recovery.windows` 中，`observed` 取首末完整 SQL 样本，`waitingForCurrent` 截止首点恢复前，`afterBothCurrent` 从双端都收到新值后开始，`after30Seconds` 从重启后第 30 秒之后的首样本开始。只用同流窗口的水位差除以实测时长。少于两个完整样本时留空。追平后中心速率趋近输入速率，应结合待确认跨度、检查点推进、脏页和等待计数判断。
- `checkpointProgressInRedoCapacities` 为检查点 LSN 增量除以该段稳定的实际 redo 容量。文件平均写用时为累计写计时的差除以写次数的差。[MySQL 文件 I/O 统计](https://dev.mysql.com/doc/refman/8.0/en/performance-schema-file-summary-tables.html)将同步与刷新计入其他操作。此处不测 fsync 单次用时。

### 托管参数下的恢复验收

主组为 `managed`。沿用每秒 4,080 条持续输入，双桌面端各订阅 32 个点。使用同一组二进制文件且关闭分段计时。按顺序执行，短场景任一轮失败就不进入长场景。两个容量组和默认组只作对照。

```sh
run_mixed_comparison() {
  python3 tests/performance/benchmark_mysql_recovery.py \
    --build-dir "$BUILD" --browser /usr/bin/google-chrome "$@"
}
run_mixed_comparison --output .build/managed-short --profiles managed managed managed &&
  run_mixed_comparison --output .build/managed-long --mode qualified --profiles managed
run_mixed_comparison --output .build/controls --profiles stock capacity managed-capacity
```

- `--mode smoke` 为默认值。每轮在线 45 秒，停 SCADA 15 秒，重启起算 120 秒内须追平，并在此期限内完成 30 秒持续观察。长场景 `qualified` 分别为 1,800、300、600 秒。完整通过还须停源排空、逐项对账和清理。验收器核对实际模式和冻结的时长。
- 分开记录首个物理点恢复、两端收到本次发布的可信新快照、源持续运行时首次追平和观察完成时间。双端 60 秒是优化目标。未恢复时耗时留空。沿用桌面 P95 ≤ 1 秒，SCADA 和 Forward 峰值 RSS 分别 ≤ 1,024 和 512 MiB。
- 在线、停服前、重启后等候基线、恢复及最终排空均检查 `calculated-alarms`。状态须为 `ok`，`rejected` 与 `failed` 均为 0。跨重启取各次样本的最大值，避免重启清零掩盖此前故障。成功证据缺少任一阶段时拒绝判为通过。计数器表示处理失败或拒绝次数，不推算丢失告警条数。
- 诊断轮单独加 `--diagnostics`，查看 `stats.json` 的 `diagnostics.phases`。按阶段汇总调度、保留锁等待和持有、流头锁、原始批次写入与提交、告警排队与规则查询、计算历史各操作的分布。嵌套耗时有重叠。行锁等待次数和毫秒增量来自整个私有 MySQL，不能全部算给某张表。
- 比较调度上限时，用两个独立的 Release 测试构建，均开启 `POWERCOMMSCADA_BUILD_TESTS`，分别设置 `-DPOWERCOMMSCADA_TEST_TWO_FRAME_DISPATCH=OFF` 和 `ON`。只改变 SCADA 的分组与提前调度阈值，发送窗口及协议限制保持不变。分别对两个构建运行 `--profiles managed --diagnostics`，保留独立输出目录。正式构建关闭此实验开关。
