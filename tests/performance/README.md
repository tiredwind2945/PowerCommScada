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

测量1/64/256/1024条批次、1/64/1024点分布、首次写入与同内容重放。耗时包含编码、事务与提交，样本生成及观察查询在计时外；记录每批延迟、实际SQL计数与持久行数。1024点分布覆盖大批各点仅一次的路径，不能将同点重复样本的收益泛化到全部负载。校验同键不同内容冲突、整批回滚、大整数/品质/双时标往返、无序批中的最早保留边界及跨调用重新读取保留头。批量事务不等于原生批量INSERT，当前仍逐样本去重/插入。

若需针对批量路径重复采样，可追加`--bulk-only --repetitions 3`，仅测64/256/1024条批次。前后必须使用相同profile与参数；不与full profile混算。每次另有32000条跨3650天的独立单点稀疏样本，真实RR游标分页读取及聚合各3次，报告实际扫描字节与正式HTTP字节预算的关系。

## 演进门槛

先用以上结果定位CPU、快照复制/析构、分配和SQL往返，再扩展到完整服务的N/U/Upeak/E/H/C/S/F/R矩阵、实际磁盘开销与72小时长稳。MySQL结果不替代KingbaseES/DM实库与跨库验证。

mmap现纳入[集控高频容量推进方案](../../docs/plans/集控高频容量推进方案-2026-10-25.md)的候选比较：先形成相同紧凑槽位/view语义，再比较进程内共享页和mmap；本轮没有mmap对照，不能声明更快或更慢，也不引入新服务或共享格式。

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
