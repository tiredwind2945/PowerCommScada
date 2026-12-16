# PowerCommSCADA

PowerCommSCADA 面向变电站采集转发、电力辅控和集控。三种业务共用一套 React Web，安装时选定实例业务，日常登录只验证账号。服务端采用 C++17 和 Qt 6。SCADA Server 提供 Web 入口和业务 API，Forward 独立执行采集与转发。通信协议和采集编排复用外部 `PowerCommFramework`。

## 业务模式

| 安装业务 | Web 工作区 | 普通安装的数据存储 |
| --- | --- | --- |
| 采集转发 `forward` | 采集通道、点表、转发目标、实时点值及通信诊断 | 本机 SQLite |
| 电力辅控 `auxiliary` | 五步建站、设备配置与位置、站区和楼层监控、告警及控制记录 | 实例专属 MySQL |
| 集控 `central` | 采集配置、图形组态与运行画面、实时点表、告警和历史 | 实例专属 MySQL |

辅控从「设置本站」进入建站，依次导入点表、配置设备、导入图纸，再「检查并启用」。设备配置和位置共用工作区，支持从 PDF 生成楼层底图与待复核的设备位置。运行时在站区总览和子系统位置视图中查看设备状态。实际设备操作须满足服务端启用、权限和控制许可条件。 [辅控建站与 PDF](docs/modules/辅控建站与监控.md) · [控制启用条件](docs/interfaces/协议控制显式启用.md)

受管采集节点可同时接入 IEC 104 和 IEC 61850 MMS。MMS 通道使用站级 SCL 选择接入点、报告实例和测点，点值保留可用的源时标和品质。节点可按工程配置向上级系统转发 IEC 104 数据。 [MMS 纳管契约](docs/interfaces/IEC61850纳管契约.md) · [协议验证记录](docs/verification/IEC61850采集接入-2026-11-27.md)

## 各业务的告警与历史数据

| 业务 | 告警与查看入口 | 历史记录与查看入口 |
| --- | --- | --- |
| 采集转发 | 提供实时点值和通信诊断，无 SCADA 业务告警。 | 不留史。本机 SQLite 保存配置，SOE 接口仅提供当前运行期间的有界事件缓冲。 |
| 电力辅控 | 站区总览和设备视图展示告警摘要，「运行监控 → 告警」可查看当前告警、确认和查询历史。 | 留史点按已发布策略选用实时增量或持久事件作为来源。可从实时点表查询点位历史，从设备详情查看已配置量测的趋势和原始 SOE。 |
| 集控 | 「运行监控 → 告警」可查看当前告警、确认和查询历史。 | 留史点按策略记录实时历史，同时独立记录设备实际上送的 SOE。可从「运行监控 → 历史数据」、实时点表或已绑定测点的组态图元进入历史查询，支持按画面批量选取留史点。 |

- **告警持久化**。辅控和集控由 SCADA Server 按已发布规则判定，实例专属 MySQL 保存规则、运行状态及发生、恢复、人工确认等转换。恢复和确认各自记录。历史按时间和点位查询，有权用户可导出 JSON。 [告警状态边界](docs/interfaces/告警判定与状态边界.md) · [告警历史导出](contracts/alarm/v2/history-export.md)
- **留史策略与存储**。辅控和集控的新采集点默认不留史，工程发布后按选点策略写入实例专属 MySQL，每个工程最多 10,000 个留史点。新启用点位通常按值或品质变化记录状态量，遥测和累计量按品质变化及 60 秒周期条件记录，周期由新观测触发。采集样本、计算样本和 SOE 分别存储，源时标和品质随原始记录保留。SOE 按事件身份去重，同值的不同事件分别保存。停用留史后，已保留的样本仍可按权限查询。 [留史选点](docs/interfaces/集控留史选点接口.md) · [本机采集 API](contracts/forward/local/v1/README.md)
- **保存期限与报表**。辅控和集控在「采集配置 → 高级配置」设置采集和计算历史的保存期限，范围为 1～36,500 天，默认 1,095 天，随工程发布生效。实际删除由受保护的清理任务执行。两种业务共用报表服务，可按权限生成定时报数、统计、告警和 SOE 报表。 [历史保存期限](contracts/project/engineering/v1/历史数据保存期限.md) · [历史查询与清理](docs/interfaces/历史导出聚合与保留清理.md) · [报表契约](contracts/report/v1/README.md)

## 界面截图

### 采集转发 · 实时数据

采集转发与辅控工作区共用科技蓝配色。截图中的本机实例接入 IEC 104 模拟装置，实时点表显示遥测、遥信、数据质量和接收时间。

![采集转发实时点表，左侧列出采集通道，右侧显示点值和数据质量](docs/images/product/forward-realtime.png)

### 电力辅控 · 运行监控

以下截图来自辅控评审实例。架构图和原理图分别展示环境监控的参考架构与参考回路。

**站区鸟瞰**

![辅控站区鸟瞰，显示主变区、楼层入口、站区照明和告警摘要](docs/images/product/auxiliary-birdseye.png)

**分系统总览**

![辅控分系统总览，以卡片展示各子系统的设备数、数据可用情况和异常状态](docs/images/product/auxiliary-overview.png)

**二层平面图**

![辅控二层平面图，显示房间轮廓和按位置聚合的环境监测设备](docs/images/product/auxiliary-floor-plan.png)

**环境监控架构图**

![环境监控参考架构图，展示监控层、通信层、控制层和设备层](docs/images/product/auxiliary-architecture.png)

**环境监控原理图**

![环境监控参考原理图，展示供电、控制器、回路与通道](docs/images/product/auxiliary-schematic.png)

**安全防卫位置视图**

![安全防卫位置视图，显示一层平面图上的设备位置及侧边设备目录](docs/images/product/auxiliary-security-monitoring.png)

## 数据流向

### 辅控和集控的受管采集

```mermaid
flowchart TD
    DEVICE["现场设备 / IED"] -->|IEC 104 或 IEC 61850 MMS| FORWARD["Forward 采集节点"]
    FORWARD -->|按配置经 IEC 104 转发| UPSTREAM["上级系统"]
    FORWARD -->|内部双向 TLS 上送点值和 SOE| INGEST

    subgraph SCADA["SCADA Server"]
        INGEST["接收与校验"] --> RT["实时点库（内存）"]
        INGEST --> PROCESS["历史、事件与告警处理"]
        PROCESS -->|按策略持久化| DB[("SCADA 业务库")]
        RT -->|实时点集快照| HTTP["HTTP API"]
        RT --> WS["WebSocket 订阅接口"]
        DB -->|历史、事件、告警与工程数据| HTTP
        HTTP -->|保存草稿、检查及发布| CONFIG["工程配置与发布"]
        CONFIG -->|保存草稿与版本| DB
    end

    HTTP <-->|HTTP 请求与响应| WEB["浏览器"]
    WS -->|WebSocket 实时推送| WEB
    CONFIG -. 经 TLS 下发已发布运行配置 .-> FORWARD
```

- **实时点表和辅控设备值**先通过 HTTP 读取点集快照，再通过 `/api/v1/realtime/points/set/subscribe` 接收更新。断线重连时重新读取快照。 [运行数据接口](contracts/http/v1/runtime-data-browser.md)
- **集控组态画面**通过 `/api/v1/screens/subscribe` 接收测点快照和后续增量。 [集控画面接口](docs/interfaces/集控高密度接线图.md)
- **工程草稿、历史和告警**走 HTTP。辅控监控页每 15 秒读取告警状态。工程保存、发布、节点实际生效是三个状态，节点配置随发布流程下发。 [受管部署与发布](docs/architecture/ADR-0009-统一管理入口与纳管采集部署.md)

### 本机采集转发

```mermaid
flowchart TD
    DEVICE["现场设备"] --> FORWARD["Forward 采集进程"]
    FORWARD -->|按配置转发| UPSTREAM["上级系统"]
    FORWARD <-->|Unix 套接字| LOCAL["本机 Web 服务"]
    LOCAL <-->|读写配置| DB[("本机 SQLite")]
    LOCAL <-->|HTTP 查询与配置| WEB["浏览器"]
    LOCAL -->|WebSocket 实时推送| WEB
```

浏览器通过 `/api/forward-local/v1/realtime` 接收本机点表快照和增量。通道、转发配置及其发布通过本机 HTTP API 管理。 [本机服务路由](server/app/src/composition/LocalForwardMain.cpp)

## 安装与运维

Linux 新装只使用统一安装器，默认采用同机 systemd 用户服务和回环端口 `18080`。采集转发使用本机 SQLite。MySQL 是辅控和集控的唯一业务数据库，由安装器为新实例创建专属数据库。辅控新装默认启用 PDF 导入和 OCR，使用包内依赖及模型，宿主需要匹配的 Python 和 bubblewrap。 [架构与兼容范围](docs/architecture/README.md) · [安装说明](packaging/product/ONE-CLICK.md) · [部署 v5](contracts/deployment/v5/README.md)

**安装器用于全新安装。对已有实例目录再次执行会清空该实例的工程、数据库、账号和凭据。** 使用完整包内的 `install/bin/install.py`，或运行单文件安装器。以下示例使用新建的辅控实例目录。

```sh
python3 .build/delivery-artifacts/powercommscada-linux-dev.pyz \
  --business auxiliary \
  --directory "$HOME/powercommscada-auxiliary" \
  --port 18080
```

新实例在安装时确定业务，完整包和单文件安装器共用这一个入口。既有实例按原安装记录启停、备份和原地更新。 [运行维护](packaging/product/ONE-CLICK.md#运行维护) · [本机运维工具](tools/ops/README.md)

- **辅控工程备份**在左侧「工程配置」的最后一项「工程备份与还原」中导出已保存草稿或已发布版本。导入 ZIP 后在目标工程创建新草稿，检查并发布后生效。 [工程备份与还原](docs/modules/工程配置与备份.md#辅控工程-zip)
- **实例级维护备份**按适用环境执行，可将副本恢复到待启用核查状态。 [实例备份与恢复核查](docs/interfaces/普通ZIP备份恢复最小操作说明.md)

## 构建与测试

源码构建需要 CMake 3.22+、支持 C++17 的编译器、Qt 6.10+、ZLIB、OpenSSL 3.x Crypto 和匹配的 PowerCommFramework。Web 构建需要 npm，以及 Node.js 20.19 或更新的 20.x 版本，或 Node.js 22.12+。`QT_ROOT` 指向 Qt 安装目录。外部 Framework 源码默认查找同级的 `powercommframework`，可通过 CMake 参数 `-DPOWERCOMMFRAMEWORK_SOURCE_DIR=...` 指定。 [依赖锁与校验](packaging/dependencies/README.md)

```sh
cmake --preset linux
cmake --build --preset linux
ctest --preset linux
```

Linux 预设使用 Ninja，默认 Debug，输出 `.build/linux`。Windows 配置预设为 `windows`，构建和测试预设为 `windows-debug`、`windows-release`，输出 `.build/windows`。 [测试入口和环境要求](tests/README.md)

```sh
npm --prefix web ci
npm --prefix web test
npm --prefix web run build
npm --prefix web run verify:build
```

手动构建的正式 Web 输出到 `web/dist/scada`。CMake 在构建目录下生成 `web/scada` 并嵌入服务。 [Web 开发与预览](web/README.md) · [本机开发启动](tools/dev/README.md)

## 生成 Linux 开发包

```sh
./packaging/package-linux-dev.sh
```

脚本使用独立的 `.build/linux-package` 目录构建 Release 开发包，在 `.build/delivery-artifacts/` 下生成两份产物。

- `powercommscada-linux-dev.tar.gz` 是完整软件包。
- `powercommscada-linux-dev.pyz` 是内置完整包的单文件安装器。

正式发布须通过产品打包器的发布门禁。 [产品交付说明](packaging/product/README.md)

## 目录职责

| 目录 | 内容 |
| --- | --- |
| `server` | 应用装配、业务内核、Forward、持久化适配和原生 CLI |
| `web/app`、`web/hosts` | 登录、路由、统一外壳和服务端宿主适配 |
| `web/workspaces`、`web/features`、`web/shared` | 工程与运行工作区、业务功能和共享组件 |
| `web/dev` | 工程评审、原型和独立开发预览 |
| `contracts`、`config` | 版本化接口和数据格式、示例配置 |
| `install/bin`、`packaging` | 普通安装入口、打包及部署实现 |
| `tools`、`tests` | 开发运维工具与单元、集成、浏览器和验收测试 |
| `docs` | 模块说明、架构决策、接口和专项验收 |

## 文档

- 当前业务和操作流程见[模块文档](docs/README.md)。产品设计要求见[需求基线](docs/PowerCommSCADA_需求设计_完整合订版_v1.0.md)。
- 服务边界和设计决定见[架构视图](docs/architecture/架构视图.md)、[持久化说明](server/persistence/README.md)和 [ADR 索引](docs/architecture/README.md)。
- 现场设备、数据库、平台与容量的实际验收范围见[专项验证记录](docs/verification/README.md)。仓库协作规则见[AGENTS.md](AGENTS.md)。

### 本机 IEC104 控制的 Framework 依赖

需要本机 IEC104 控制的构建请设置 `-DPOWERCOMMSCADA_REQUIRE_NATIVE_104_BRIDGE=ON`。
使用同一 Framework 修订生成的 Core 1.5.1 / App 0.10.1 或兼容后续 SDK，重新编译消费者。
安装包方式通过设置空的 `POWERCOMMFRAMEWORK_SOURCE_DIR` 并指定 SDK 前缀启用；
配置阶段会实际编译并链接所需接口。没有这些接口的旧 SDK 仍可构建，不会启用本机
IEC104 控制入口；在明确要求本机入口的构建中则直接报错。
