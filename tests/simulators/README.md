# 常驻开发模拟装置

独立无界面进程，经外部 Framework Core 提供真实104/MMS服务，供Forward采集。既有六模块演示与MMS验收夹具继续保留；本工具独立维护自己的配置和生命周期，适合持续修改辅控工程时使用。

## 104开放环负载源

`powercomm_104_open_loop` 是隔离测试工具，只监听本机回环地址；它不创建工程或触发发布，也不安装到产品组件。它使用 Framework 真实 IEC104 服务，每个监听器一台模拟装置，点位按通道轮转分配。测试前必须由测试工程和 Forward 建立全部连接，工具完成初始化并观察到每个通道处于激活状态后才开始稳态计时。该准备阶段不计入稳态计划。

```bash
cmake --build --preset linux --target powercomm_104_open_loop powercomm_104_receiver
.build/linux/tests/simulators/powercomm_104_open_loop \
  --channels 80 --points 100000 --port-base 30000 \
  --period-ms 10000 --duration-ms 7200000 \
  --output /tmp/independent-run/source.json
```

输出目录必须预先存在，输出文件必须不存在。每个通道使用公共地址1，点的全局零基序号为 `point` 时，其通道为 `point % channels`，信息体地址为 `point / channels + 1`（整数除法）。初始值为 `-(point+1)`，稳态第 `cycle` 轮更新值为 `(cycle % 64) * 100000 + point`；可选预热使用 `-((cycle % 64) * 100000 + point + 100001)`，可选突发使用 `(cycle % 32) * 100000 + point + 8000000`。这些都是可精确表示的浮点整数。以固定单调时间计划点位更新，不等待上一条完成；超出最大调度迟延、在途预算耗尽或通道失活的计划项记为 `missed`，不推迟后冒充目标速率。到期后只等待已有提交排空，不补发缺失的计划项。`--warmup-ms` 和 `--burst-duration-ms`/`--burst-period-ms` 可在同一进程中启用分开计数的预热和突发阶段；切换前排空当前提交，稳态持续时间不含预热或突发。默认稳态时间和点数对应 72000000 次计划更新，输出 `steadyElapsedMs` 与计划、处理、漏发、提交、本地协议接纳/拒绝、待排空数量、每通道及各阶段计数；JSON 中大整数用十进制字符串避免精度损失。报告每秒原子刷新，结束时 `complete` 只表示源侧运行结束；源侧缺口、拒绝、排空超时或断线会使进程返回非零。

`protocolAccepted` 是本地 IEC104 发送队列提交结果，不证明远端接收、Forward 接纳、中心应用或浏览器呈现。后四项在该源侧报告中明确为 null，`systemAcceptance` 始终为 false；必须由正式端到端驱动关联实际链路计数、最终点值及浏览器延迟，再按验收计划判断。此工具通过回环正常发送、受限窗口漏发、无客户端超时、预热/稳态/突发分开计数，以及80路160点2秒短测；尚无 80 路两小时运行证据。

`tests/acceptance/run_open_loop_stages.py` 可生成固定顺序的 1万、5万、10万点源侧阶段并保存命令、二进制摘要、原始日志及计数汇总。80路时约定编号0～39属于隔离测试的第一站，40～79属于第二站；站点归属仍需与测试草稿逐项核对。每档都须先由隔离测试环境准备与该档点数一致的合法草稿、正式发布链路和80个会自动重连的采集连接；运行器不自行配置或发布工程。前两档各30分钟，第三档10分钟预热后独立稳态2小时，再以每点5秒一次运行60秒突发。先用 `create --output <新目录>` 创建计划，然后按顺序执行 `run-stage --output <目录> --stage 10k|50k|100k --source <可执行文件>`；可用 `summary --output <目录>` 重算源侧报告，失败记录不会覆盖重跑。该运行器不执行80路总召、重连或浏览器测量，也不输出逐点端到端延迟，无论源侧结果如何都不会报告系统验收通过。

## 104 转发接收主站

`powercomm-104-receiver` 是开发用上级主站，复用 Framework `Iec104Client`，主动连接本机 Forward 的 104 监听端口。不是另一个监听服务器，不发送遥控、遥调、对时或发布请求。

```bash
cmake --build --preset linux --target powercomm_104_receiver
.build/linux/tests/simulators/powercomm-104-receiver \
  --port 2405 --common-address 1 --state-dir /tmp/powercomm-104-receiver
```

构建仍需启用 `POWERCOMM_BUILD_SIMULATORS`，此工具不安装进产品组件。只连接 `127.0.0.1`，端口缺省 2405，公共地址缺省 1；两者必须与工程转发监听配置一致，且监听端口不能和采集模拟装置冲突。每 2 秒自动重连，每次连接后发总召。可用 `--run-for 10` 定时退出，默认常驻；Ctrl+C/SIGTERM 优雅退出。状态目录有独占锁，后台启动应记录并核验 PID 与命令行后再停止。

`status.json` 每 250ms 原子更新，包含连接状态、连接次数、总召完成次数、接收/写入/丢弃计数及最后一个样本。未发布工程时显示 `waiting_for_server` 是正常等待，不代表已连通。`samples.jsonl` 和 `samples.previous.jsonl` 为轮换接收记录，每份最多 4 MiB；内存待写缓冲最多 1 MiB，溢出丢弃新日志记录并递增 `samplesDropped`。文件写入失败以退出码 3 停止。该有界开发观察记录不是完整 SOE/历史归档。

记录包含类型、公共地址、IOA、值、质量、COT、测试标记、原始源时标及独立接收时间，不用接收时间填补缺失源时标。实测边界见[接收主站验证记录](../../docs/verification/104转发接收模拟主站-2026-11-02.md)。

## 构建

```bash
cmake --preset linux -DPOWERCOMM_BUILD_SIMULATORS=ON
cmake --build --preset linux --parallel 3 --target powercomm_device_simulator powercomm_simulator_tests
ctest --preset linux -R '^powercomm_simulator_' --output-on-failure
```

此选项默认OFF，可在统一构建中显式启用，不改变部署场景或组件选择。测试目标依赖现有Forward可执行程序；仅运行工具不要求MySQL服务、浏览器或Node。Windows通过windows配置及windows-debug/windows-release构建同一可执行目标；本轮Windows和服务托管实际待验证。

Python回归同时核对配置/场景/实际状态schema，使用现有`POWERCOMMSCADA_CONTRACT_PYTHON`指定的契约测试解释器（未设置时使用CMake发现的Python），依赖已列于`tests/contracts/requirements.txt`。日常启停脚本只依赖Python标准库。

## 启停与场景（Linux）

以下命令均在仓库根目录执行。默认私有目录为 `runtime/device-simulator/`，首次初始化生成配置、SCL、完整点表和独立Forward采集模型。

```bash
python3 tests/support/device_simulator.py init
python3 tests/support/device_simulator.py start
python3 tests/support/device_simulator.py status
python3 tests/support/device_simulator.py scenario alarm
python3 tests/support/device_simulator.py scenario normal
python3 tests/support/device_simulator.py quality bad 104.smoke mms.temperature
python3 tests/support/device_simulator.py quality good 104.smoke mms.temperature
python3 tests/support/device_simulator.py set 104.temperature 28.5
python3 tests/support/device_simulator.py set mms.smoke true
python3 tests/support/device_simulator.py clear --point mms.smoke
python3 tests/support/device_simulator.py scenario bad-quality
python3 tests/support/device_simulator.py scenario offline --device auxmms
python3 tests/support/device_simulator.py scenario normal
python3 tests/support/device_simulator.py stop
```

`start`在退出终端后继续运行，`stop`核对保存的PID、启动代次、可执行路径和状态目录后发送SIGTERM。重启沿用相同配置和最后保存场景。状态 `ready` 表示应在线装置初始化完成，离线场景下需同时查看每台 `scenarioOffline/online`；本地更新完成不能代替采集方收数证明。配置改动后 `stop`再`start`；重复`init`拒绝覆盖。

`quality bad <点ID...>`仅将选中点置为无效品质，适合模拟同一104通道下少数下级装置数据异常，其他点保持正常。`quality good`解除选中点的故障；`scenario normal`清空全部局部品质故障。整条监听断线仍使用`scenario offline --device <装置ID>`。局部无效品质与TCP通道断线在状态中分别呈现，不修改页面显示来伪造故障。

示例端点为104 `127.0.0.1:24040`、公共地址1，以及MMS `127.0.0.1:18102`。104有8点，包含单点、双点、浮点及标度整数；MMS有6点，IED=`AUX_SIM`、AccessPoint=`S1`、domain=`AUX_SIMLD0`、报告=`LLN0$RP$urcb01`。温湿度/液位缓慢变化，遥信默认稳定；alarm显式触发已配置异常。点表中列出准确地址与引用。模拟器可单独提供累计量15，但当前Framework/App采集模型不支持该类型，导出会明确拒绝，不改成其他类型。

需要六模块98点时，用另一目录初始化（需要Node读取已有显式设备目录）：

```bash
python3 tests/support/device_simulator.py --state-dir runtime/auxiliary-simulator init --six-modules
python3 tests/support/device_simulator.py --state-dir runtime/auxiliary-simulator start
```

这会生成六个104端点 `24041..24046`，共98点，以及上述6点MMS端点；六个104异常点复用已有演示选择。两套示例的MMS端口相同，如需同时运行，请先编辑其中一份config.json。初始化不修改或发布任何SCADA工程。

## 接入辅控工程

1. 使用 `points.csv` 中的通道与点地址配置SCADA草稿，104端口/公共地址保持一致。已有六模块工程也可明确将对应通道指向新模拟器端口，然后经正式发布生效。
2. MMS使用生成的 `auxiliary.scd` 及对应IED/域/报告和点引用。当前SCADA的MMS入口仍走高级运行模型及资源导入，并要求其与已有草稿身份一致，见[现有接入边界](../../docs/interfaces/IEC61850纳管契约.md)。普通104工件生成器不能自动生成MMS工件。
3. `forward-project.json`是完整独立测试Forward输入模型，包含原始SCL与摘要，适合新建独立测试实例验证两个协议。它不是SCADA工程包，也不包含已有工程的正式ID，不能直接覆盖纳管节点。
4. 在采集方核对值、质量、源时间、断线陈旧及恢复。模拟器状态只作为发送侧观测。

修改配置后可重新导出独立模型：

```bash
.build/linux/tests/simulators/powercomm-device-simulator \
  --config runtime/device-simulator/config.json \
  --export-forward runtime/device-simulator/forward-project.json
```

## 前台运行与开机托管

```bash
.build/linux/tests/simulators/powercomm-device-simulator \
  --config runtime/device-simulator/config.json --state-dir runtime/device-simulator
```

前台按Ctrl+C退出；可用`--run-for 60`限定运行时间。需要开机恢复时，可用下面的用户systemd单元，替换三个绝对路径，保存到 `~/.config/systemd/user/powercomm-device-simulator.service`，再执行 `systemctl --user daemon-reload` 与 `systemctl --user enable --now powercomm-device-simulator`。同一状态目录不要同时使用后台脚本启动。

```ini
[Unit]
Description=PowerComm development device simulator

[Service]
Type=simple
ExecStart=/absolute/build/tests/simulators/powercomm-device-simulator --config /absolute/runtime/config.json --state-dir /absolute/runtime
Restart=on-failure
RestartSec=5
TimeoutStopSec=20
UMask=0077
NoNewPrivileges=true

[Install]
WantedBy=default.target
```

用户单元随用户管理器启动；若要求未登录也运行，需由部署者另行配置用户linger。systemd托管时使用 `systemctl --user status/stop`，脚本只认自身登记的进程。当前未自动安装或启用系统服务。

文件边界、背压、退出码和完成语义见[接口](../../docs/interfaces/开发模拟装置接口.md)。本机双协议集成测试、短期进程验证与72小时长稳、真实装置互操作分别记录，不能互相替代。

当前构建、回归、接收侧验证及本机数据源清单见[2026-10-17验证记录](../../docs/verification/开发模拟装置验证记录-2026-10-17.md)。
# IEC 104 performance instrumentation (development)

`powercomm_104_gateway_probe` runs the actual Framework `ProjectRuntime` between
loopback source listeners and three receiving masters. It does **not** run the
managed SCADA/Forward composition, TLS ingress, IAM or database services; its
reports deliberately keep `systemAcceptance=false`.

```sh
python3 tests/simulators/run_104_probe.py \
  --bin-dir .build/linux-package/tests/simulators \
  --output .build/iec104-probe-new-run \
  --channels 80 --points 60000 --period-ms 10000 --duration-ms 10000 \
  --gi-rounds 10 --batch-input 0
```

The output directory must be new. The probe uses only loopback listeners, waits
for all output bindings to finish initialization, then runs exactly the requested
GI attempts per receiver. An incomplete or late attempt is a failure; another
attempt cannot repair its result. Sources remain connected until receiver drain
and evidence collection finish, so source shutdown invalidations do not pollute
the measured load. All spawned processes are stopped on normal completion/failure.

`--journal` enables a Linux-only, same-boot monotonic journal in the source and
receiver. Each file is bounded at 512 MiB and each buffered write at about 64 KiB;
overflow or I/O failure invalidates the run instead of sampling silently. The
offline audit checks per-IOA ordered values/type/quality, duplicates, missing
samples, and a conservative millisecond-bucket P99 against 100 ms. It does not
assume local protocol acceptance means remote receipt. `--gi-rounds`,
`--expected-points`, and `--gi-budget-ms` enable strict receiver GI measurements;
legacy receiver retry behavior is retained only when strict measurement is absent.

Current probe limitations: equally partitioned TI13 points only; no mixed Boolean
or timestamped profiles, no continuous burst/recovery phase, no joined gateway
stage-latency report, no product memory/CPU acceptance, and no multi-day journal
rotation. The bounded journals may exhaust before a long run. This tool is for
short diagnostics until those capabilities are implemented, not a 30-minute or
72-hour acceptance runner. P99s measured while other load tests run are not a
performance comparison.

### 批量转发、混合点表与阶段账本

`run_104_probe.py` 的 `--batch-input 1 --batch-output 1` 对所有子进程启用
新路径；同一组二进制传0即可对照旧路径。`--profile analog-heavy`固定80%浮点
遥测/20%单点遥信，`status-heavy`固定20%/80%，地址和类型由点序号确定。
`--rate 6000 --burst-rate 18000`按每秒计划数产生负载，不依赖上一批完成。
`--warmup-ms 120000 --duration-ms 1800000 --burst-ms 10000 --recovery-ms 30000`
表示两分钟预热、30分钟稳态、10秒突发及30秒恢复；任何源端漏发、协议拒绝、账本
失败、接收缺失/额外/错序/值或品质错误、最终值被总召覆盖，均不能通过。

三端每轮从外部命令计数栅栏发起一次总召，全部完成后才进入下一轮。
`--gi-during-load`在启动变化后追加一轮；不会以重试总召拼接完整结果。
`--compressed-journals`启用约64KiB缓冲的有界无损压缩，每文件512MiB、最多64片
（总32GiB）；保留完整逐项账本，片段缺口、截断、校验错误和超限均拒绝。
该容量供30分钟与两小时计量，不能假定它足以记录72小时全部逐点事件。

新账本可用`verify_104_journals.py --gateway gateway.jsonl`关联计划发送、实际发送、
采集入站、转发提交及各端接收，分别报告源端迟发、各阶段P99和最终完整率。
源端分别记录实际API提交与本地协议发送完成的回调观测；后者是发送时间上界，不能当作
精确线缆时间。端到端P99从更早的API提交计起，保守包含源协议队列时延。
资源曲线保存在`resources.jsonl`，网关状态包含输入轮转批次、输出批次等待和各会话
积压/高水位。探针运行真实Framework协议和映射运行时，`systemAcceptance=false`
始终保留；它不能替代真实产品配置下发、双进程恢复和长稳验收。

`run_104_matrix.py --bin-dir <固定Release工具目录> --output <新目录> --include-72h`
串行执行2万/6万点的两套混合表，各预热2分钟、稳态30分钟、突发10秒及恢复30秒，
再执行两小时混合负载和72小时稳定性。每阶段末另静置60秒记录资源回收趋势。
任一阶段失败即停止，固定二进制摘要，不重试、不换机、不拼接总召结果。
72小时阶段用`--stability-only`明确关闭逐事件账本，仅核对源计划、三端总计数、队列
和资源趋势；其报告明确`eventAuditPerformed=false`，不能替代前面完整账本的正确性验收。
`suite-status.json`记录实际完成阶段；进程仍运行或未完成的阶段不得计通过。
