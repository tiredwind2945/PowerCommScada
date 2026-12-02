实时通道树冷启动回归可单独运行 `node tests/e2e/run_realtime_channel_startup_browser.cjs`。它通过隔离只读 HTTP 夹具装配正式 AppShell 和实时工作区，验证首次进入及整页刷新时不重复核验当前工程或重读通道、慢点表不阻塞通道显示，以及工程切换、403 撤权和迟到响应隔离；不连接真实服务。

# 单节点首次激活与二次发布验收

实时数据切换窗口回归可单独运行 `node tests/e2e/run_realtime_visibility_browser.cjs`。它在回环临时服务上装配正式 AppShell、RealtimeDataWorkspace 和 DataBrowser，通过隔离 HTTP/点流夹具、浏览器 visibility/focus 事件与虚拟时钟验证三业务的筛选、页码、滚动、详情和连接保留，前后台无周期目录重读、“刷新”按钮、实时点值变化、断线恢复、页面退出与撤权清除。只读夹具不接业务服务；该验证不代替真实服务、操作系统休眠、浏览器丢弃标签页或长稳验收。

2026-10-23：当前只需一个 `linux` 统一构建目录 `.build/linux`，测试从同一产物启动两个独立服务；旧两 profile 的历史结果与计数不回写。场景部署专项见[统一构建验证记录](../../docs/verification/统一构建与场景部署验证记录-2026-10-23.md)。


## 当前源码联合开发基线（2026-10-13）

```sh
cmake --build --preset linux --parallel 3
python3 tests/acceptance/run_scada_baseline.py --plan
python3 tests/acceptance/run_scada_baseline.py --output-dir /tmp/powercommscada-joint-baseline
```

输出目录必须新建；运行器从统一构建执行一次常规 CTest、两套当前 Web 与全部当前 MySQL 专项和联合 Chrome/控制/诊断/MMS 检查，清除继承数据库口令与产品测试环境，保留命令、源码差异/新文件摘要、结果和日志。每个实库 runner 创建自己的回环 MySQL/空库，关闭后删除临时数据；常规 CTest 的环境跳过不计实库通过。MMS 是真实 API 链路，不宣称 Chrome UI。超时先向隔离进程组发中断，使 Python runner 执行数据库关闭清理，仍不退出时再终止该组。

联合浏览器新增 `--cad`（同时启用 `--screens`）：从正式 Qt 页面加载独立 Worker、读取 ASCII DXF 图层/几何、生成未保存场景、MySQL 草稿往返和授权发布。多个画面必须明确选择，原单画面自动选择断言保留。已受理的高级发布任务由公共流程接管，恢复核查使用正常“核查节点状态”操作，不能点击被防并发机制禁用的旧高级按钮。不能删除实际未知、无 CSRF、失败恢复或撤权断言来追求通过。

独立运行目录实库专项可用 `python3 tests/acceptance/run_runtime_catalog_mysql.py --build-dir .build/linux`。已有实测范围见[专项验收](../../docs/verification/README.md)。开发基线通过不关闭完整工程包、完整恢复、现场设备、容量或正式发布验收。

中心转发配置在同一真实链路追加验收：

```sh
POWERCOMMSCADA_FORWARDING_ARTIFACT=/tmp/powercommscada-forwarding-browser/responses.json \
python3 tests/acceptance/run_minimal_loop.py --build-dir .build/linux \
  --only-browser --forwarding --browser /usr/bin/google-chrome
/usr/bin/python3 tests/contracts/validate_forwarding.py /tmp/powercommscada-forwarding-browser/responses.json
python3 tests/acceptance/run_forwarding_mysql.py --build-dir .build/linux
```

`--forwarding` 从正式页面创建 UDP 目标、查询实际草稿采集点、选择映射并保存；核对双 CAS 和原操作证据、保存不发送、已发布读取和源点正式 schema。授权发布后接收真实 Framework 原生 UDP 报文，核验布尔值、数据质量与 UTC 毫秒源时标；中心停止和两服务重启后继续验证实际输出与唯一采集。保留既有首次/二次发布及失败恢复断言，不拦截接口、不注入工件或运行状态。截图位于 `/tmp/powercommscada-forwarding-browser/`，可选响应只保存业务载荷，不含 Cookie/CSRF。IEC104/Modbus 输出的现场互操作不由该 UDP 测试代替，范围见 [中心转发接口](../../docs/interfaces/中心转发配置接口.md)。

身份管理页面可针对已启动的一次性本机 SCADA/MySQL 夹具单独验收：

```sh
node tests/e2e/identity_administration.cjs http://127.0.0.1:48125
```

该只读浏览器运行器只接受回环 URL，使用夹具账号 `admin/admin123`，浏览真实工程用户、角色权限、角色与范围、系统主体和审计页面，打开并取消表单，核对移动布局与诊断审计入口。没有 HTTP 拦截、状态注入、身份配置写入或设备连接；浏览器使用已安装的 Chrome，亦可指定 `POWERCOMMSCADA_TEST_BROWSER`。真实截图与结果保存在 `/tmp/powercommscada-identity-ui`，第二个参数可指定其他截图目录。须先用独立临时数据库夹具启动服务，不针对既有业务环境运行。

设备目录首切片可在同一真实链路追加页面验证：

```sh
POWERCOMMSCADA_EQUIPMENT_ARTIFACT=/tmp/powercommscada-equipment-browser/responses.json \
python3 tests/acceptance/run_minimal_loop.py --build-dir .build/linux \
  --only-browser --equipment --browser /usr/bin/google-chrome
/usr/bin/python3 tests/contracts/validate_equipment.py /tmp/powercommscada-equipment-browser/responses.json
python3 tests/acceptance/run_equipment_mysql.py --build-dir .build/linux
```

`--equipment` 从实际页面创建站点、区域、手工设备和无损属性，选择真实草稿点位并保存；读取持久操作回执，确认保存不安装运行目录，再经授权发布验证设备详情及既有实时点浏览。截图位于 `/tmp/powercommscada-equipment-browser/`；可选响应文件只记录设备业务载荷，不含会话/CSRF。独立 MySQL 用例验证 CAS、回滚、结果未知、引用保护及重启查证。当前只支持工程范围设备授权，模板、主归属、祖先授权、完整包任务仍待建设，详见 [设备接口](../../docs/interfaces/设备目录与手工设备接口.md)。

此测试通过真实 Chromium 页面操作完成：登录 → 选择工程 → 草稿 → IEC104 通道与逻辑点 → 生成工件 → 首次激活任务 → 授权派发 → 运行监视与历史查询 → 克隆草稿新增点位 → 二次发布及失败恢复。

SCADA 和 Forward 均使用独立服务进程，MySQL 使用真实的临时 MySQL 8 实例。IEC104 设备为 Framework 的回环模拟器；没有 HTTP mock、浏览器路由拦截、工件注入或预置已发布工程。模拟器控制端口只由测试脚本使用，绑定回环且校验临时令牌，不编入产品。

## 前提

- Linux、非 root 用户；本机有 MySQL 8 的 `mysqld` / `mysql`、OpenSSL、Python 3.10+、Node 20+。
- Qt6 的 QMYSQL 插件及客户端运行库可用；需要额外插件目录时设置 `QT_PLUGIN_PATH`。
- 本仓 `linux` 构建的两个服务与 Framework/app 链接依赖。Forward 须包含 `ManagedPointSource` 恢复修复，并协商 `configReplace`、实现运行子集替换和失败恢复（见验收记录）。
- 安装浏览器测试依赖：`npm ci --prefix tests/e2e`。可用已安装的 Chrome，或在 `tests/e2e` 执行 `npx playwright install chromium`。

## 构建与运行

工程发布跳转和运行工作区的桌面回归使用隔离浏览器夹具，覆盖发布后进入对应点表、实时更新、断线重连及退出清理。默认使用 `/usr/bin/google-chrome`，可用 `CHROME_PATH` 指定。

```sh
npm ci --prefix web
npm ci --prefix tests/e2e
npm --prefix tests/e2e run test:workspace
node --test web/tests/publication-recovery.test.mjs
```

在仓库根目录执行，以下环境变量由本机依赖位置提供：

```bash
cmake --preset linux -DQt6_ROOT="$QT_ROOT"
cmake --build --preset linux --parallel 2
python3 tests/acceptance/run_minimal_loop.py --build-dir .build/linux \
  --browser /usr/bin/google-chrome
```

若使用 Playwright 安装的 Chromium，省略 `--browser`。`--only-browser` 仅供调试时跳过已经执行的独立仓储回归。

脚本创建相互独立的空数据库，分别验证 MySQL 仓储、事件交接和浏览器闭环；不会连接系统现有 MySQL，也不继承宿主测试口令。退出时先通过 `SHUTDOWN` 关闭临时数据库，确认进程结束后才删除临时目录；若系统阻止退出则保留目录并报告 PID，不删除运行中的数据库文件。测试用 HTTPS 入口和双向 TLS 证书也在临时目录中生成；跳过证书信任只限此隔离浏览器上下文。

CTest 中的 `powercommscada_integration_minimal_loop` 为显式启用项：未指定测试库及迁移许可时返回 77。直接使用时沿用 `POWERCOMMSCADA_TEST_MYSQL_*`，库名必须以 `powercommscada_loop_` 开头且必须为空，并设置 `POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION=1`。设置 `POWERCOMMSCADA_REQUIRE_MINIMAL_LOOP=1` 后缺失环境会失败；上述隔离脚本自动设置此值，不会把跳过当通过。

手动浏览器查看时，测试夹具可设置 `POWERCOMMSCADA_LOOP_LIFETIME_MS` 延长运行时间（默认 180000 毫秒，范围 3 分钟至 8 小时）；CTest 本身的超时不变。此选项仅适用于隔离模拟环境。

## 验证边界

- 草稿保存、工件生成和待授权任务都不会连接设备；缺少 CSRF 的派发被拒绝。
- 首次激活持久完成后，只有一个 Forward 连接模拟设备；页面确认实时订阅并显示新值、质量及配置修订。
- 增量按策略写入真实 MySQL 后可在页面查询历史。
- 设备断开显示陈旧；设备恢复早于 TLS 重连时也能恢复新快照。
- 停止 SCADA 进程不停止 Forward 采集；新 SCADA 进程读取持久修订并恢复当前值。
- Forward 离线时重启 SCADA，只从数据库恢复陈旧值；重启 Forward 从已应用快照恢复采集。
- 从生效版本克隆草稿并新增第二个点，保存草稿不改变旧值和唯一采集连接。
- 通过测试夹具将已应用快照路径临时占为目录，制造原子保存失败；节点恢复旧配置，任务持久为 failed。恢复路径后重启 Forward 仍应用原快照。
- 对相同候选另建任务，成功后新点进入实时视图，原订阅切换修订；SCADA/Forward 重启均恢复新版本和两点绑定。
- 另一浏览器页退出同一会话，原订阅失效并返回登录页。

此测试覆盖单节点、单通道、从一个单点遥信扩充为两个的配置发布闭环，以及快照保存失败时的自动恢复。不构成多节点补偿、人工选择历史版本回滚、事件续传、持久 DataAck、真实设备互操作、异常断电或长稳验收。

增加 `--events --browser /usr/bin/google-chrome` 可同时执行 200 点 SOE/MySQL/TLS 故障验收，并使浏览器流程使用 TI=30/UTC 验证生产 Application 的原始输入持久确认、毫秒保留和 Forward 队列排空。MySQL 迁移和基础仓储探针仍先执行；测试不使用既有业务数据库。

增加 `--reconcile` 会在独立测试库临时安装拒绝发布完成更新的触发器，生成真实 `actual_unknown`。
撤销故障后重启两个服务，通过页面“核查节点实际配置”请求认证节点证明，验证原任务完成、
新版本重新快照、缺少CSRF时拒绝。该路径不重新激活配置；节点须支持 `configStateQuery`。

`--events` 同时将逐点历史策略设置为 `inputSource=events`，页面查询事件历史，验证重启后
保留原修订/毫秒时标和稳定事件身份，且不再把同一输入写入实时历史。Forward 临时运行数据
使用独立空目录，与证书、服务日志分开，遵循首次归属登记规则。

完整复现本轮增量：

```sh
python3 tests/acceptance/run_minimal_loop.py --build-dir .build/linux \
  --browser /usr/bin/google-chrome --events --reconcile
python3 tests/acceptance/run_event_history_mysql.py --build-dir .build/linux
```

事件确认仍为 `locallyPersisted`；此处历史消费者恢复不代表告警/通知或 `targetCommitted` 已交付。


## IEC61850 MMS 纳管复现（2026-10-03）

`managed_iec61850.cjs` 使用真实生产 SCADA/Forwarder、双向 TLS 和真实 MySQL 8，设备为独立 MMS 测试进程。通过实际草稿 HTTP 创建 MMS 通道与逻辑点，再经有界 `runtimeModelBase64` 提交含 SCL 的 schema6 模型；没有绕过权限、节点归属、双版本检查或发布任务。它使用 Playwright 的 API 请求客户端，浏览器界面人工验证另记，不能把 API 请求称为浏览器操作。

先按上述 `linux` 预设生成两个服务与 MMS 源夹具（`tests/forward/powercommforwarder_iec61850_fixture`），再运行：

```sh
python3 tests/acceptance/run_managed_iec61850.py \
  --scada-build-dir .build/linux \
  --responses /tmp/mms-managed-responses.json
python3 tests/contracts/validate_managed_iec61850.py /tmp/mms-managed-responses.json
```

契约检查脚本需要 Python `jsonschema`。实库运行器严格要求 MySQL 8（不接受 MariaDB），创建独立临时数据目录及 `powercommscada_loop_mms`，清除宿主测试口令后初始化测试账号。结束时关闭独立进程和数据库，再删除临时数据；不使用现有业务库。CTest 的 `powercommscada_integration_managed_iec61850` 未配置专用测试库及显式迁移许可时返回 77，此跳过不等于实库验收。

断言覆盖首次授权发布、MMS 当前点和原始品质/源时标、MySQL 原始 SOE 去重及 `locallyPersisted` 后排空本地队列、SCL 替换、快照保存失败恢复旧资源原字节、双方进程重启和断链积压补发；篡改资源摘要、跨通道来源、缺少 CSRF 及过期 CAS 分别被拒绝。换版期间事件发送暂停，候选事件留在本地队列并在新认证会话恢复。

需要临时手工页面复核时，可在运行器前设置 `POWERCOMMSCADA_MMS_PREVIEW_SECONDS=600 POWERCOMMSCADA_LOOP_LIFETIME_MS=900000`。脚本在功能断言之后打印独立 URL、测试账号、草稿/节点范围和 `/tmp/mms-managed-model.json`；最多保留十分钟后清理。HTTPS 代理使用独立自签测试证书，机器双向 TLS 仍严格验证。浏览器无法使用该证书时，夹具专用 `POWERCOMMSCADA_LOOP_HTTP_PREVIEW=1` 仅添加该次随机 `http://127.0.0.1:端口` 的精确 Origin；不禁用校验，也不改变产品或其他测试的 Origin 与 Cookie 策略。

当前高级入口限定单节点 MMS Observe、Boolean/Real 草稿类型，普通生成器仍仅生成 IEC104 工件。现场 IED、控制/GOOSE、多节点补偿、7×24、异常断电、真实 systemd 和国产数据库不在本项短测范围内。详细结果见 [IEC61850纳管验证记录](../../docs/verification/IEC61850纳管验证记录.md)。

## 图形编辑与运行闭环（2026-10-12）

```sh
python3 tests/acceptance/run_minimal_loop.py --build-dir .build/linux \
  --only-browser --screens --browser /usr/bin/google-chrome
python3 tests/acceptance/run_screen_scene_mysql.py --build-dir .build/linux
```

`--screens` 在原真实链路中从页面创建接线图、选择授权点位、保存草稿、验证预览与草稿/运行隔离，随后经授权激活读取运行图及真实点流，并检查画面继承和二次发布。测试不拦截接口，不注入页面状态。截图默认在 `/tmp/powercommscada-screen-browser/`，可通过 `POWERCOMMSCADA_SCREEN_ARTIFACT_DIR` 指定输出目录。第二条命令是独立真实 MySQL 场景仓储/CAS/引用保护与资源继承验证。两者均只创建一次性本地测试库和模拟进程；现场设备及完整工程包验收范围见 [图形功能实现记录](../../docs/verification/图形功能实现记录.md)。

## 告警规则与运行确认闭环（2026-10-12）

```sh
python3 tests/acceptance/run_minimal_loop.py --build-dir .build/linux \
  --only-browser --alarms --browser /opt/google/chrome/chrome
python3 tests/acceptance/run_alarm_rule_mysql.py --build-dir .build/linux --runtime-test
```

`--alarms` 从工程页面创建布尔告警规则，验证精确绑定及草稿保存不生效；授权发布后用唯一 Forward 的模拟 IEC104 点流触发激活，从运行页面确认，再恢复点值并核对活动态、确认保留和三条转换。二次发布验证规则继承，进程重启验证持久状态显示为陈旧。页面操作正常展开工程和运行工具，不操作隐藏控件；未拦截 API、注入运行状态或预置发布版本。第二条命令在两个独立临时 MySQL 8 库验证规则与运行仓储，包括 CAS、引用保护、容量、原子回滚、摘要重试、转换关联和无游标首屏。实际结果及未完成范围见 [告警运行切片验证记录](../../docs/verification/SCADA告警运行切片验证记录.md)；不构成告警补发重建、通知或完整工程包验收。

告警隔离历史增量组合运行：

```sh
python3 tests/acceptance/run_minimal_loop.py --build-dir .build/linux \
  --only-browser --alarms --events --browser /opt/google/chrome/chrome
python3 tests/acceptance/run_alarm_rule_mysql.py --build-dir .build/linux --runtime-test --recovery-test
```

`--alarms --events` 增加生产后台的持久事件历史重建，正常→异常→正常生成原修订历史转换，同时记录初始基线缺口；浏览器显示原类型、质量、独立源/接收/处理时间及 `complete=false`。断言隔离重建保留当前人工确认、二次发布/重启保留原修订且记录 ID 不重复，退出会话后查询拒绝。独立 MySQL 回归验证原子回滚、遗漏/篡改候选拒绝、同证据重试、备份消费位置重置后的重放与分页。该范围只覆盖受限历史证据，完整恢复边界、隔离状态安装、通知、告警消费者完成确认和现场设备见 [隔离重建记录](../../docs/verification/SCADA告警隔离重建验证记录.md)。

告警恢复边界增量沿用该浏览器组合。跳过已执行的专项事件验收时，也可显式启用浏览器中的 SOE 输入：

```sh
POWERCOMMSCADA_LOOP_EVENTS=1 python3 tests/acceptance/run_minimal_loop.py \
  --build-dir .build/linux --only-browser --alarms \
  --browser /opt/google/chrome/chrome
python3 tests/acceptance/run_alarm_rule_mysql.py --build-dir .build/linux \
  --runtime-test --recovery-test --anchor-test
```

生产 Forward 在同一捕获顺序冻结点快照并读取持久 SOE 游标，经认证 TLS 交接边界；SCADA 保存原点值与规则证据后才回执。浏览器通过“查询恢复边界”核对原修订、目标点范围、输入和消费者的独立水位、`coverage=soeOnly` 与 `complete=false`，并验证人工确认不变、二次发布和双方重启后证据唯一且保留原修订、退出后拒绝查询。仓储用例覆盖原子回滚、来源/原规则校验、幂等重试、缺口、点范围及备份往返；仅重跑此项可使用 `--only-anchor-test`。结果和范围见 [恢复边界验证记录](../../docs/verification/SCADA告警恢复边界验证记录.md)。该证据尚不安装恢复状态，也不证明普通当前值、全部品质变化和延时规则输入完整。

双边界隔离核对沿用同一浏览器组合：第二次发布后仅重启 SCADA，Forward 继续唯一采集，从两个不同 TLS 实例但同一运行捕获的归档边界选取区间。通过页面“起始边界 / 结束边界 / 隔离核对”验证原规则、候选与终点条件、目标点计数、稳定转换、显式不完整且不可安装；核对前后当前确认/状态行版本保持不变，两个服务再次重启后转换 ID 不变，退出会话后核对拒绝。

可捕获实际生产响应作离线契约检查（需要 Python `jsonschema`）：

```sh
POWERCOMMSCADA_LOOP_EVENTS=1 \
POWERCOMMSCADA_ALARM_REPLAY_ARTIFACT=/tmp/powercommscada-alarm-replay/report.json \
python3 tests/acceptance/run_minimal_loop.py --build-dir .build/linux \
  --only-browser --alarms --browser /opt/google/chrome/chrome
python3 tests/contracts/validate_alarm_anchor_replay.py /tmp/powercommscada-alarm-replay/report.json
python3 tests/acceptance/run_alarm_rule_mysql.py --build-dir .build/linux --only-anchor-test
```

此处为只读有界原证据重算，不安装恢复状态、不推进任何消费者。原窗口取证及核对限制见 [双边界隔离核对记录](../../docs/verification/SCADA双边界隔离核对验证记录.md)。

同步后检查点增量将页面查询升级为 v2，并另查 v1 验证响应兼容。断言每个新边界的 postBoundary 状态对应原 TLS 实例、点流序号及完整点证据；候选不带 synchronized/rowVersion，核对不改当前确认或状态行版本；双方重启后归档 checkpointId 及转换 ID 保持，撤权后 v2 返回 401。`validate_alarm_anchor_replay.py` 按 schemaVersion 独立选择 v1/v2 正式 schema，校验真实生产响应及 checkpoint 发生引用。

同一闭环还用已登录的服务端签发令牌重现旧 `/api/v1` Cookie 路径，正常页面重载的 `auth/me` 将其迁移到 `/api`，断言只剩一个同名 Cookie；退出后两路径均清除。没有改变服务端会话或业务状态。

```sh
POWERCOMMSCADA_LOOP_EVENTS=1 \
POWERCOMMSCADA_ALARM_REPLAY_ARTIFACT=/tmp/powercommscada-alarm-replay/report-v2.json \
python3 tests/acceptance/run_minimal_loop.py --build-dir .build/linux \
  --alarms --browser /opt/google/chrome/chrome
python3 tests/contracts/validate_alarm_anchor_replay.py /tmp/powercommscada-alarm-replay/report-v2.json
python3 tests/acceptance/run_alarm_rule_mysql.py --build-dir .build/linux \
  --runtime-test --recovery-test --anchor-test
```

回差、待定计时与旧发生 ID 由领域/仓储用例验证；此浏览器夹具使用布尔点，不表示真实模拟设备的模拟量回差或完整延时恢复已验收。记录级往返不等于完整备份任务。证据见 [边界检查点记录](../../docs/verification/SCADA告警边界检查点验证记录.md)。

2026-10-13 查询筛选增量验证三个当前显示条件不写状态；二次发布后从页面检索原修订的激活、确认、恢复，切换处理/输入接收时间依据，核对完整原规则与三种时标。单条分页不丢不重，双方重启后旧转换身份保留，退出后历史查询拒绝。原始扫描预算/过滤空页续读由领域和真实 MySQL 用例验证。

```sh
POWERCOMMSCADA_LOOP_EVENTS=1 \
POWERCOMMSCADA_ALARM_HISTORY_ARTIFACT=/tmp/powercommscada-alarm-history/report.json \
python3 tests/acceptance/run_minimal_loop.py --build-dir .build/linux \
  --alarms --browser /opt/google/chrome/chrome
python3 tests/contracts/validate_alarm_history.py /tmp/powercommscada-alarm-history/report.json
python3 tests/acceptance/run_alarm_rule_mysql.py --build-dir .build/linux \
  --runtime-test --recovery-test --anchor-test
```

分页为有界 ordinal 扫描，每页即时读，不构成全历史高效索引或快照一致性验收。证据与未关闭项见 [查询筛选记录](../../docs/verification/SCADA告警查询筛选验证记录.md)。

## 身份管理页面验收（2026-10-13）

先运行 `python3 tests/acceptance/run_identity_administration_mysql.py --build-dir .build/linux --serve-for-review`，待隔离 MySQL/API 回归通过并输出本机 URL 后，再执行：

```sh
node tests/e2e/identity_administration.cjs http://127.0.0.1:<输出端口> /tmp/powercommscada-identity-ui
```

使用临时测试管理员检查用户、角色、范围绑定、系统主体、审计与调试维护审计，打开并取消编辑表单；无路由拦截或应用状态注入。桌面/移动截图和 result.json 记录实际读取、错误及配置写请求数；全部留存按钮验证固定审计上界。写入/停用/改权/审计故障回滚由独立真实 MySQL 回归验证。核验结束在隔离服务终端按 Enter 停止 SCADA/MySQL 并删除临时数据；输入 r 可用最新可执行文件重启 SCADA。不要使用此夹具连接现场或既有业务数据库。

## 单点诊断页面与真实链路

```sh
python3 tests/acceptance/run_point_diagnostics_loop.py --build-dir .build/linux --browser /usr/bin/google-chrome
python3 tests/contracts/validate_point_diagnostics.py /tmp/powercommscada-diagnostics-browser/evidence.json
```

复用隔离 MySQL、独立 SCADA/Forward、回环 IEC104 模拟器与正式发布闭环。`point_diagnostics_scenario.cjs` 验证正式 `/diagnostics` 页面查询、四种版本证据、质量/两种时标及无点值响应，缺点后清除旧结果，Forward 失联保留陈旧快照，发布换版后重新核对和服务重启后的退出会话拒绝。截图和无凭据响应可通过 `POWERCOMMSCADA_DIAGNOSTICS_ARTIFACT_DIR` 指定绝对目录。HTTP 单测另外覆盖同绑定授权及读取/观测/基线核对期间撤权；浏览器模拟链路不等于现场设备验收。

## 历史读取授权修复回归

`minimal_loop.cjs` 在真实会话退出后额外核验普通/事件历史和raw/preserveBreaks趋势四入口均401，无样本、点集、游标或扫描计数。正常历史/事件链路可用：

```sh
POWERCOMMSCADA_LOOP_EVENTS=1 python3 tests/acceptance/run_minimal_loop.py --build-dir .build/linux --browser /usr/bin/google-chrome --only-browser
```

该环境变量只启用浏览器夹具的事件链路；`--events` 还会先运行独立600条断线恢复专项，两者分别登记。本轮独立专项450/600未通过，不能以浏览器正常7条SOE替代。读取期间撤权、错误覆盖和停止时序另由 `test_history_query_http_api.cpp` 受控回归验证；完整证据见[修复记录](../../docs/verification/SCADA历史读取授权修复与验证记录.md)。

## 独立 SOE 持久交接与故障回归

只复现 `durableEventsAcrossTlsLossAndProcessRestart` 时，无需启动浏览器或运行其他仓储用例：

```sh
cmake --build --preset linux --parallel 2 --target powercommscada_integration_forward_event_delivery
python3 tests/acceptance/run_forward_event_delivery_mysql.py --build-dir .build/linux
```

运行器要求 Linux、非 root 用户、真实 MySQL 8 的 `mysqld` / `mysql`、OpenSSL、Python 3
及 Qt 的 QMYSQL/QSQLITE 运行驱动；可用 `--mysqld`、`--mysql` 指定本机工具。
它只初始化临时数据目录，创建 `powercommscada_events_acceptance` 空库，使用随机回环
端口并显式指定 `127.0.0.1/root`，清除宿主测试口令和 `MYSQL_PWD`。未配置上述隔离
环境而直接运行 CTest 时用例会跳过，该跳过不构成真实数据库验证。

测试采用独立 Forward 进程、认证 TLS 入口和回环 IEC104 模拟设备，三轮各发送
200 条 TI=30 SOE；分别覆盖已提交回执丢失后的稳定身份重试、SCADA 拒绝落库期间
Forward 进程重启、入口停止期间持续采集与恢复。该宿主仅装配原始事件 inbox，
未装配告警边界持久化，断言 Welcome 不协商 `alarmRecoveryAnchorV1`，并核对
`rejectedAlarmAnchors/failedAlarmAnchors` 为零。

最终验收逐页核对 600 个唯一事件 ID、连续流序号、每点三轮输入及原逻辑点/绑定、
布尔类型、品质、配置版本与独立源/接收时标。测试在自身线程创建和销毁只读 SQLite
观察连接，核对 Forward 队列清空、同一事件流的 `next_sequence/ack_next_sequence`
均为 601 及持久 checkpoint 存在；没有伪造 ACK、清库或告警边界成功回调。各轮
200/400/600 的原等待预算仍为 20 秒，末尾仅为 ACK 排空另设 5 秒。

输出保留阶段、最终 inbox 数量、持久尝试数、告警边界计数和 SQLite 水位。用例正常
失败时结束独立 Forward；运行器对测试超时或崩溃还清理其进程组，再关闭临时 MySQL，
确认数据库进程退出后删除临时目录。此项验收只证明原始输入 `locallyPersisted` 与
本地队列确认清理，不替代生产 Application/浏览器的告警恢复、消费者 `targetCommitted`、
异常断电、现场设备或长稳验收。历史 450/600 失败记录保持原次测试语境，后续结果
须按新的运行证据单独登记。
`run_minimal_loop.py --package-capture` 在浏览器流程成功后，用新建的 SELECT-only 账号捕获同一临时实例的全部31参与器，并原生认证清单/计数；历史断言按原配置的inputSource选择，仍核验不重复记录。可与 `--cad --equipment --forwarding --alarms --reconcile` 或独立 `--control` 组合。新增 `run_package_snapshot_mysql.py` 专项验证全球身份/多工程/NULL审计/并发MVCC和拒绝故障，另以生产CLI密文及独立Python AESGCM/JSON Schema核对。本轮不执行导入、恢复或激活。

源数据库 v31 起，捕获增加 `project.packageJobs` 归档参与器，共 32 项；此前 v30/31 项的验收保留原语境。runner 根据 sourceSchemaVersion 核对集合，旧完整捕获继续兼容。当前专项按“原快照夹具 → 目标一致性目录与恢复计划 → 持久任务与真实准备服务 → SELECT-only 完整捕获”顺序执行。目标目录测试验证全载荷元数据属于同一原生 RR 视图、可信部署绑定、配置/身份/授权摘要变化，以及持续事件/审计追加与完整库存摘要变化的区分；真实私有暂存、会话、受保护实例 grant、持久 Staged 任务接入恢复计划与重新授权门禁，独立 Python 核对原生计划报告。任务专项覆盖 ascii_bin 归属/幂等、独占工件、中断与审计故障回滚；独立新目标库仍只走到 Staged，目标工程数始终为零。重启收口、撤权查询拒绝、取消/拒绝密文清理及来源版本策略另行核对，不执行 SQL 领域恢复或激活，计划执行资格固定关闭。实际通过结果见相应验证记录。

### 独立采集转发 Codex MCP

```bash
POWERCOMMSCADA_TEST_CODEX="$(command -v codex)" \
node tests/e2e/run_forward_mcp.cjs .build/linux \
  .build/linux/tests/forward/powercommforwarder_local_iec104_fixture
```

测试新建私有临时实例，使用桌面尺寸的 Chrome 和本机模拟装置。可通过
`POWERCOMMSCADA_TEST_PREVIOUS_SERVER` 指定上一版程序，验证程序回退仍能读取同一份 SQLite 配置。
