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

各轮首帧时间、双端收全时未入库的停服前缀、业务流交接和失败现场见[辅控长断线实时快照恢复验收](../../docs/verification/辅控长断线实时快照恢复验收.md)。

使用交接预览的候选版见[辅控业务切换长尾与写入稳定性验收](../../docs/verification/辅控业务切换长尾与写入稳定性验收.md)。保留未通过的轮次，复跑使用新的输出目录。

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
- 判断显示是否独立于历史追平时，比较 `recoveryTiming.firstCurrentBacklog` 和 `bothCurrentBacklog`。这两次并行采样各自记录起止毫秒、同一采集的 Forward 待确认跨度和 MySQL 尚未写入的停服前缀 `offlineRemaining`。双端可信帧后的采样仍有未入库前缀，即可证明两端先于追平恢复。保留采样时差，不能把采样时间当成收到首帧的时间。
- 追平还要求本次业务流已有持久边界，关联当前发布版本、节点实例、会话、点流、原始流和捕获，覆盖停服前缀及 32 个告警检查点。低积压且边界一致须连续采到三次。两端最终都要收到该业务流的可信值。`businessBoundaryObservedMilliseconds` 表示在低积压时首次观察到对应边界，受采样周期影响。显示流 ACK 不计入持久追平。
- 在线、停服前、重启后等候基线、恢复及最终排空均检查 `calculated-alarms`。状态须为 `ok`，`rejected` 与 `failed` 均为 0。跨重启取各次样本的最大值，避免重启清零掩盖此前故障。成功证据缺少任一阶段时拒绝判为通过。计数器表示处理失败或拒绝次数，不推算丢失告警条数。
- 诊断轮单独加 `--diagnostics`，查看 `stats.json` 的 `diagnostics.phases`。按阶段汇总调度、保留锁等待和持有、流头锁、原始批次写入与提交、告警排队与规则查询、计算历史各操作的分布。嵌套耗时有重叠。行锁等待次数和毫秒增量来自整个私有 MySQL，不能全部算给某张表。
- 比较调度上限时，用两个独立的 Release 测试构建，均开启 `POWERCOMMSCADA_BUILD_TESTS`，分别设置 `-DPOWERCOMMSCADA_TEST_TWO_FRAME_DISPATCH=OFF` 和 `ON`。只改变 SCADA 的分组与提前调度阈值，发送窗口及协议限制保持不变。分别对两个构建运行 `--profiles managed --diagnostics`，保留独立输出目录。正式构建关闭此实验开关。

### 隔离原始观测写入对照

用同一份源码的两次 Release 构建，固定 MySQL `managed` 参数。两次均可读取旧 JSON 和新编码。第一个构建只在测试时关闭压缩写入。应用安装器与运行时不提供此开关。

```sh
for variant in plain encoded; do
  plain=OFF
  if [ "$variant" = plain ]; then plain=ON; fi
  cmake --preset linux -B ".build/raw-$variant" -DCMAKE_BUILD_TYPE=Release \
    -DPOWERCOMMSCADA_BUILD_TESTS=ON -DPOWERCOMMSCADA_TEST_PLAIN_OBSERVATIONS="$plain"
  cmake --build ".build/raw-$variant" --target powercommscada_integration_mysql_recovery_observations
done
python3 tests/acceptance/run_recovery_observations_mysql.py --append-benchmark \
  --build-dir .build/raw-plain --output .build/append-plain
python3 tests/acceptance/run_recovery_observations_mysql.py --append-benchmark \
  --build-dir .build/raw-encoded --output .build/append-encoded \
  --compare-result .build/append-plain/result.json
```

脚本只使用新建的本机临时库，记录实际参数并核对输入。先生成固定的 4,080 点循环和开流记录，共 327,680 条，分为 160 个双帧事务。每 16 次提交采样一次。总耗时包含窗口间的状态查询，单窗口耗时只覆盖写入和回执检查。计时结束后分页读取原表，对每条核对存储大小、还原字节、原摘要、顺序和最终流头。对照还要求各窗口及全流带长度前缀的 SHA-256 一致。仅测单路入库上限，不能替代双端混合负载或长期容量验收。

混合场景的 `rawConservation.encodedBytes` 和 `offlineUnacknowledgedPrefix.encodedBytes` 仍表示原始记录字节总数。`storedBytes` 是 MySQL 正文列实际字节数，`compressedRecords` 是使用版本 1 或 2 存储编码的条数。大小均不包括行头和索引。压测使用专门扩大的 Forward 持久队列，实际部署须独立检查其容量和停服范围。

### Forward 原始观测待写拒绝诊断

运行 `python3 tests/performance/summarize_auxiliary_recovery.py <证据目录>/auxiliary.json`。即使未开启 `--diagnostics`，脚本也会读取同名 `.diagnostics/forward.log` 中的 `OBSERVATION_PENDING_REJECTED`。报告的 `diagnostics.pendingRejections` 按条数、字节或两项同时超限（`byLimit`）及写线程所处阶段（`byWriterPhase`）统计日志条数。`first` 和 `last` 保留当时待写量、本批计费、容量上限及该阶段已用微秒数。无时间戳时仅按停服标记分段。旧日志或缺少有效记录时省略此项，不能据此认定未发生拒绝。

打开诊断后，`diagnostics.phases` 还会按 ACK 采样汇总待写峰值、排队、插入、收据处理、提交、读页耗时与累计合并提交次数。累计计数看最大值，不对样本求和。拒绝日志只提取约定的枚举和数值，格式错误计入 `unparsedRecords`。这些诊断不参与验收判定。

浏览器摘要保留原始 P95 和缺失样本数。若帧时间样本齐全，按本轮门槛计算实际收到的超时样本数 `observedOverLimit`。缺失样本单列为 `missingSamples`，不把空 P95 当作零延迟。`socketTotals` 汇总所记录连接的重同步、无效帧和 socket 错误计数，旧证据缺少的计数不补零。

### 实时显示延迟分段

沿用[托管参数下的恢复验收](#托管参数下的恢复验收)。每个 `browser[]` 条目的 `p95Milliseconds` 仍从 Forward 接收时刻算到实测表格行的接收时间发生变化。按期望与实际点样本数较大者计算排名，缺失排在慢端。浏览器用同机 UTC，DOM 变更不能证明屏幕已经完成绘制。

`delivery` 是单独的定位数据。只跟踪对应工程、发布版本和 32 点订阅，按点和接收时标的秒、纳秒配对。每点最多保留 32 个待配对时标，跨目录续期保留该点最新时标。统计单位是点样本，一帧可以更新多个点。

| 字段 | 含义 |
| --- | --- |
| `forwardToFrame` | Forward 接收至浏览器原生 WebSocket 消息回调，包含采集端排队、SCADA 处理、传输和浏览器调度。只计时标前进的样本。 |
| `matchedForwardToFrame`、`frameToDom` | 对与 DOM 精确配对的样本，分别统计到达消息回调前和回调到 DOM 变更的耗时。各段 P95 不能相加代替端到端 P95。 |
| `expectedFrameSampleShortfall` | 按每点 1 Hz 计算的帧内新时标不足数，不能推断网络丢包。 |
| `matchedSamples`、`supersededBeforeDom`、`pendingAtEnd` | 配对成功、被后续时标超越、窗口结束尚待配对。 |
| `unmatchedDomSamples`、`lateFrameSamples`、`evictedFrameSamples`、`observerErrors` | DOM 无匹配、帧晚于 DOM、待配对溢出和观测器异常。出现这些情况时先检查样本覆盖范围。 |

分段耗时按毫秒向上取整。负值单列，超过 10 秒的样本保留计数和最大值，百分位落在量程外时为 `null`。旧证据不补造分段数据。

#### 双端切流长尾

在每轮保留的诊断日志中，Forward 的 `RECOVERY_HANDOFF_TIMING` 从冻结业务快照起算，依次记录边界发出、锚点确认、边界确认和已预览前缀发完的累计毫秒数（`sent_ms`、`anchor_ms`、`boundary_ms`、`issued_ms`）。两项确认的到达顺序可以交换。SCADA 的 `ALARM_ANCHOR_TIMING` 记录锚点存储各阶段用时，`RECOVERY_INBOX_FAILURE` 记录失败阶段、整组条数、已执行的 INSERT 数和整组耗时。语句执行成功不能证明事务已经提交。

沿用同一轮真实桌面端观测。打开每轮的 `stats.json`，分别查看 `browser[]` 中两个 `phase=recovery` 条目。整窗 `p99Milliseconds` 按与 P95 相同的缺失计慢规则计算，`observedOverOneSecond` 只统计实际 DOM 样本中超过一秒的数量。两项都可从保留完整样本的旧证据重新汇总，不改变验收门槛。

新增的 `handoff` 复用同一份已验证点集帧。按客户端比对 `recoveryTiming.clients[]` 的初始流与业务流 ID，后者还须匹配 `liveCatchup.businessBoundary.pointStreamId`。只有 `status=switched` 确认切换。起始流直接就是业务流记为 `businessOnly`，无可信帧、未观察到变化、缺少证据或发生额外换流分别记为 `noFrames`、`notObserved`、`unverified` 和 `unexpectedStream`。

- `firstBusinessMilliseconds` 从重启起算，记录客户端首次收到完整可信业务帧的时刻。即使新帧重复了旧时标也会记录。`frameGapMilliseconds` 衡量初始流最后一帧与业务流首帧的到达间隔，`freshGapMilliseconds` 只看有新接收时标的帧，`domGapMilliseconds` 只看精确配对的 DOM 变更。后两者指任一点更新，缺少一侧样本时省略。若旧帧比新帧更晚渲染，保留有符号的 DOM 间隔。
- `initial` 记录初始流，`opening` 记录变更后首个可信帧起 10 秒内到达的帧，`later` 记录该流余下的帧。各段只覆盖实测窗口。切流早于 DOM 观测时 `changedBeforeWindow` 为真，沿用原生订阅的到帧时刻，不补造窗口外的 DOM 样本。没有帧的阶段省略。
- 各段分别查看 `forwardToFrame`、`frameToDom`、`forwardToDom` 的 `p99Milliseconds`、`maximumMilliseconds`、`overOneSecond` 和最大值首次出现的重启后时刻 `peakAtMilliseconds`。涉及 DOM 的两项时延只统计匹配成功的点样本，按原帧所在阶段归属。分段百分位仅用于定位，不能合并为全窗百分位。每端最多保留三组固定直方图，未通过可信帧条件或发生额外换流的帧只单列计数，不进入分段。

在线或恢复期间因健康检查等原因提前中止时，`interruptedBrowser` 单列未完成窗口的客户端、观察时长和分段计数。只有成功采集到的部分窗口才有此项。不推算整窗缺失或端到端 P95，不计入正式验收。

使用 `--diagnostics` 后，`diagnostics.phases` 额外汇总 SCADA 对成功入队且内容变化的点集帧输出的 `POINT_SET_TIMING`。从触发刷新到发起读的等待为 `waitMillis`。读开始到发送入队为 `totalMicros`，由会话检查（含工作队列与回调）、范围复核、快照与编码、封装与出站校验入队四段组成，分别为 `sessionMicros`、`scopeMicros`、`snapshotMicros`、`enqueueMicros`。不含后续网络传输。`receiveToDirtyMillis` 仅记录触发该次刷新的首个近期可用接收时标，最终发出的值可能已经更新。该项要求时钟同步。未开启诊断时，等待加读到入队达到 500 毫秒才限频告警，每 5 秒最多一条。此时日志样本不能代表全量分布。

### Forward 待写停顿对照

在 Qt 6 Release 测试构建中单独构建队列测试程序。程序通过内部队列参数依次对比原待写上限（16,384 条 / 32 MiB）和候选默认值（32,768 条 / 64 MiB），直接链接产品 SQLite 仓储，使用相同的原始载荷、持久保留预算和传输窗口。

```bash
cmake --build .build/beast-release --target forward_observation_pending_benchmark
python3 tests/performance/benchmark_observation_pending.py \
  --build-dir .build/beast-release --output .build/forward-stall.json
```

开流记录提交后，在通知回调里暂停写线程，按每秒 4,080 条、每批最多 128 条送入固定数据，分别模拟 3 秒和 6 秒停顿。另用每条含 4 KiB 文本的输入单独触发字节上限。达到首次拒绝就停止投递，释放写线程后核对已接纳前缀、内容摘要、末尾缺口、计费归零与临时库清理。计划条数减已接纳条数包含尚未投递的行。待写计费为点 JSON 字节加每条 1,024 字节预算，和进程 RSS、SQLite 文件大小分别统计。

该对照只量化写线程停顿期间的接纳能力。没有模拟特定设备的刷盘故障，不能推断真实停顿来自哪个阶段，也不能替代同参数 MySQL 混合验收。

### 三处等待的定位

沿用托管参数下的恢复验收命令，单独增加 `--diagnostics` 运行定位轮。详细计时不参与连续短测判定。阶段摘要可从每轮的 `stats.json` 读取。

- `OBSERVATION_TRANSPORT_TIMING` 的 `walCheckpointRuns`、`walCheckpointIncomplete`、`walCheckpointFailures` 是后台被动检查点的累计次数、部分完成次数和失败次数。`maximumWalCheckpointMicros` 是后台最长耗时。按收据采样的累计值看最大值，不能求和。检查点与提交并发，耗时不能相加。
- `CALCULATION_HISTORY_TIMING` 中 `admissionOnly` 表示当轮仅完成持久入箱，`reusedPendingBatch` 表示入箱回执足以确定完整待处理批次，`advancedAtRetirement` 表示退役事务内已推进水位。各项只在进入对应路径时出现。
- `POINT_SET_TIMING` 中可选的 `sessionQueueMicros`、`sessionBackendMicros`、`sessionDispatchMicros` 之和为 `sessionMicros`。分别覆盖入队至开始处理、身份查询与租约复核、构造提交与回调调度等其余耗时。按同一帧对账，三个 P95 不能相加。未开启诊断时，限频慢帧日志只说明被记录的帧。
- `RECOVERY_INBOX_TIMING` 中 `insert_statements` 记录单个事务成功执行的插入语句数，`max_execute_us` 记录该组内最慢一次执行，`execute_us` 记录累计执行用时，`commit_us` 单列提交等待。详见 [MySQL 写入说明](../../server/persistence/adapters/mysql/README.md)。

Forward 诊断中的 `backlogCommits` 统计超过常规行数或批数的本地事务，`peakCommitRows` 是单次写入的最高观测条数。常规事务最多 4,096 条、6 批、4 MiB。排队已达 12,288 条时，新建组可放宽至 8,192 条、12 批、8 MiB。每个原始批次仍单独受限，不能跨过游标、收据、读页、围栏或流切换。用 `deepBacklogCoalescesOnlyBeforeCursor` 验证分组上限和游标，在停顿对照结果的 `afterDrain` 中核对实际合批数。事务合批不改变待写总预算。

重新汇总 `auxiliary.json` 后，`diagnostics.pipelinePressure` 按在线、停服前、等待基线、持续恢复和最终或失败快照分开统计计算历史、普通历史和 Forward 连接日志。`maximum` 仅包含采样所见的各计数最大值，各项可能取自不同时刻，不能相减推算丢失量。`nonOk` 为异常状态的采样次数，`unparsed` 为计数无法完整解析的条目数。没有采样的阶段省略，避免把数据缺失写成零或在重启后覆盖已有失败。连接日志单独报告，不改变现行验收器的判定。

### 在线慢帧和写入停顿

[辅控 MySQL 写入抖动与在线显示验收](../../docs/verification/辅控MySQL写入抖动与在线显示验收.md)记录了有意阻塞、默认参数对照、连续短测和长测。

常规混合轮次也采集以下证据，无需打开逐批调试日志。

- `diagnostics.stalls` 按事件保留总数、溢出数和前 256 次明细。服务器用 UTC 毫秒标记受压和释放时刻，按队列记录 `POINT_ACK_PRESSURE`，按等待时长、请求预览与否和释放时的预览量记录 `POINT_ACK_RELEASE`。确认释放后到达的在途预览不计入该值。Forward 的 `POINT_ACK_PREVIEW_TIMING` 另记到发完预览对应业务批次时的累计数量。
- 原始入箱到提交返回达到 250 毫秒，或提交结果未知时，`RECOVERY_INBOX_STALL` 记录保护锁之前、等待保护锁、写入和提交的分段耗时。保护锁获取失败单列 `RECOVERY_GUARD_FAILURE`。该组只含慢事务与异常样本，不能用于推算总体百分位或写入吞吐量。
- 每个桌面端对实际 WebSocket 帧新带来的样本统计从 Forward 收值到浏览器收帧的延迟。单帧至少一个样本达到 500 毫秒时，`slowFrames` 记录到达时间、最长耗时和慢样本数，限前 128 帧，另记 `omittedSlowFrames`。这些帧与 DOM 更新延迟分别统计，500 毫秒是明细采样起点，不改变验收阈值。汇总中的 `sampledOverlap` 表示该帧最慢样本与已记录的确认等待、入箱、提交或失败锁等待区间在同机墙钟上重叠。记录截断、时钟调整和网络延迟均影响判断，重叠不证明因果。
- `freshGaps` 根据同一个订阅点连续两次**新样本**的收帧间隔或 Forward 收值时间差标记长间隔。任一达到 1,500 毫秒时按帧记录时间、样本数及两种间隔各自的最大值。每端每阶段最多 128 条，超出部分累计到 `omittedFreshGaps`。该诊断能发现最新样本很快、前一帧却相隔很久的情况。1 Hz 的间隔异常不等同于原始观测丢失，不改变原来的 DOM 计数和百分位。
- `SESSION_READ_STALL` 记录累计达到 250 毫秒的会话检查，区分队列、后端、是否续期和并行读者。成功发出且等待加处理达到 500 毫秒的 `POINT_SET_TIMING` 增加 UTC 时间和读取期间的匹配通知数、不同点数及首末通知间距。常规日志每订阅 5 秒最多一条，整个服务每 5 秒最多四条。详细诊断仍可记录所有成功变化帧。通知可能含业务重放，不能直接折算为缺失数。
- `RECOVERY_INBOX_STALL` 另记流头等待、编码、准备和绑定、执行及回写流头时间。其中 `insert_prepares` 为仓储主动准备 INSERT 的次数，`max_execute_*` 标明该组最慢 INSERT 的序号、行数、耗时和返回时刻。仅最长一次执行参与明细重叠分析。四类日志队列的提交、拒绝、重试、失败、冲突按重启前后分别聚合。MySQL 另采集 `Innodb_deadlocks` 累计值。

在 `benchmark_mysql_recovery.py` 的构建、浏览器和全新输出目录参数之后使用 `--profiles managed --mode smoke --diagnostics --pressure-probe` 复现等待。只在一次性混合库中运行。在线约第 5 秒锁定会话行 2.5 秒并发起一次真实续期，实测等待不足 1.5 秒则该实验无效。约第 15 秒锁定实例保护行 2.3 秒，约第 30 秒锁定测试告警规则 3.2 秒。三次都在显式事务内等待后回滚，锁定读不更改行。正常 API 续期仍按产品规则更新测试会话。`auxiliary.json` 的 `pressureProbe` 保留时间。禁止把实验计入正式轮次。

为避免探针持有部分规则锁后继续等待，告警探针使用 `FOR UPDATE NOWAIT`。仅收到 MySQL 3572 时断开并回滚该次尝试，间隔 40 毫秒后重试，共最多 20 次。成功取得全部规则行后才开始计时，其他错误直接结束本轮。若全局状态未提供 `Innodb_deadlocks`，采集器读取已启用的 `information_schema.innodb_metrics.lock_deadlocks` 计数。二者均不可用时保留空值。

本轮证据见[辅控恢复缺样与日志可靠性验收](../../docs/verification/辅控恢复缺样与日志可靠性验收.md)。

### 在线提交和深积压补传

用同一版本的采集脚本对前后两套 Release 程序各运行一次 `--profiles managed --diagnostics`，不注入锁等待。比较在线时段的 `CALCULATION_HISTORY_TIMING.inputRecords`、`HISTORY_PRODUCER_ENQUEUE_TIMING`、`HISTORY_PRODUCER_IDLE_TIMING`、`RECOVERY_INBOX_TIMING` 和 MySQL 显式提交次数。逐批日志只用于分项对照。无逐批日志的正式轮次依旧按相同的双端显示、补传、持久核对及业务健康门槛判定。

- 窗口 `explicitCommitsPerSecond`、`logWritesPerSecond` 分别取自 `Com_commit` 和 `Innodb_log_writes` 的累计增量。若全局状态省略 `Com_commit`，使用同一隔离实例已启用的 `statement/sql/commit` 计数。前者统计显式提交命令，后者统计日志写操作。两者均不能直接代替磁盘刷盘次数。数据文件和 redo 文件分开统计 WRITE、MISC 次数和平均耗时。MISC 包括同步以外的文件操作。缺少计时、计数回退或区间没有操作时，保留未知值。
- 点集时序新增 `newSamples`、`maxSampleAgeMillis` 和 `recheck`。诊断按当前订阅槽的时标推进识别新样本，不计首次、倒退或偏离当前时钟超过 60 秒的样本。除原等待耗时外，入队时样本年龄达到 500 毫秒也可触发慢日志。`sampleToEnqueue` 表示慢帧区间与某次 Forward 到中心入队的采样区间重叠，不推断同一个点或客户端。计时依赖同机墙钟。
- Forward 的 `OBSERVATION_REPLAY_PACING` 只记录启停和变速。按 `interval_ms` 区分 250、235、220 毫秒窗口和退出时的 0。`unconfirmed` 包括已经发送且中心尚未确认的在途量。`unsent` 不含在途量。切换日志的次数分布无法给出各档位的持续时间。

分项和正式轮次见[辅控在线提交与长断线追平验收](../../docs/verification/辅控在线提交与长断线追平验收.md)。
