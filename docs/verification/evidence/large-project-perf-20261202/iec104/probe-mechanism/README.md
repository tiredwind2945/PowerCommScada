# 已发布 IEC 104 模拟节点的独立恢复实验

使用正式发布已经提交的分区化工程 formal-200000-gi、formal-node-200000-gi、formal-batch-200000-gi。80 个回环模拟设备各包含 1,250 个单点、1,250 个短浮点。输入以同一代次总召重新上送 200,000 个点，独立 IEC 104 接收器在首个输入时连入，在全部输入和 80 个源总召到齐后开始主动请求总召，严格检查地址、类型、值、品质、时标、重复和完整性。收到不带任何数据的显式负确认，可以间隔 250 ms 重试；部分成功、有数据后中断、数据错误视为失败。

默认与 observed-batch 实验均使用同一测试节点归档，停机迁移到两个独立临时副本。副本使用公开的 migrate-managed 入口登记新绝对路径。已知的历史测试档案沿用原快照指针、已提交分块及测试队列。新导出的夹具仅包含配置证据，两轮分别以空测试队列开始。固定输入与旧有 ordered 输出开关均为 0，使用相同分配器、协议模拟源及连接时序。比较边界为真实 Forward 的单节点重启，正式中心、MySQL 和范围就绪收据的并行矩阵见上级目录。

实验使用 Framework 49faf5da31f6c9be116d537f791d1eb7bd5753c0。默认诊断二进制与候选的 Forward 源及诊断对象一致。候选仅从三份独立 Framework 源副本编译并替换静态库内相应对象。处于现有观察屏障之内的 IEC 104 输出可以提交至多 128 个不同绑定，并逐项结算。不确定或已观察到副作用的失败不会自动重播。源代次和撤销检查仍经原运行时出站回调，控制请求仍经原 IEC 104 客户端路径。见 observed-batch.patch 和 compiler-inputs.json。

在本机复现实验时使用下列相对目录。编译脚本在隔离目录内复用上级已准备的诊断静态库与同一构建目录，生成可启动的默认和候选二进制。

```bash
phase=.build/iec104-restart-phases-20261202
evidence=docs/verification/evidence/large-project-perf-20261202/iec104/probe-mechanism
mkdir -p "$phase/observed-batch" "$phase/fallback"
cp "$evidence/build-candidate.py" "$phase/observed-batch/build.py"
cp "$evidence/"{fixture.cpp,fixture_archive.py,run.py,build.sh} "$phase/fallback/"
python3 "$phase/observed-batch/build.py"
bash "$phase/fallback/build.sh"
python3 "$phase/fallback/run.py" --archive aodbse --compare-observed "$phase/observed-batch"
```

补充故障诊断用于解释原 ordered 批输出缺失，其等待条件与正式成功判定不同。设置 POWERCOMMSCADA_TEST_OUTPUT_DIAGNOSIS=1，使用故障探针二进制和 --mode 1。该轮收全 200,000 个 requestCompleted 后只记录一次线路总召状态。它不会生成恢复成功标记，也不作为性能比较的一轮。

### 成对实测结果

| 从 Forward 启动计时 | 默认 | 候选 |
| --- | ---: | ---: |
| 接收器连接 | 18.937 s | 19.255 s |
| 20 万输入到齐 | 24.206 s | 24.983 s |
| 20 万输出模型已确认 | 208.643 s | 36.270 s |
| 主动总召逐点验收完成 | 211.921 s | 39.697 s |
| 输入齐到输出齐 | 184.437 s | 11.287 s |
| 首次正确认到总召结束 | 3.144 s | 3.107 s |
| 不带数据的负确认 | 700 | 44 |
| Forward 峰值 RSS | 2513.0 MiB | 2412.3 MiB |

两轮各一次。默认与候选均收到 200,000 个唯一地址的 200,000 条总召数据，接收校验错误为 0。输出通道最终均提交并完成 200,000 个请求，失败、取消和超时均为 0。候选在输入齐时已完成 84,320 个输出，默认此时完成 2,117 个。原始单调时间线、计数与内存采样见 [默认](early-receiver-default/summary.json) 和 [候选](early-receiver-candidate/summary.json)。同一候选静态库通过 3,000 个已观测点加 1 个离线来源的既有回归，用时 620 毫秒。[回归记录](offline-results.log)

主仓依赖清单的 frameworkRevision 为 6bfb153，实测构建与上级矩阵均使用 49faf5d。实验未更改依赖仓库或发布安装。正式中心与原批量模式的超时结论另见[正式矩阵](../restart-matrix-01/summary.json)。

### 使用新生成的正式夹具

在专用机器运行上级目录的正式 `formalPartitionPublication:200000-points-80-compact-output` 用例。等中心状态达到 `ready`、已应用工程为 `formal-200000-gi` 且测试尚未清理临时目录时，从该批正式提交收据记录可信的 manifestSha256。节点进程命令行的 `--managed-snapshot` 给出 applied.json 所在目录。允许该用例在已完成首次发布的后台运行，导出工具两次核对源端提交指针和权威记录，避免混取不同代次。

```bash
# source_node 是成功运行的正式夹具节点目录；export_dir 必须为新的独立目录。
python3 "$evidence/fixture_archive.py" "$source_node" "$export_dir" "$manifest_sha256"
# 停止原模拟源和输出监听后，使用归档内同一组端口。
python3 "$phase/fallback/run.py" --fixture-source "$export_dir"   --expected-manifest-sha256 "$manifest_sha256" --compare-observed "$phase/observed-batch"
```

导出器只读取 applied.json、已提交的分块包和 authority.json；新建的 fixture-origin.json 记录原快照绝对路径和权威文件摘要。它在导出副本逐块验 SHA、分区规模与回环路由，并确认正式节点、修订和发布身份。TLS 证书/密钥、SQLite、中心用户和会话均不在导出范围。大体积模拟包留在专用实验目录，仓库仅存脚本和支持核验的清单、指针及摘要。

在同一候选静态库上复现独立的 3,000 已观测点与 1 个离线源的回归：

```bash
cp "$evidence/prepare-offline-regression.py" "$phase/observed-batch/"
python3 "$phase/observed-batch/prepare-offline-regression.py"
env POWERCOMMSCADA_TEST_OBSERVED_BATCH=1 POWERCOMM_IEC104_BATCH_OUTPUT=0   QT_LOGGING_RULES='powercomm.comm.packet.*=false' "$phase/observed-batch/observed-offline"
```
