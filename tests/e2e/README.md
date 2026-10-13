# 单节点首次激活与二次发布验收

中心转发配置在同一真实链路追加验收：

```sh
POWERCOMMSCADA_FORWARDING_ARTIFACT=/tmp/powercommscada-forwarding-browser/responses.json \
python3 tests/tools/run_minimal_loop.py --build-dir .build/linux-forwarding \
  --only-browser --forwarding --browser /usr/bin/google-chrome
/usr/bin/python3 tests/contracts/validate_forwarding.py /tmp/powercommscada-forwarding-browser/responses.json
python3 tests/tools/run_forwarding_mysql.py --build-dir .build/linux-forwarding
```

`--forwarding` 从正式页面创建 UDP 目标、查询实际草稿采集点、选择映射并保存；核对双 CAS 和原操作证据、保存不发送、已发布读取和源点正式 schema。授权发布后接收真实 Framework 原生 UDP 报文，核验布尔值、数据质量与 UTC 毫秒源时标；中心停止和两服务重启后继续验证实际输出与唯一采集。保留既有首次/二次发布及失败恢复断言，不拦截接口、不注入工件或运行状态。截图位于 `/tmp/powercommscada-forwarding-browser/`，可选响应只保存业务载荷，不含 Cookie/CSRF。IEC104/Modbus 输出的现场互操作不由该 UDP 测试代替，范围见 [中心转发接口](../../docs/interfaces/中心转发配置接口.md)。

设备目录首切片可在同一真实链路追加页面验证：

```sh
POWERCOMMSCADA_EQUIPMENT_ARTIFACT=/tmp/powercommscada-equipment-browser/responses.json \
python3 tests/tools/run_minimal_loop.py --build-dir .build/linux-equipment \
  --only-browser --equipment --browser /usr/bin/google-chrome
/usr/bin/python3 tests/contracts/validate_equipment.py /tmp/powercommscada-equipment-browser/responses.json
python3 tests/tools/run_equipment_mysql.py --build-dir .build/linux-equipment
```

`--equipment` 从实际页面创建站点、区域、手工设备和无损属性，选择真实草稿点位并保存；读取持久操作回执，确认保存不安装运行目录，再经授权发布验证设备详情及既有实时点浏览。截图位于 `/tmp/powercommscada-equipment-browser/`；可选响应文件只记录设备业务载荷，不含会话/CSRF。独立 MySQL 用例验证 CAS、回滚、结果未知、引用保护及重启查证。当前只支持工程范围设备授权，模板、主归属、祖先授权、完整包任务和国产库仍待建设，详见 [设备接口](../../docs/interfaces/设备目录与手工设备接口.md)。

此测试通过真实 Chromium 页面操作完成：登录 → 选择工程 → 草稿 → IEC104 通道与逻辑点 → 生成工件 → 首次激活任务 → 授权派发 → 运行监视与历史查询 → 克隆草稿新增点位 → 二次发布及失败恢复。

SCADA 和 Forward 均使用独立服务进程，MySQL 使用真实的临时 MySQL 8 实例。IEC104 设备为 Framework 的回环模拟器；没有 HTTP mock、浏览器路由拦截、工件注入或预置已发布工程。模拟器控制端口只由测试脚本使用，绑定回环且校验临时令牌，不编入产品。

## 前提

- Linux、非 root 用户；本机有 MySQL 8 的 `mysqld` / `mysql`、OpenSSL、Python 3.10+、Node 20+。
- Qt6 的 QMYSQL 插件及客户端运行库可用；需要额外插件目录时设置 `QT_PLUGIN_PATH`。
- 本仓 `linux-scada` 构建的两个服务与 Framework/app 链接依赖。Forward 须包含 `ManagedPointSource` 恢复修复，并协商 `configReplace`、实现运行子集替换和失败恢复（见验收记录）。
- 安装浏览器测试依赖：`npm ci --prefix tests/e2e`。可用已安装的 Chrome，或在 `tests/e2e` 执行 `npx playwright install chromium`。

## 构建与运行

在仓库根目录执行，以下环境变量由本机依赖位置提供：

```bash
cmake --preset linux-scada -DQt6_ROOT="$QT_ROOT"
cmake --build --preset linux-scada --parallel 2
python3 tests/tools/run_minimal_loop.py --build-dir .build/linux-scada \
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
python3 tests/tools/run_minimal_loop.py --build-dir .build/linux-scada \
  --browser /usr/bin/google-chrome --events --reconcile
python3 tests/tools/run_event_history_mysql.py --build-dir .build/linux-scada
```

事件确认仍为 `locallyPersisted`；此处历史消费者恢复不代表告警/通知或 `targetCommitted` 已交付。


## IEC61850 MMS 纳管复现（2026-10-03）

`managed_iec61850.cjs` 使用真实生产 SCADA/Forwarder、双向 TLS 和真实 MySQL 8，设备为独立 MMS 测试进程。通过实际草稿 HTTP 创建 MMS 通道与逻辑点，再经有界 `runtimeModelBase64` 提交含 SCL 的 schema6 模型；没有绕过权限、节点归属、双版本检查或发布任务。它使用 Playwright 的 API 请求客户端，浏览器界面人工验证另记，不能把 API 请求称为浏览器操作。

先按上述 `linux-scada` 预设生成两个服务与 MMS 源夹具（`tests/forward/powercommforwarder_iec61850_fixture`），再运行：

```sh
python3 tests/tools/run_managed_iec61850.py \
  --scada-build-dir .build/linux-scada \
  --responses /tmp/mms-managed-responses.json
python3 tests/contracts/validate_managed_iec61850.py /tmp/mms-managed-responses.json
```

契约检查脚本需要 Python `jsonschema`。实库运行器严格要求 MySQL 8（不接受 MariaDB），创建独立临时数据目录及 `powercommscada_loop_mms`，清除宿主测试口令后初始化测试账号。结束时关闭独立进程和数据库，再删除临时数据；不使用现有业务库。CTest 的 `powercommscada_integration_managed_iec61850` 未配置专用测试库及显式迁移许可时返回 77，此跳过不等于实库验收。

断言覆盖首次授权发布、MMS 当前点和原始品质/源时标、MySQL 原始 SOE 去重及 `locallyPersisted` 后排空本地队列、SCL 替换、快照保存失败恢复旧资源原字节、双方进程重启和断链积压补发；篡改资源摘要、跨通道来源、缺少 CSRF 及过期 CAS 分别被拒绝。换版期间事件发送暂停，候选事件留在本地队列并在新认证会话恢复。

需要临时手工页面复核时，可在运行器前设置 `POWERCOMMSCADA_MMS_PREVIEW_SECONDS=600 POWERCOMMSCADA_LOOP_LIFETIME_MS=900000`。脚本在功能断言之后打印独立 URL、测试账号、草稿/节点范围和 `/tmp/mms-managed-model.json`；最多保留十分钟后清理。HTTPS 代理使用独立自签测试证书，机器双向 TLS 仍严格验证。浏览器无法使用该证书时，夹具专用 `POWERCOMMSCADA_LOOP_HTTP_PREVIEW=1` 仅添加该次随机 `http://127.0.0.1:端口` 的精确 Origin；不禁用校验，也不改变产品或其他测试的 Origin 与 Cookie 策略。

当前高级入口限定单节点 MMS Observe、Boolean/Real 草稿类型，普通生成器仍仅生成 IEC104 工件。现场 IED、控制/GOOSE、多节点补偿、7×24、异常断电、真实 systemd 和国产数据库不在本项短测范围内。详细结果见 [IEC61850纳管验证记录](../../docs/architecture/IEC61850纳管验证记录.md)。

## 图形编辑与运行闭环（2026-10-12）

```sh
python3 tests/tools/run_minimal_loop.py --build-dir .build/linux-scada \
  --only-browser --screens --browser /usr/bin/google-chrome
python3 tests/tools/run_screen_scene_mysql.py --build-dir .build/linux-scada
```

`--screens` 在原真实链路中从页面创建接线图、选择授权点位、保存草稿、验证预览与草稿/运行隔离，随后经授权激活读取运行图及真实点流，并检查画面继承和二次发布。测试不拦截接口，不注入页面状态。截图默认在 `/tmp/powercommscada-screen-browser/`，可通过 `POWERCOMMSCADA_SCREEN_ARTIFACT_DIR` 指定输出目录。第二条命令是独立真实 MySQL 场景仓储/CAS/引用保护与资源继承验证。两者均只创建一次性本地测试库和模拟进程；国产库、现场设备及完整工程包验收范围见 [图形功能实现记录](../../docs/architecture/图形功能实现记录.md)。

## 身份管理页面验收（2026-10-13）

先运行 `python3 tests/tools/run_identity_administration_mysql.py --build-dir .build/linux-scada --serve-for-review`，待隔离 MySQL/API 回归通过并输出本机 URL 后，再执行：

```sh
node tests/e2e/identity_administration.cjs http://127.0.0.1:<输出端口> /tmp/powercommscada-identity-ui
```

使用临时测试管理员检查用户、角色、范围绑定、系统主体、审计与调试维护审计，打开并取消编辑表单；无路由拦截或应用状态注入。桌面/移动截图和 result.json 记录实际读取、错误及配置写请求数；全部留存按钮验证固定审计上界。写入/停用/改权/审计故障回滚由独立真实 MySQL 回归验证。核验结束在隔离服务终端按 Enter 停止 SCADA/MySQL 并删除临时数据；输入 r 可用最新可执行文件重启 SCADA。不要使用此夹具连接现场或既有业务数据库。
