# PowerCommSCADA

面向电力集控与辅控场景的 SCADA 系统。目标采用 **C++17 / Qt6 Server + 统一 Web 三工作区 + 独立 Forward 进程**，复用 `PowerCommFramework` 协议与编排库，构建实时监控、告警、SOE、历史及受控操作。

> **当前状态：身份登录纵向切片可运行，其余业务仍以骨架为主。** 已有 CMake、传输适配、启动配置、健康检查、模块依赖/生命周期注册和自动化测试；回环入口已实现 `GET /api/v1/health`、`login/me/logout/password` 身份 API 及授权工程目录、工程范围用户查询和分页目录。服务端内置 `/login` Web 登录页、会话恢复、零/单/多工作区分流、退出和自助改密；Project 元数据以及身份用户/密码凭据、授权绑定和服务端会话已有领域/MySQL 切片。Forward TLS 监听可显式启用并按指纹登记完成握手，但尚无业务发布任务。工程工作区已接入只读工程和用户目录，运行监控与调试维护仍为受保护外壳，不能据此宣称完整业务系统可用。以下为目标架构，按 [需求 v1.1](docs/PowerCommSCADA_需求设计_完整合订版_v1.0.md)（沿用原文件名）、[架构视图](docs/architecture/架构视图.md)及 [实施计划](docs/architecture/实施评审与计划.md)推进。

## 1. 项目定位

**SCADA 独立建仓，采集能力复用，业务职责分离。**

`PowerCommSCADA` 负责监控业务，不重新实现 IEC 104、IEC 61850、Modbus 等协议栈，也不将告警、历史、画面等业务继续堆入 `PowerCommForward`。

| 项目 | 定位 | 主要职责 |
| --- | --- | --- |
| `PowerCommFramework/core` | 协议通信库，文档简称 PowerCore | 协议与文件解析按实际公共门面核验，不按扩展名声明支持 |
| `PowerCommFramework/app` | 可链接运行编排库 | Qt6 Release 构建及模拟协议回归已通过；真实设备与长期运行待验证 |
| `PowerCommFramework/foundation` | 按需复用的基础库 | Logging 裁剪构建已通过；完整组合受本机缺少 libsodium 阻塞，不预设数据库/任务池等已交付 |
| `powercommforwarder` | 独立 Forward 产品的建设位置 | 已链接 Framework/app，具备首次配置应用、快照恢复和主动 TLS 握手切片；管理与完整纳管仍待补齐 |
| `PowerCommSCADA` | SCADA 产品仓库 | 业务后端、Web 前端、工程模型、实时数据、告警、SOE、历史与控制 |

独立仓库不等于独立开发全部能力，也不意味着必须采用微服务。首版建议采用 **一个 Forward 进程 + 一个模块化 SCADA 后端进程 + Web 前端资源**。

## 2. 总体架构

下列 Mermaid 图为当前概览，详细的产品、进程与依赖视图见 [架构视图](docs/architecture/架构视图.md)。[历史 PNG 状态](docs/images/README.md)单独登记，旧图不作为开发或验收依据。内部通信首版选择一套版本化协议，不并列部署多种消息基础设施。

### 2.1 运行时结构

```mermaid
flowchart LR
    DEV["现场设备<br/>IED / RTU / PLC / 网关"]
    FW["PowerCommForward<br/>采集 / 归一化 / 转发 / 命令执行"]
    HMI["统一 Web / 同一登录<br/>运行监控 / 工程配置 / 调试维护"]

    subgraph SCADA["PowerCommSCADA 后端进程"]
        API["采集接入 / Web API"]
        BIZ["实时数据 / 告警 / SOE<br/>历史 / 控制 / 工程 / 权限"]
        RT["实时数据缓存<br/>最新值 / 质量 / 时间"]
        API <--> BIZ
        BIZ <--> RT
    end

    DB[("Repository / 数据库适配<br/>选定 MySQL / KingbaseES / DM")]
    ASSET[("画面与不可变资源存储")]

    DEV <-->|"IEC 104 / IEC 61850 / Modbus"| FW
    FW <-->|"数据 / 事件 / 命令 / 回执"| API
    HMI <-->|"查询 / 实时订阅 / 操作请求"| API
    BIZ <--> DB
    BIZ <--> ASSET
```

**上行链路：** 设备 → Forward → SCADA → HMI，传递遥信、遥测、SOE、质量信息、通信状态和命令结果。

**下行链路：** HMI → SCADA 控制服务 → Forward → 设备，传递经过权限和条件校验的遥控、遥调等请求。

上级平台经 Forward 接入的控制同样进入 `transport → control → integration/forward`，独立系统主体授权不由 Forward 机器身份替代。Forward 与 SCADA 是独立进程，失联不退出纳管、不开放本地配置写入口、不降级直通控制。

浏览器不直接连接设备、不绕过后端执行控制，也不直接访问数据库。实时监控数据从后端实时数据服务获取，不必经过历史库才能展示。

### 2.2 代码依赖

```mermaid
flowchart TB
    FW["PowerCommForward"]
    SCADA["PowerCommSCADA Server"]
    APP["PowerCommFramework/app<br/>运行编排库"]
    CORE["PowerCommFramework/core<br/>协议与解析库"]
    BASE["PowerCommFramework/foundation<br/>已验证基础能力"]
    INT["server/integration<br/>版本化契约与解析适配"]

    FW -.->|"版本化链接"| APP
    APP -.-> CORE
    FW -.->|"按需复用"| BASE
    SCADA -.-> INT
    INT -.->|"内部契约"| FW
    INT -.->|"文件解析，不采集"| CORE
```

这里的虚线方向为 **依赖方 → 被依赖方**。Framework 的 app/core/foundation 是库，不是网络中转进程；integration 到 Forward 表示契约客户端依赖，不是把服务链接进 SCADA。

`PowerCommCore` 不应反向依赖 SCADA 的工程、告警、权限等业务。协议原始数据到统一 `PointValue` 的转换放在 Forward 的适配层，避免协议库被上层业务模型绑定。

跨进程通信以版本化数据契约为边界，不直接发送 C++ 对象内存布局。SCADA 后端固定采用 C++17 / Qt6；协议模型到线格式的转换、质量及精度损失须显式定义。

## 3. 模块职责

### 3.1 PowerCommForward

| 模块 | 职责 |
| --- | --- |
| 通道管理 | 管理通道生命周期、连接状态、重连和运行参数 |
| 设备采集 | 调用协议库获取数据、事件和设备状态 |
| 点位映射 | 建立业务点位与协议地址之间的对应关系 |
| 数据归一化 | 转换数据类型、质量信息与时间信息，保留必要的协议原始信息 |
| 数据输出 | 向 SCADA 提供点值快照、变化数据、事件和通信状态 |
| 命令执行 | 将内部命令转换为设备协议操作，并上报执行阶段及结果 |
| 协议转发 | 按配置向其他系统输出数据；不与 SCADA 接入逻辑强绑定 |
| 运行诊断 | 提供日志、队列状态、通信统计和故障信息 |
| 配置加载 | 校验并加载通道、设备、点位映射及转发规则 |

上述为待建设目标：Forward 保持独立部署能力，只需要通信转发的现场不依赖 SCADA 业务后端。独立模式复用 Web 工程配置/调试组件；纳管需显式接管，同一实现不维护两份通信内核。

### 3.2 PowerCommSCADA Server

以下“服务”首先是同一个后端进程内的业务模块，不要求分别部署。

| 模块 | 职责 |
| --- | --- |
| 采集接入 | 管理采集节点、接收快照与增量、处理重连与节点状态 |
| 实时数据 | 维护点位最新值、质量、时间及有效性，提供查询和订阅 |
| 告警 | 按规则判定告警，管理触发、恢复、确认等状态 |
| SOE | 保存和查询事件顺序记录，保留源时标及来源信息 |
| 历史存储 | 按策略记录数据，支持时间范围查询和趋势展示 |
| 控制 | 校验权限与操作条件，管理命令状态、超时、回执和审计 |
| 工程配置 | 管理工程、站点、设备、点表、画面绑定和配置版本 |
| 用户 / 权限 | 管理身份、角色、站点 / 设备权限和操作权限 |
| Web API | 向前端提供统一的查询、订阅、配置及控制入口 |

### 3.3 Web SCADA / HMI

前端规划包含实时监控、主接线图 / 辅控画面、告警列表、SOE 查询、趋势曲线、工程配置，以及授权后的遥控 / 遥调操作。

M1 可用固定页面验证只读链路；M2 单机闭环包含基本组态编辑、图元绑定、资源与版本发布。固定告警/SOE/历史查询导出属于 M2；自由报表设计器、高级拓扑分析等另立需求，不因菜单或图示存在而承诺支持。

## 4. 数据与接口契约

### 4.1 点位身份与 PointValue

业务点位使用稳定标识，不直接将 IEC 104 的 IOA、IEC 61850 的对象引用或 Modbus 地址作为跨工程的唯一标识。

以 `projectId + pointId` 唯一定位业务点位；站点归属属于元数据，不进入身份组合。点名、站点归属、显示位置或协议地址调整不改变逻辑点身份；来源变更增加 sourceGeneration。

| 字段 | 建议含义 |
| --- | --- |
| `projectId / pointId` | 业务点位身份；站点归属独立维护 |
| `sourceNodeId / channelId` | 采集节点和通道来源 |
| `value / valueType` | 当前值及明确的数据类型 |
| `quality` | 统一质量描述，保留必要的协议原始质量字段 |
| `sourceTime` | 设备或协议提供的源时间；不存在时允许为空 |
| `receivedTime` | 采集端接收时间；与源时间分开保存 |
| `timeQuality` | 时间来源、有效性及可信度信息 |
| `streamId / sequence` | 增量流身份及流内序号，用于连续性检测与恢复 |

`streamId` 需要能够区分流重新建立或节点重启后的新序列，不能假定一个永远递增的进程内计数器足以标识所有数据。

单位、量程、显示精度、告警阈值等相对静态的属性放入点位配置，不要求每条点值更新都重复携带。质量映射应有明确规则，不把各协议的全部质量含义简单压成一个布尔值。

### 4.2 四类接口

| 接口类别 | 主要内容 |
| --- | --- |
| 配置 | 通道、点位映射、配置版本、发布结果 |
| 实时数据 | 全量快照、变化数据、节点与通道状态 |
| 事件 | SOE、设备事件、事件标识与恢复游标 |
| 控制 | 命令请求、阶段回执、执行结果、超时与取消结果 |

接口载荷应带有 `schemaVersion` 等版本信息。具体采用 HTTP、WebSocket、其他长连接或消息中间件，应在评估部署环境后确定，首版不要求引入独立消息总线。

**交互约定：**

- 首次接入通过“快照 + 与之对应的增量边界”建立状态；重连后按游标补发或重新同步，避免快照获取期间遗漏变化。
- 最新值刷新可以在明确策略下合并；SOE、告警状态变化、控制回执不能直接套用“只保留最后一条”的处理方式。
- 队列必须有容量、溢出策略和运行指标。需要断线恢复的事件，应设计持久化缓冲、去重和确认边界；实际可恢复范围受存储容量和保留策略限制。
- 补发按原有效规则及检查点重建可证明的告警历史，不重放历史声音、不触发控制；缺失输入/版本时明确报告缺口。快照不能证明离线期间没有发生告警。

## 5. 控制链路与安全边界

控制功能不等于把前端按钮直接连接到协议发送函数。建议采用以下处理链路：

```text
用户发起操作
    ↓
SCADA 服务端确认身份及目标点位权限
    ↓
检查数据有效性、操作条件与命令参数
    ↓
建立 commandId、有效期限与审计记录
    ↓
Forward 校验目标、配置版本和通道状态
    ↓
按目标设备协议执行控制交互
    ↓
上报阶段回执、最终结果及相关反馈
    ↓
SCADA 更新命令状态，HMI 显示操作结果
```

命令状态应至少区分 **受理、下发、设备响应、完成、失败、超时和结果未知**，具体状态机按协议及设备能力设计。接口返回成功、报文成功发送和设备实际动作完成，是不同层级的结果。

每条命令应具备唯一 `commandId`、目标、参数、有效期限和由服务端确认的操作者身份。需要反馈校验的操作，还应关联对应的状态反馈点与完成条件。

控制实施约束：

- 首版以只读监视为主，控制功能默认关闭，先在模拟设备和经授权的隔离测试环境验证。
- 断线重连后不自动重放已经过期或结果不确定的控制命令；不将普通数据的自动重试策略直接用于控制操作。
- 操作权限在服务端校验，并按项目要求接入现场闭锁、联锁和控制许可条件；SCADA 校验不替代设备保护与现场安全机制。
- 命令接入需要身份认证、目标授权和审计。浏览器、采集节点、数据库分别设置访问边界，不将设备控制接口直接暴露为公共访问入口。

## 6. 数据存储与配置归属

### 6.1 存储分工

| 存储对象 | 内容 | 初期建议 |
| --- | --- | --- |
| 实时数据缓存 | 最新点值、质量、时间、通信状态 | 后端进程内维护；不是必须独立部署的数据库 |
| 历史数据 | 按策略记录的点值序列 | 持久化存储，按规模确定实现 |
| 告警 / SOE / 审计 | 告警状态记录、事件、用户操作和命令结果 | 持久化保存并支持检索 |
| 工程 / 配置 | 站点、设备、点表、用户权限、规则和画面配置 | 版本化持久化管理 |

这些是逻辑数据类别，不要求分别部署四套数据库。首版可共享一套适合项目规模的持久化存储，后续再根据写入量、查询需求与保留周期拆分。

后端重启后，缓存中的旧值或持久化快照不能直接当作当前有效数据；重新同步前，应显示其恢复状态、来源时间及质量信息。

### 6.2 配置归属

SCADA 管理站点 / 设备等业务模型、画面绑定、告警规则、权限及其发布版本。Forward 管理实际运行的通道和协议参数、点位映射以及转发配置。

对于涉及同一字段的配置，必须指定一个权威来源，不能让两端各自修改后静默覆盖：

| 运行模式 | 配置处理方式 |
| --- | --- |
| Forward 独立运行 | 本地配置是该节点的权威来源 |
| SCADA 托管节点 | 正式工程配置权威归 SCADA，Forward 只保存运行子集；关闭独立人机配置写入口，退出纳管须显式解除管理权 |

配置发布应携带版本，Forward 回报实际生效版本及失败原因。凭据等敏感信息与普通工程配置分开管理，不写入仓库或明文运行日志。

工程导入提交只登记待启用版本，不改变当前运行版本或连接。激活另行授权，校验环境、当前版本和重复输出风险后进入发布；界面分别显示导入完成、发布状态和节点生效情况。详见 [接口行为与状态边界](docs/interfaces/接口行为与状态边界.md)。

## 7. 建议仓库结构

> **本节已按需求基线对齐。** 代码目录以 [`docs/PowerCommSCADA_需求设计_完整合订版_v1.0.md`](docs/PowerCommSCADA_需求设计_完整合订版_v1.0.md) 第 18 节为准，两者不一致时以需求文档为准。

`PowerCore`、`PowerForward` 保持各自仓库，不将其源码复制进 SCADA 仓库维护；本仓库通过 `server/integration/` 的适配器与版本化契约接入。

```text
PowerCommSCADA/
├── README.md
├── docs/
│   ├── PowerCommSCADA_需求设计_完整合订版_v1.0.md
│   ├── images/architecture.png
│   ├── architecture/           # 架构细节与设计决策
│   ├── interfaces/             # 接口说明与交互时序
│   └── 标准规范/                # 外部规范原文
├── contracts/                  # Web / Forward 契约、schema、错误码
├── server/                     # SCADA 后端（C++17 / Qt6，QCoreApplication）
│   ├── app/                    # 组合根、生命周期
│   ├── identity/               # 认证、角色、数据范围、会话
│   ├── project/                # 工程、版本、发布、工程包任务
│   ├── realtime/               # 数据分区、实时状态、订阅
│   ├── equipment/              # 设备、模板、点属性绑定
│   ├── alarm/  event/  history/
│   ├── control/  rules/
│   ├── screens/                # 场景、资源、校验、发布
│   ├── diagnostics/            # 受控诊断与任务
│   ├── integration/forward/    # 纳管与内部协议适配
│   ├── integration/powercore/  # 已有解析门面适配
│   ├── transport/              # HTTP / WSS 实现适配
│   └── persistence/
│       ├── repositories/
│       ├── adapters/mysql|kingbase|dameng/
│       └── migrations/
├── web/
│   ├── shell/                  # 登录、工作区选择、公共布局、任务中心
│   ├── workspaces/ops|engineering|diagnostics/
│   └── features/               # 通道 / 点表 / 转发 / 图元等共享业务组件
├── config/                     # 脱敏示例配置（本仓库补充，需求文档未单列）
├── tests/                      # 单元、契约、集成、E2E、故障、性能
└── packaging/                  # Windows / Linux 打包与部署检查
```

公共代码通过有版本的依赖或包复用接入，禁止源码复制后分叉；`server/integration/` 是接入外部仓库的唯一位置。只服务于 Forward 的通道调度逻辑仍留在 Forward 内部，不提取进本仓库。

## 8. 部署方式

### 8.1 首版单机

```text
一台部署主机
├── PowerCommForward 进程
├── PowerCommSCADA Server 进程
├── Web 前端静态资源
└── 配置与持久化数据

工作站浏览器 → PowerCommSCADA Server
```

Web 前端静态资源可由后端提供，也可通过单独的 Web 服务或反向代理提供；不强制要求 Nginx。缓存、告警、SOE、历史等模块先运行在同一个 SCADA 后端中。

上图是初期逻辑部署方案，不预先锁定数据库是否需要独立服务进程。

### 8.2 后续多站点接入

```text
站点 A：设备 ↔ Forward A ─┐
站点 B：设备 ↔ Forward B ─┼─↔ SCADA Server ↔ 工作站浏览器
站点 C：设备 ↔ Forward C ─┘
```

这是 **多个采集节点接入一个中心后端** 的扩展方式。实际跨站部署还需要明确网络访问边界、节点身份、时钟与质量处理、断线恢复及命令路由。

双机热备、主备控制权、跨区域灾备等不属于首版默认能力，需要单独设计和测试，不能仅通过增加一个后端实例就视为已经实现。

## 9. 开发阶段

与需求 §19 使用同一里程碑，不另维护一套范围：

| 阶段 | 出口 | 当前状态 |
| --- | --- | --- |
| M0 复用与基线 | 外部库真实构建/最小收发、技术基线、分模块前置门槛 | Core/App 模拟回归完成；完整 Foundation、真实互操作与决策门待完成 |
| M1 集成底座 | 统一登录、Forward 服务化/纳管、单库与真实只读链路 | health、登录/me/退出/改密、授权工程目录、工程范围用户查询和分页目录、密码摘要、认证/会话编排、有界身份工作线程、SecretRef/MySQL 组合根及 MySQL Project/Identity/Authorization/Session 首切片已完成；持久审计、完整用户管理和纳管待实现 |
| M2 单机 SCADA | 三工作区、基本组态、告警/SOE/历史、受控操作、完整包与独立激活 | 待实现；控制默认关闭 |
| M3 三数据库 | 实库 Repository 语义与全部九种迁移组合 | 当前延后；MySQL 先行，KingbaseES/DM 只保留接口且不得宣称支持 |
| M4 大容量 | 显式分区、声明负载与恢复测试 | 待验证，不包含自动主备承诺 |
| HA 独立专项 | 冻结 RTO/RPO、仲裁与防双主后验收 | 未冻结，不宣称支持 |

模块生命周期骨架已完成，但不改变上述 M1 状态。W-ENV 与早期开发并行准备；工程包参与器从首个持久化实体开始建设。评审结论见 [实施计划](docs/architecture/实施评审与计划.md)，可直接排期的纵向切片与阶段出口见 [渐进式实施方案](docs/architecture/渐进式实施方案.md)。

## 10. 测试重点

| 测试类别 | 重点场景 |
| --- | --- |
| 数据模型 | 点位唯一性、类型转换、协议质量映射、源时间缺失与无效 |
| 数据同步 | 首次快照、快照期间变化、重复消息、乱序、重连及节点重启 |
| 告警与 SOE | 触发 / 恢复 / 确认、事件去重、时标保存、持久化失败 |
| 控制 | 无权限、无效质量、过期命令、重复请求、设备拒绝、超时及结果未知 |
| 配置 | 错误映射、版本不一致、发布失败、重启恢复和回滚 |
| 存储与运行 | 磁盘空间不足、队列满、缓慢消费者、长时间运行和资源增长 |

通过模拟设备和回放数据完成主要逻辑验证；真实设备测试只在授权范围内进行。性能目标需在确定点数、更新频率、事件峰值和保留周期后设定，不在当前阶段声明未经测量的吞吐量或实时性指标。

## 11. 技术选型与启动说明

C++17 / Qt6 / QCoreApplication 为服务端基线；Web 建议 TypeScript + Vue3，组件与渲染库待验证。当前实施先闭环 MySQL；KingbaseES/DM 保留统一适配接口并延后，接口存在不代表支持。外部库复用版本、HTTP 入口与发布许可结论仍需按实施门槛确认。

服务端要求 CMake 3.22+、MSVC 2022 与 Qt 6.5+。预设不再绑定某台机器的 Qt 安装目录，运行前通过 `QT_ROOT` 指向 `msvc2022_64` 套件。当前复验组合为 Windows / MSVC 19.44 / Qt 6.10.3 / CMake 3.24.2。

```powershell
$env:QT_ROOT = 'C:\Qt\6.10.3\msvc2022_64' # 按本机安装位置调整
cmake --preset windows-msvc-qt6
cmake --build --preset windows-msvc-qt6-debug
ctest --preset windows-msvc-qt6-debug
$env:PATH = "$env:QT_ROOT\bin;$env:PATH"
& '.\.build\windows-msvc-qt6\server\app\Debug\powercommscada-server.exe' -c config/server.example.json
```

使用 SCADA 侧的 Framework/app 运行模型校验器时，需先安装同一 Qt 6 构建的 `PowerCommApp 0.7` 包，并在配置阶段通过 `CMAKE_PREFIX_PATH` 指向安装前缀、设置 `POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION=ON`。默认构建不链接该包；此时校验器明确拒绝模型，发布状态机无法开始准备。校验器目前只接受 Framework/app 编码器的规范字节，并对无外部资源模型执行静态和预检；它尚未接入服务端发布 API。

身份组合根示例见 `config/server.identity.example.json`。示例只保存 `env:` SecretRef，不保存数据库口令或 pepper；部署进程启动前必须由环境提供对应值。经明确授权使用 MySQL 空口令时，将 `identity.mysql.allowEmptyPassword` 设为 `true` 并删除 `passwordSecretRef`，两者不能同时设置；pepper 仍必须通过非空 SecretRef 提供。启用 identity 时必须配置精确的 `allowedOrigins`，并强制监听回环地址，由同机 HTTPS 入口代理后再供浏览器访问。启动后访问 `/login`。当 `bootstrapDefaultAdministrator` 为 `true` 且库中不存在 `admin` 时，服务端以单事务创建 `admin/admin123`、待激活的默认工程、全权限角色和工程范围绑定；已有 `admin` 时绝不覆盖或重置。首次登录后可在 Web 页面修改密码；改密成功会撤销该用户全部会话。正式部署必须在开放入口前替换默认凭据。

Forward TLS 入口默认关闭。隔离测试时可在启动配置中显式设置
`forwardIngress.enabled=true`、`listenAddress`、`port`、
`serverCertificatePath`、`serverPrivateKeyPath`、`caCertificatePath`，并在
`registrations` 数组中逐项填写小写十六进制 `certificateSha256`、`nodeId`、
`machineIdentityId` 和非空 `projectIds`。证书文件不存入仓库。该登记仅允许
握手；当前 Welcome 不带可用配置修订，未开放配置发布和点值接收。

本地已完成构建并准备好 `config/local/mysql-test.ps1` 与 `config/local/server.identity.json` 后，也可直接双击根目录的 `start-server.bat`。脚本会加载本地 MySQL 配置、补齐 Qt/MySQL 运行库路径并以前台方式启动服务；按 `Ctrl+C` 停止。脚本中的默认 pepper 只用于本机开发，正式部署必须通过环境变量注入独立密钥。

示例仅监听 `127.0.0.1:8080`。身份 HTTP 边界已严格解析 v1 JSON，登录、退出和改密要求精确 Origin，使用 `Secure + HttpOnly + SameSite=Strict` 的最小路径 Cookie；CSRF 令牌由高熵会话令牌单向派生、在登录/me 响应中返回并通过 `X-CSRF-Token` 回传，原始会话令牌不进入 JSON、日志或数据库。`login/me/logout/password` 均通过有界身份线程访问 MySQL，`me` 逐次复核用户、期限、撤销状态和 `authzVersion`，退出幂等撤销。内置 Web shell 不保存口令或令牌到 localStorage，工作区入口只使用服务端的 `availableWorkspaces`。专用 MySQL 8.0.46 测试库已验证默认管理员创建、三个工作区授权、真实 HTTP 登录与改密、旧会话失效及越权拒绝。ProjectRevision v5、LogicalPoint v6 和 Channel v7 公共元数据提供草稿仓储与记录级工程包编解码，v8 增加草稿派生运行工件；草稿写入不切换活动修订。当前仍没有持久化/多实例共享限流、可查询的持久认证审计、订阅撤权、协议参数/来源绑定与发布、ZIP64/磁盘暂存或工作区业务页面；结构化安全日志只是诊断首切片，不等于完整审计能力。外部构建范围见 [P0 / W0b 验证记录](docs/architecture/P0-W0b验证记录.md)，身份安全边界见 [身份与会话安全基础设计](docs/architecture/身份与会话安全基础设计.md)，D4/W7a 边界见 [持久化与工程包基础设计](docs/architecture/持久化与工程包基础设计.md)。

## 12. 范围与维护约定

M2 首版覆盖单机业务闭环、基本画面编辑与受限规则，不包含任意脚本、复杂视频、专用门禁/锁控、自动主备和未经验证的协议能力。当前迭代只实现 MySQL；原 M3 三库目标延后，除非后续重新启动该阶段，否则 KingbaseES/DM 始终标为未适配。

集控与辅控共用采集、点位模型、告警、历史、权限等底座，但各自的设备模型、画面、规则和流程需要根据实际项目补充。仅列出通用模块，不等于已经覆盖所有现场业务。

现场场景与规范适用性登记在 [需求与验收追溯](docs/architecture/需求与验收追溯.md)。尚未逐条核对行业规范，不声明已经符合；原规范文件保持只读。

后续每次架构调整应同步更新职责边界、接口版本、配置归属和对应测试。项目许可证、依赖清单及可复用代码范围由维护者确认后补充。
