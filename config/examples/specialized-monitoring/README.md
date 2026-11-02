# 安防与专业监视只读 IEC104 模拟样例

`reference.json` 冻结第三批隔离验收输入，格式为 v1，`scenarioProfile=specialized-monitoring`、`purpose=simulation`、`readOnly=true`。全部设备名称、地址、极性、防区、数值和阈值为自建测试配置；不代表厂家参数、现场点表或专业判据。

1 个独立 Forward 节点 `specialized-monitor-node`，3 条采集通道：`spec-security`（模拟 IOA 从 1001 起）、`spec-monitoring`（2001 起）、`spec-power`（3001 起）；CA=1，19 个 TI30 单点遥信和 19 个 TI36 浮点模拟量。TCP 端口由运行器动态分配，仅绑定回环地址。顶层 `sourceTimeOffsetMillis=2000` 使模拟源时标固定落后设备发送时钟 2000 毫秒，用于独立验证源时间与接收时间；验收保留两者原始精度和可信标记，不以接收时间覆盖源时间。

| 专用设备 | 点数 | 说明 |
| --- | ---: | --- |
| 入侵 | 4 | 入侵、布防反馈、防拆、故障；模拟周界防区 |
| 门禁监视 | 5 | 开启、锁闭、超时、防拆、故障；模拟入口防区 |
| 变压器 | 5 | 油温、氢气、乙炔、铁芯接地电流、故障 |
| GIS | 4 | 压力、密度、温度、故障 |
| 避雷器 | 3 | 泄漏电流、阻性电流、故障；放电计数未配置 |
| 断路器 | 2 | 机构压力、故障；动作计数未配置 |
| 直流电源 | 6 | 电压、电流、蓄电池电压、接地故障、交流失电、故障 |
| 交流电源 | 3 | 电压、电流、故障 |
| UPS | 6 | 输出/输入/电池电压、负载率、旁路、故障 |

布尔极性逐点显式保存，`intrusion.fault`、`access.tamper`、`dcPower.acLoss` 使用 false 有效；其余 true 有效。开启、锁闭、布防和旁路独立展示。15 条布尔告警仅配置入侵、防拆、超时和故障等明确异常含义；油温高限 80 C（恢复回差 2 C）、直流电压低限 198 V（恢复回差 2 V）仅供模拟验收。共 17 条规则。

遥信历史为 `events`，模拟量历史为 `realtime`，均按值/品质变化保存，死区 0，周期和最大间隔为 null。避雷器和断路器计数保持未配置，后续累计量协议能力需单独实现和验收。

Linux 本机需原生 MySQL 8、Node、OpenSSL 和独立 SCADA/Forward/IEC104 模拟器构建。使用统一构建产物与本批私有状态目录；新目录初始化，未知或不确定的旧初始化不会自动重复。运行器保存本轮凭据与证据，目录权限受限，请勿提交运行目录。

```bash
python3 tests/tools/run_auxiliary_demo.py start --scenario-profile specialized-monitoring --build-dir .build/linux --state-dir runtime/batch3-specialized-local --http-port 0
node tests/tools/specialized-monitoring/verify.mjs runtime/batch3-specialized-local
python3 tests/tools/run_auxiliary_demo.py status --scenario-profile specialized-monitoring --state-dir runtime/batch3-specialized-local
python3 tests/tools/run_auxiliary_demo.py stop --scenario-profile specialized-monitoring --state-dir runtime/batch3-specialized-local
```

`start` 经正式授权工程 API 初始化、导入 3 份 CSV、生成稳定身份、预览并应用角色清单到本地 pending、核验角色与采集来源、保存 ready、再次生成检查身份、保存历史和规则，最后独立授权发布。`engineering/monitoring-import.json` 引用生成后的真实设备、槽和点 ID。中断后的 `provision-progress.json` 保留最后阶段和保存操作 ID，不以新操作重试。已知发布完成基线可以只读核对；浏览器发布 v2 另须与 `browser-publication.json` 完成证据一致。

历史策略在 PUT 响应和发布前点表重读时逐点核对。运行目录的 `historySources` 表示实际保留记录的来源，刚发布、尚无实时变位时允许为空，快照不补造 SOE。首次启动若尚无验收或浏览器发布证据，会在隔离模拟器显式注入全部 38 点第二态/值再恢复正常，核对真实当前值并等待 19 点事件、19 点实时增量历史来源实际出现。该过程由 `initial-history-seed.json` 独占记录；中断或已有种子/验收证据后历史缺失直接失败。后续正常重启只读核对，不再注入，保留原告警发生与人工确认记录。

`verify` 注入全部 38 点第二状态/数值、坏品质和恢复，核验 17 条告警发生/确认/恢复、19 点 SOE、19 点趋势、两组多信号对照、32+6 点分组读取和三条通道分别断线重连。原始值、来源、源时间和接收时间保存在 `acceptance.json`，控制目标、执行日志和设备控制帧必须为零。服务端四个控制开关均显式 false，Forward 不装配控制执行器与控制日志。

执行 `node tests/tools/specialized-monitoring/verify-restart.mjs STATE_DIR before` 固定旧窗口并保存 19 点 SOE、19 点实时增量历史及 17 条已恢复/已确认告警。由运行器停止、按原目录启动两端后，再执行同脚本的 `after` 阶段，核对旧窗口全部样本身份、来源代次、双时标、品质与值均保留且无重复，确认记录不变并恢复 38 点当前值。脚本只读业务状态，保存 `restart-before.json` 和 `restart-after.json`，不负责停启服务或修改模拟场景。

此输入与脚本只证明隔离模拟范围。现场设备、实际对端、Windows、国产数据库、容量和长稳均待独立验证。

专业设备汇总续验使用正式Chrome入口 `node tests/tools/run_specialized_monitoring_browser.cjs STATE_DIR --professional-overview-only`。它检查七类筛选、31角色、反向极性、空结果后恢复、坏质量转未知、持续刷新焦点及原设备详情/趋势入口；只改变模拟遥测并恢复，证据单独保存在 `browser-evidence/professional-overview-evidence.json`，不覆盖原工程/运行/撤权报告。实现与当前结果见[专项记录](../../../docs/verification/第三批专业设备分类与角色汇总验证-2026-10-23.md)。
