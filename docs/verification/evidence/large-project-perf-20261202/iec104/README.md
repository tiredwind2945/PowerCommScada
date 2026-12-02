# IEC 104 节点重启分段测量

## 结果

80 路正式对照中，默认模式在节点进程启动后 **123.034 秒**由独立接收端收齐总召。将同一工程的输出切为有序批量模式后，输入依然收齐，首笔总召起的 720 秒窗口内收到的都是否定激活确认。默认轮通过了全部重启检查，整次用例因第二轮总召超时而失败。此次测量没有更改产品默认值。

| 节点启动后的时刻（秒） | 默认输出 | 有序批量输出 |
|---|---:|---:|
| 第一个输入 | 21.031 | 20.898 |
| 10 万输入 | 23.822 | 23.899 |
| 20 万输入齐 | 26.686 | 29.023 |
| 第一个出口模型已更新 | 21.045 | 20.941 |
| 10 万出口模型已更新 | 38.702 | 未达到 |
| 20 万出口模型齐 | 118.909 | 未达到 |
| 中心恢复就绪 | 39.965 | 39.139 |
| 接收端发起首笔总召 | 40.243 | 39.413 |
| 首个否定 ACT_CON | 40.253 | 39.423 |
| 首个肯定 ACT_CON | 119.222 | 未达到 |
| 首个正确 GI 数据点 | 119.222 | 未达到 |
| 最后一个正确 GI 数据点 | 123.034 | 未达到 |
| ACT_TERM 与完整校验通过 | 123.034 | 未达到 |

默认轮在输入齐时，20 万个出口中有 21,827 个请求完成，1 个在途、240 个在通道队列、177,932 个等待策略重试。输入齐到出口模型齐用时 92.222 秒。接收端在这一阶段内收到了 300 次不带数据的否定，本轮第 301 次请求获得肯定激活确认。获准至完整收齐只占 3.811 秒。出口从第一个输入到达时便开始建模，输入阶段与出口阶段重叠。

批量轮在输入齐时有 199,885 项已结束、104,958 项失败，已提交 95,042 项，115 项在途，重试策略计数为 0。全部 80 路输入和中心恢复证据都通过。接收端在正式期限内收到 2,759 次不带数据的否定，没有得到一个总召数据点。原始探针没有收集每个失败点的错误消息及当时的来源状态，无法据本轮计数推断每项失败的具体原因。

两轮从联合停机开始到节点进程启动分别为 4.016 秒和 4.009 秒，未计入表中。Forward 进程峰值 RSS 分别为 2828.3 MiB 和 2575.3 MiB，主机最低可用内存为 13.28 GiB。

首次建模从 Qt 用例开始到空库迁移完成 20.34 秒，到源站和输入造数完成 42.14 秒，到运行包准备完成 85.34 秒。首次发布从第 114.05 秒起，预留安全范围用了 80.57 秒，中心在第 351.45 秒就绪。已经存在的生效工程重启时没有重新派发这次发布。初次独立总召也收齐了 20 万点。另一次使用原始 120 秒准备期限的首次发布停在 Prepared，详见 serial-01。此次为建立可重启工件而扩展了首次准备的测试期限，不能据此判断原始期限能否稳定完成首次发布。

正式原始证据和机器可读结果在 [restart-matrix-01](restart-matrix-01/summary.json)，具体的线路响应和节点分段位于 [timeline.jsonl](restart-matrix-01/timeline.jsonl)。

## 接收端提前在线的独立节点实验

使用同一份真正已提交的历史工件，另起两轮节点恢复。接收端从第一个输入出现时就已在线，输入齐后立即申请总召。这组实测没有运行中心或数据库。默认模式在 **211.921 秒**收齐，保留默认已观测点就绪判断、仅在框架端有界批量更新协议模型的候选在 **39.697 秒**收齐，两轮全部 200,000 个独立点的类型、值和品质均通过。候选另外通过了 3,000 个已观测点和 1 个离线点的真实 IEC 104 接口回归。相关框架变更只供隔离实验使用。详见[独立测试证据](probe-mechanism/README.md)。

原有有序批量路径的额外复现共取得 200,000 个出口请求终态。108,406 个请求在协议提交前失败，其中 107,803 个在公开失败回执送达时来源仍在初始化，随后对端拒绝总召。这解释了有序输出模式为何不宜用作当前默认值。详见[失败回执与来源状态](probe-mechanism/ordered-failure/README.md)。

## 夹具与采样口径

正式用例为 `formalPartitionPublication:200000-points-80-compact-output`。80 个回环模拟站点各产生 1,250 个单点和 1,250 个短浮点。Forward 运行在独立进程。SCADA 中心、模拟站点和独立的 IEC 104 总召客户端在 QtTest 进程内。客户端经本机 TCP 检查总召数据的全部 200,000 个 IOA、类型、数值、品质、时标属性，要求没有重复和缺失。每轮重启关闭已有接收连接，每次总召清空收点集合。

测试运行器自行创建 MySQL 数据目录和数据库，绑定回环随机端口。用例内的正式组件执行迁移、建模、生成运行包、发布及恢复。测试端和 Forward 的 JSONL 使用本机单调时钟，跨进程可直接相减。数据从真实服务器回调采集。首值齐记录在节点最新点表首次包含 200,000 个输入时。出口建模齐记录在全部 200,000 个不同绑定首次取得 `Succeeded / EffectObserved / LocalModelUpdated` 时。两个节点时刻还各留存完整诊断计数。接收端从线路解析正/负 ACT_CON，分别记录第一及最后一个无重复的数据点，以及 ACT_TERM 后的校验结果。

正式用例在中心恢复就绪、读回全部输入并核对模型后，才连接接收端并开始总召。首个 GI 接受时间包含客户端实际重试间隔（250 ms）和事件循环开销。各阶段可能重叠。两种输出模式沿用完全相同的单点输入设置。第二轮沿用同一已发布工程和主机文件缓存，更换节点进程和接收连接。

## 复现

在单独的 Release 源码和构建目录中启用工程测试，使用同一 Qt、Framework 和分配器版本。源码目录应包含本次 `tests/integration/runtime_bundle_formal_publication.inc`、`tests/support/FormalMixed104Receiver.h`、`tests/support/FormalRestartTiming.h`、`tests/support/FormalOutputFailureProbe.h` 和 `tests/support/FormalForwardRestartProbe.h`。以下环境变量分别指向该隔离源码、其 CMake 构建目录和全新的证据目录。执行时保持业务服务及数据库独立。

```sh
EVIDENCE="$SRC/docs/verification/evidence/large-project-perf-20261202/iec104"
patch -d "$SRC" -p1 -i "$EVIDENCE/instrument-forward.patch"
patch -d "$SRC" -p1 -i "$EVIDENCE/instrument-initial-setup.patch"
cmake --build "$BUILD" --parallel 2 --target powercommscada_integration_mysql_runtime_bundle
python3 "$SRC/tests/performance/profile_formal_restart.py" \
  --source "$SRC" --test "$BUILD/tests/integration/powercommscada_integration_mysql_runtime_bundle" \
  --forward "$BUILD/server/forward/powercomm-forwarderd" --output "$RESULT" \
  --batch-output 0 --restart-matrix --setup-reauthorization-ms 600000
python3 "$SRC/tests/performance/summarize_formal_restart.py" "$RESULT" > "$RESULT/summary.json"
```

`instrument-forward.patch` 安装只读节点探针。`instrument-initial-setup.patch` 记录首次发布的鉴权和预留阶段，仅在显式配置 600,000 ms 时给首次大包复核准备留出该时长。重启从同一生效的提交回执恢复，用例核对无重复派发、旧代次证据失效、分区完整且值正确。原来的 120,000 ms 首次发布结果见 `serial-01`。4 点小夹具用原始期限通过首次发布与重启，详见 `setup-4`。此夹具没有出口点。

每次运行的 `run.json` 给出准确二进制摘要、开关、退出码和最低可用内存，`formal.log` 为 QtTest 结果，`timeline.jsonl` 为事件时刻，`resources.jsonl` 为每两秒采集的 RSS 及各进程高水位。各进程峰值可能出现在不同时间。
