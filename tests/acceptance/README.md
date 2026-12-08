# 验收 runner

此处存放联合链路、数据库、安装包及容量验收编排脚本；`test_*.py` 检查编排和报告边界，不等价于跑过真实场景。

安装包验收 `run_unified_deployment.py` 保留精确 schema、表集合、参与器及关键列核验。当前基线为 schema 46，新增 `logical_points.state_semantics`；不通过忽略差异或模糊最低版本放行。

浏览器代码和场景数据见 `tests/e2e`，模拟器/代理和运行时辅助见 `tests/support`。可复现用法见[测试入口](../README.md)、[E2E](../e2e/README.md)及[性能说明](../performance/README.md)。

## 一井一泵隔离联动

在已构建 SCADA、Forward 和 `powercommscada_minimal_loop_fixture` 的 Linux 环境运行。需要 MySQL 8、Node.js 和 `tests/e2e` 的 Playwright 依赖。结果文件应为新文件。

```bash
python3 tests/acceptance/run_control_loop.py --build-dir .build/linux --drainage-pump /tmp/drainage-pump.json
```

该场景新建临时数据库和回环协议对端。高水位遥信进入和恢复时，服务端分别自动发出启动和停止命令。模拟泵接受每次执行后，延迟上送独立运行触点。场景检查两次反馈等待、两条已完成命令、四帧选择与执行，以及重复水位不重发。

### 本地给排水终端与电缆沟水浸

```bash
python3 tests/acceptance/run_control_loop.py --build-dir .build/linux --drainage-pump /tmp/well-terminal.json --well-terminal
```

模拟泵柜处于本地自动模式，按原高水位开关启停，并延迟上送独立电机运行触点。终端将井内高水位和电缆沟水浸合成一路总信号，探头故障单独上送。场景以两种顺序解除水情，核对总告警编号、设备位置与告警历史。

场景随后停止隔离工程的 SCADA 进程，保留 Forward 和终端运行。检修闭锁期间制造高水位，解除闭锁后再给出新的开关变化。泵再次运行时保持高水位、交回远方许可并恢复 SCADA，核对重复水位上报、命令记录和 IEC 104 设备控制帧。[模拟点表](../../config/examples/drainage/simulated-water-signals.json)

2026-12-02 的运行记录包含 8 次本地动作和 8 次独立运行触点变化。后台恢复并取得远方许可后收到持续高水位，全程中心命令与设备控制帧均为 0。恢复同步时总告警处于活动状态，后台只记录随后实际观测到的恢复。[模拟运行记录](../../docs/verification/evidence/auxiliary-well-terminal-20261202/evidence.json)

### 泵电机电源与控制回路故障

```bash
python3 tests/acceptance/run_control_loop.py --build-dir .build/linux --drainage-pump /tmp/well-pump-faults.json --well-pump-faults
```

模拟器可分别改变水泵电机电源和控制回路触点。场景对照两项告警的采集来源、设备位置和发生恢复记录，核对故障停泵后的电机运行反馈、故障重叠期间的控制闭锁，以及故障解除后的高水位开关启停。[模拟点表](../../config/examples/drainage/simulated-water-signals.json)

2026-12-02 的隔离模拟中，两类故障分别导致运行泵停机，每类告警各发生和恢复两次。两种恢复顺序下，只要仍有一路故障，远方启停目标均返回 `CONTROL_FAULT_BLOCKED`。整段工况共记录 6 次本地动作、6 次独立运行触点变化，中心命令和 IEC 104 控制帧均为 0。[泵故障模拟记录](../../docs/verification/evidence/auxiliary-pump-faults-20261202/evidence.json)

### 泵柜手动与自动切换

```bash
python3 tests/acceptance/run_control_loop.py --build-dir .build/linux --drainage-pump /tmp/well-pump-mode.json --well-pump-mode
```

工况分别操作就地／远方和手动／自动两个触点，在持续高水位时切档并重报同一水位。场景读取远方手动档的自动拒绝审计，使用操作员账号通过原目标发起启停，再以新的水位开关变化触发远方自动启停。每条远方命令都核对原命令、IEC 104 选择／执行帧和独立运行触点。

2026-12-02 的运行中，远方手动档共记录 4 次自动申请被档位许可拒绝。就地自动、远方人工和远方自动各完成一轮启停，共收到 6 次独立反馈。4 条远方命令对应 8 个选择／执行帧。[档位切换模拟记录](../../docs/verification/evidence/auxiliary-pump-mode-20261202/evidence.json)

### 同一口井的毫米液位告警

```bash
python3 tests/acceptance/run_control_loop.py --build-dir .build/linux --drainage-pump /tmp/well-level-alarms.json --well-level-alarms
```

该工况在一号集水井增加独立的 IEC 104 短浮点遥测（IOA 1012，单位 mm）。[单井整定示例](../../config/examples/drainage/simulated-well-level.json) 随模拟工程发布。场景分别检查液位预警、高限、测点品质异常和液位采集通道中断，并核对液位试验和原高水位开关试验的设备控制帧。

2026-12-02 的[模拟器运行记录](../../docs/verification/evidence/auxiliary-well-level-20261202/evidence.json)保留了两级告警的发生与恢复、液位计断线期间的开关品质，以及重连后启停泵的命令和独立反馈。

该场景同时开启隔离工程的液位留史，按原始接收时间核对越限、回差带内波动和同一液位的品质变化。液位计通道断开期间，在模拟装置上改变液位和高水位开关，核对历史空窗、重连后的读数和设备控制帧。液位计在线但上送无效品质时，再由泵装置重报现有触点，通过原高水位开关启停泵，核对两次独立反馈。[液位历史与泵控模拟记录](../../docs/verification/evidence/auxiliary-well-history-20261202/evidence.json)

独立品质告警的模拟整定为发生、恢复各 1 秒。一次 195 ms 的无效读数被滤除，两段持续无效读数各产生一次发生和恢复记录，其中一段贯穿泵的整个启停过程。液位计 TCP 断线期间，品质规则转为待同步。[品质告警与原始 IEC 104 品质记录](../../docs/verification/evidence/auxiliary-well-quality-20261202/evidence.json)

液位通道告警的模拟整定为明确断开持续 1 秒。正常采集时第一次断线引起节点会话更换，新会话首次看到断开，规则进入待核查。重新建立 IEC 104 连接并暂缓发送首个液位值后，第二次断线由同一节点会话、同一通道代次连续观测，1.064 秒后发生告警。恢复通信时沿用同一告警编号。在线坏品质未触发通道告警，两次断线均未产生额外泵命令。[通道观测、发生与恢复记录](../../docs/verification/evidence/auxiliary-well-channel-20261202/evidence.json)

反馈异常可分别使用新的结果文件执行。

```bash
python3 tests/acceptance/run_control_loop.py --build-dir .build/linux --drainage-pump /tmp/pump-late.json --pump-feedback late
python3 tests/acceptance/run_control_loop.py --build-dir .build/linux --drainage-pump /tmp/pump-missing.json --pump-feedback missing
```

`late` 保留模拟泵接受启泵命令后产生的触点变化，等原命令反馈超时后再上送。`missing` 丢弃本次反馈。两种场景按原命令 ID 查询待核查记录及设备楼层，在再次上送高水位后核对命令数和设备帧数。`late` 还沿核查记录提供的历史起点查找同一采集来源的迟到反馈。水位注入只写集水井遥信，独立反馈由模拟泵产生。

```bash
python3 tests/acceptance/run_control_loop.py --build-dir .build/linux --drainage-pump /tmp/pump-recovery.json --pump-feedback recovery
python3 tests/acceptance/run_control_loop.py --build-dir .build/linux --drainage-pump /tmp/pump-local.json --pump-interlock local
python3 tests/acceptance/run_control_loop.py --build-dir .build/linux --drainage-pump /tmp/pump-maintenance.json --pump-interlock maintenance
python3 tests/acceptance/run_control_loop.py --build-dir .build/linux --drainage-pump /tmp/pump-fault.json --pump-interlock fault
```

`recovery` 在启泵等待独立反馈时送入两次低水位，检查两条水位均已采集、启泵反馈到达前只有启动命令、随后只停泵一次。三个闭锁场景分别固定模拟就地、检修或故障触点。它们按自动主体和场景查找工程审计中的拒绝原因，并核对零命令、零设备控制帧。

### 独立反馈与水泵运行统计

```bash
python3 tests/acceptance/run_control_loop.py --build-dir .build/linux --drainage-pump /tmp/pump-statistics-cycle.json --pump-statistics cycle
python3 tests/acceptance/run_control_loop.py --build-dir .build/linux --drainage-pump /tmp/pump-statistics-late.json --pump-statistics late
python3 tests/acceptance/run_control_loop.py --build-dir .build/linux --drainage-pump /tmp/pump-statistics-reconnect.json --pump-statistics reconnect
```

三个工况均先发布普通泵工程，使独立 Forward 带着真实采集绑定重新协商 `recoveryObservationsV2`，再创建并发布含统计配置的修订。统计使用独立运行触点 `pump-feedback`。验收读取 Forward 持久观察队列的版本和确认序号，并从设备统计 API 查询北京时间自然日结果。

- `cycle` 从实际停止回读建立基线。启、停分别等独立触点变位才计次，同值重报后仍各计一次，并检查已观测运行时长大于零。另用隔离账号核对拆分到两条角色绑定的权限返回 403，单条工程绑定满足全部权限时返回 200。
- `late` 在辅控工程中启用历史记录和反馈点变位留史，再等启泵命令超时，核对启动数仍为零。迟到的真实触点可按原命令提供的历史引用查询，启动数加一，同值重报不重复计次，原命令保持结果未知。
- `reconnect` 在泵运行时停止并重启 Forward。验收要求实时反馈先失效，重连总召后重新取得运行基线，未知时长增加，命令和启动数保持原值。随后正常停泵只计一次。
