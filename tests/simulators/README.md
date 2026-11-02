# 常驻开发模拟装置

独立无界面进程，经外部 Framework Core 提供真实104/MMS服务，供Forward采集。既有六模块演示与MMS验收夹具继续保留；本工具独立维护自己的配置和生命周期，适合持续修改辅控工程时使用。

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
