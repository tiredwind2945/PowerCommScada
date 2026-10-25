# PowerCommSCADA

2026-10-24 设备安全底座：独立点主归属、显式祖先只读授权、当前安全图/墓碑、发布安装栅栏及范围运行页面已接入。实现、真实故障与开发交付证据见[实施与验证](docs/architecture/设备安全底座首轮实施与验证-2026-10-24.md)；普通跳过、国产库、Windows、systemd、现场与容量分别登记，不据此宣称完整设备模型或规则完成。

面向数据采集转发、电力集控与辅控场景的模块化系统。采用 **C++17 / Qt6 服务端**，在同一仓库统一构建 **Forward + SCADA Server**，按转发、辅控、集控场景部署；复用外部 `PowerCommFramework` 协议与编排库。SCADA 目标提供统一 Web 三工作区、实时监控、告警、SOE、历史及受控操作。

2026-10-23 辅控只读监视增量：新增安防与七类专业设备的隔离IEC104样例，九设备38点、19点SOE及19点量测历史，贯通原工程清单、角色/极性、防区、授权发布和正式辅控详情。控制开关全部关闭，累计量两项仍未配置；实际范围、失败修正和验收证据见[第三批实施记录](docs/architecture/第三批只读监视实施记录-2026-10-23.md)。真实对端、现场、Windows、国产库及容量长稳继续待验证。

2026-10-23 辅控受控执行增量：正式联动入口接入同节点两步协议场景、独立反馈、有限内部主体联动，以及原日志查证与双人解除未知占用；源绑定、设备与实际协议端点分别互斥。默认控制、自动协议和解除开关均关闭，当前验证限定临时真实MySQL与IEC104模拟环境，详见[第二批实施记录](docs/architecture/第二批受控执行实施记录-2026-10-23.md)。

2026-10-13 实施收口已按用户确认的顺序开始：正式 CAD Worker 交付与输出待值导致恢复捕获失效的组合问题已修复，两产品、实库及联合浏览器开发基线通过；完整备份范围确认为整个 SCADA 实例。后续工程包/一致性备份、完整数据恢复、统一 Web 和规则/设备模型的出口及本轮验证边界见[实施收口顺序与联合验收](docs/architecture/实施收口顺序与联合验收.md)。这不表示完整 M2 或生产发布已完成。

2026-10-16 DXF 工程链路增量：工程原图可直接转换为正式场景底图，从真实设备目录定位、保存、更新原图并随授权发布进入运行页。底图/设备关联参与既有工程包、克隆引用重写和目录引用检查；原件仍限 2 MiB/份、合计 8 MiB，位置由工程人员确认，DWG 须先转换。实测范围与限制见[工程配置落地验证](docs/architecture/工程配置落地验证记录.md)。

2026-10-16 辅控画面增量：正式运行与工程草稿预览接入辅控原型的固定业务页面，按真实设备分类、点位槽及当前授权展示；集控以图元组态为主要方式，辅控保留图元备选。站区插图仅作模块导航，可选位置图复用已发布 CAD/设备定位场景。验证与剩余配置能力见[接入记录](docs/architecture/辅控固定业务页面接入验证记录.md)。

本机可运行的[六模块辅控演示工程](docs/architecture/辅控六模块可运行演示工程.md)包含33台原型设备、98点、6条IEC104采集通道、原型两层平面位置图，以及告警/历史/隔离模拟控制。使用独立MySQL与SCADA/Forward进程，经正式API生成并发布；构建后运行 `python3 tests/tools/run_auxiliary_demo.py start`，入口默认为 <http://127.0.0.1:18080/ops>。

工程包阶段已落地全实例共同MySQL快照和认证加密捕获/校验本机工具；包含全局身份与NULL工程审计，并以并发提交和真实浏览器数据验证。v31准备增量加入持久任务、32个参与器、显式实例授权和私有密文导入预检；旧v30的31项捕获保持可验证。任务状态与审计同事务，预检成功只达到Staged，报告仍为`commitEligible=false`。SCADA使用OpenSSL3.x Crypto，工具与边界见[实例快照捕获工具](docs/interfaces/实例快照捕获工具.md)、[持久任务](docs/interfaces/持久工程包任务基础.md)和[实例授权](docs/interfaces/实例工程包操作授权.md)。认证源目录、真实MySQL目标共同快照和身份/实体冲突及秘密依赖计划已接入内部复核服务，计划始终不可执行，见[恢复计划与门禁](docs/interfaces/恢复计划与安全门禁.md)。应用屏障、HTTP/任务中心、实际秘密解析/重封装、业务恢复SQL提交和独立激活仍待接入。

2026-10-23 起按 [ADR-0005](docs/architecture/ADR-0005-统一产品构建与场景部署.md) 使用一个产品版本与完整两服务构建，按场景选择 `Forward` / `Scada` 安装组件：转发仅运行独立 Forward，辅控/集控复用同一 SCADA 内核，可同机或按中心/节点角色分机部署。旧两 profile 与产品预设直接移除；仅 Forward 的运行与依赖仍独立，不要求 SCADA 业务数据库。旧 Forward 源码于 2026-10-11 迁入本仓，来源与边界见 [ADR-0003](docs/architecture/ADR-0003-单仓模块化与Forward迁移.md)。历史联调记录保留原日期与环境；本轮范围和实际结果见[验证记录](docs/architecture/统一构建与场景部署验证记录-2026-10-23.md)。

Web 目标为同一应用：采集、点表、转发和通信维护是公共模块，完整 SCADA 加入运行画面、告警、历史等业务页面，独立转发版只装配公共部分。第四阶段首轮采用一个 React 外壳与根依赖锁，一次生成两份静态宿主资源，见 [ADR-0006](docs/architecture/ADR-0006-统一Web宿主与静态装配.md)及 [Web 使用说明](web/README.md)。Forward 令牌与 SCADA 账号会话、草稿/应用与中心发布语义分别适配，能力提示不代替服务端授权。

2026-10-13 工程包隔离写入增量：完整认证typed载荷按目标密钥域重封装到独立SQL代次，写后从SQL读回核验，任务/封存/取消/启动中断与审计使用同一事务。v32新增两表和第33个FullBackup参与器；旧source30/31保留对应31/32项范围。Isolated仅表示隔离载荷已存，正式待启用登记、live实体安装、秘密/身份恢复及激活仍未交付，见[SQL隔离接口](docs/interfaces/实例恢复隔离与完成状态.md)和[收口记录](docs/architecture/实施收口顺序与联合验收.md)。

2026-10-13 中心转发配置已接入正式工程工作区：从同一草稿选择实际采集点，配置目标、输出地址、类型化变换和发送策略，经双版本保存、模型检查与授权发布部署到节点。首切片覆盖同节点 IEC104 输入到 IEC104 Server、只读 Modbus TCP Server 和 UDP Sender；协议编码限制、持久化与实际验证范围见 [中心转发接口](docs/interfaces/中心转发配置接口.md) 和 [实现与验证记录](docs/architecture/中心转发配置实现与验证记录.md)。当次未包含的统一外壳和SCADA派生点输出已有后续增量，分别见[统一Web记录](docs/architecture/统一Web首轮实施与验证-2026-10-23.md)与[辅控四项记录](docs/architecture/辅控四项实施与验证-2026-10-24.md)；不将真实UDP输出等同于目标业务持久送达。

> **2026-09-26 阶段验证（保留当次范围）：单节点 IEC104 首次激活、二次发布与失败恢复闭环已通过本地真实浏览器、独立 SCADA/Forward 进程和 MySQL 联调。** 可从登录、创建草稿、通道/点位录入、生成工件和显式激活，一直走到授权实时监视及单点历史查询；已验证设备重连、进程重启后的陈旧检查点恢复和会话退出。已增加克隆草稿、新增点位、运行子集替换和快照写入失败时自动恢复旧配置；换版会全工程停启。范围为模拟设备上的单节点配置闭环，持久确认/逐条补发及完整 SCADA 业务仍须分别验收，模块成熟度继续按对应验收证据判定。复现与限制见 [首次闭环验证记录](docs/architecture/M1单节点首次闭环验证记录.md) 、[二次发布验证记录](docs/architecture/M1单节点二次发布验证记录.md)和 [验收运行说明](tests/e2e/README.md)。目标架构继续按 [需求 v1.1](docs/PowerCommSCADA_需求设计_完整合订版_v1.0.md)、[架构视图](docs/architecture/架构视图.md)及 [实施计划](docs/architecture/实施评审与计划.md)推进。

## 1. 项目定位

**单仓维护，统一构建，按场景部署，独立服务运行。**

本仓维护 SCADA 与 Forward 的产品代码。Forward 负责采集、映射与原始转发，SCADA 负责监控业务；双方复用 Framework，不重新实现 IEC 104、IEC 61850、Modbus 等协议栈，不把 SCADA 业务模块链接进 Forward。

| 项目 | 定位 | 主要职责 |
| --- | --- | --- |
| `PowerCommFramework/core` | 协议通信库，文档简称 PowerCore | 协议与文件解析按实际公共门面核验，不按扩展名声明支持 |
| `PowerCommFramework/app` | 可链接运行编排库 | Qt6 Release 构建及模拟协议回归已通过；真实设备与长期运行待验证 |
| `PowerCommFramework/foundation` | 按需复用的基础库 | Logging 裁剪构建已通过；完整组合受本机缺少 libsodium 阻塞，不预设数据库/任务池等已交付 |
| `server/forward` | 本仓独立 Forward 服务 | 原采集/映射/转发、本地管理、SQLite 队列与纳管代码迁入，既有能力及验收范围见 `docs/forward` |
| `PowerCommSCADA` | 统一产品仓库 | 独立 Forward、模块化 SCADA 后端、统一 Web 外壳与宿主资源、共享组件及统一构建/测试 |

完整 SCADA 组合采用 **一个 Forward 进程 + 一个模块化 SCADA 后端进程 + Web 前端资源**。只做转发的现场从统一包中仅安装并运行 Forward；停止或升级 SCADA 不影响独立 Forward 的原始采集/转发。旧 `powercommforwarder` 仓库保留历史，后续构建不需要它。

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
    FW["本仓 server/forward<br/>独立 Forward 服务"]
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

表中为职责目标，实际能力按 [Forward 专项记录](docs/forward/README.md) 判定；控制默认关闭，尚未验收的功能不因源码迁移成为已交付能力。Forward 保持独立部署能力，只需要通信转发的现场不依赖 SCADA 业务后端。本地管理业务位于 `web/forward`，由 `web/hosts/forward` 接入统一 `web/app` 外壳，复用本仓公共组件；纳管需显式接管，同一实现不维护两份通信内核。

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

## 7. 单仓模块结构

> **本节已按需求基线对齐。** 代码目录以 [`docs/PowerCommSCADA_需求设计_完整合订版_v1.0.md`](docs/PowerCommSCADA_需求设计_完整合订版_v1.0.md) 第 18 节为准，两者不一致时以需求文档为准。

`PowerCommFramework` 保持外部版本化依赖，不复制协议与编排源码。Forward 产品源码单源迁入本仓 `server/forward/`；SCADA 侧仍通过 `server/integration/forward/` 与版本化契约纳管，Forward 侧适配位于 `server/forward/integration/scada/`。

```text
PowerCommSCADA/
├── README.md
├── docs/
│   ├── PowerCommSCADA_需求设计_完整合订版_v1.0.md
│   ├── images/architecture.png
│   ├── architecture/           # 架构细节与设计决策
│   ├── interfaces/             # 接口说明与交互时序
│   ├── forward/                # Forward 专项需求、归属维护与历史验收
│   └── 标准规范/                # 外部规范原文
├── contracts/                  # Web / Forward 契约、schema、错误码
├── server/                     # 两个独立服务（C++17 / Qt6，QCoreApplication）
│   ├── forward/                # 独立采集转发服务及本地管理组合
│   │   ├── app/  api/          # CLI/生命周期；管理 HTTP/TLS/WebSocket
│   │   ├── application/        # 配置、导入、恢复、指标与维护用例
│   │   ├── infrastructure/     # 归属、SQLite 队列与迁移
│   │   ├── runtime/            # Framework/app 装配、恢复、Watchdog
│   │   └── integration/scada/  # Forward 侧内部契约与纳管传输
│   ├── app/                    # 组合根、生命周期
│   ├── identity/               # 认证、角色、数据范围、会话
│   ├── project/                # 工程、版本、发布、工程包任务
│   ├── business/auxiliary/     # 辅控专属规划；集控/EMS 按实际需求增加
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
│   ├── app/                    # 唯一外壳、身份、工作区、账号与路由
│   ├── hosts/forward|scada/     # 静态宿主装配与配置权威适配
│   ├── workspaces/ops|engineering|diagnostics/
│   ├── forward/                # Forward 本地业务模块与专项回归
│   ├── dev-preview/            # 独立开发演示，不进入正式产物
│   ├── shared/                 # 同仓版本化共享输入与 UI 组件
│   └── features/               # 公共能力及 auxiliary 专属模块/正式资源
├── config/                     # 脱敏示例配置（本仓库补充，需求文档未单列）
├── tests/                      # SCADA 单元、契约、集成、E2E、故障、性能
│   └── forward/                # Forward 专项测试
└── packaging/                  # Windows / Linux 打包与部署检查
    └── forward/                # Forward 依赖锁、打包、安装升级与恢复
```

公共代码通过有版本的依赖或包复用接入，禁止复制 Framework 后分叉。SCADA 业务与 Forward 的协议/运行编排隔离，不直接调用其运行对象。Forward 分为 storage、configuration、runtime、scada_protocol、scada、application、transport 编译目标，根组合统一构建两服务并按部署组件选择安装；共享 Web 包在本仓内复用。管理契约位于 `contracts/forward/management/v1`，SCADA/Forward 内部契约继续位于 `contracts/forward/v1`。

共享能力按领域归档，辅控、集控与后续 EMS 的专属流程和页面按业务归档；宿主/工作区负责组合，公共能力不反向依赖专属业务。首轮已提取辅控规划编译目标，并将正式 Web 渲染器、资源及向导移出原型目录，详见 [ADR-0008](docs/architecture/ADR-0008-共享能力与业务目录边界.md)。

Forward 管理 SQL、连接和事务在 `server/forward/infrastructure/repositories` 的 SQLite 仓储中处理，ManagementService 与自动维护层使用领域值与仓储操作；SCADA 业务仍保持 Repository/UnitOfWork 三库边界。合仓后的必要模块化不改写原 CLI、队列格式或恢复确认语义。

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
| M1 集成底座 | 统一登录、Forward 服务化/纳管、单库与真实只读链路 | health、登录/me/退出/改密、授权工程目录、工程范围用户查询和分页目录、密码摘要、认证/会话编排、有界身份工作线程、SecretRef/MySQL 组合根及 MySQL Project/Identity/Authorization/Session 首切片已完成；用户创建/启停、角色与范围、系统主体登记、身份审计查询/导出及首次改密受限会话已补入；跨库身份恢复、共享限流和完整纳管仍待验收 |
| M2 单机 SCADA | 三工作区、基本组态、告警/SOE/历史、受控操作、完整包与独立激活 | 已实现并分批验证统一Web、工程配置、固定辅控页面、告警/SOE/历史、隔离受控执行及模板/计算/恢复/治理首版；完整实例live恢复与独立激活等出口未关闭，控制默认关闭 |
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

C++17 / Qt6 / QCoreApplication 为服务端基线；生产Web已收敛到共同React/Vite外壳与两个静态宿主，见 ADR-0004/0006；旧原生外壳迁移记录保留历史语境。SCADA 当前实施先闭环 MySQL；KingbaseES/DM 保留统一适配接口并延后，接口存在不代表支持。独立 Forward 保留专用 SQLite，不依赖 SCADA 业务数据库。外部库复用版本、HTTP 入口与发布许可结论仍需按实施门槛确认。

统一构建与部署按 [ADR-0005](docs/architecture/ADR-0005-统一产品构建与场景部署.md)。配置预设为 `linux`、`windows`，始终生成两个独立服务；旧产品预设不保留别名。

| 平台 | 配置 | 构建 / 测试 | 构建目录 |
| --- | --- | --- | --- |
| Linux | `linux` | `linux` | `.build/linux` |
| Windows | `windows` | `windows-debug` / `windows-release` | `.build/windows` |

```sh
export QT_ROOT=/path/to/Qt/6.10/gcc_64
cmake --preset linux
cmake --build --preset linux --parallel 2
ctest --preset linux --output-on-failure
# 发布构建先显式重新配置为 Release：cmake --preset linux -DCMAKE_BUILD_TYPE=Release
```

完整构建需要 Qt 6.10、ZLIB、Qt HttpServer、OpenSSL 3.x Crypto 与锁定的外部 Framework/app。仅 Forward 安装继续只带其运行依赖。部署入口见 [packaging](packaging/README.md)，软件清单及场景配置见 [deployment 契约](contracts/deployment/v1/README.md)。首轮支持 Linux 新安装及显式启停，不自动创建数据库、迁移、初始化管理员、发布工程、升级、回滚或转换场景。

`forward/standalone` 安装 Forward；`auxiliary` / `central` 默认 `combined` 安装两组件，也可用 `center` / `node` 分别安装 Scada / 纳管 Forward。辅控与集控复用业务内核与工程格式，场景名称不证明容量或多节点闭环。现有两个 Web 入口仍是过渡实现，本轮不合并页面与登录。Forward 归属变化仍按[维护流程](docs/forward/configuration-authority.md)显式处理。

Windows 同步构建与角色规则，实际构建、运行库、安装和启停仍待验证。以下为当前命令，不将旧 Windows 工具链记录当作本轮验收：

```powershell
$env:QT_ROOT = 'C:\Qt\6.10.3\msvc2022_64' # 按本机安装位置调整
cmake --preset windows
cmake --build --preset windows-debug
ctest --preset windows-debug
```

统一构建默认启用 Framework/app 运行模型校验器，与 Forward 共用一次解析的外部依赖。通过 `POWERCOMMFRAMEWORK_SOURCE_DIR` 指定外部 Framework 源码，或将该路径设为空、通过 `CMAKE_PREFIX_PATH` 使用同一 Qt 6 构建的 `PowerCommApp` 安装包。校验器目前只接受 Framework/app 编码器的规范字节，并执行静态校验和无外部资源预检；显式关闭校验器时明确拒绝模型，待授权任务不能开始准备。

身份组合根示例见 `config/server.identity.example.json`。示例只保存 `env:` SecretRef，不保存数据库口令或 pepper；部署进程启动前必须由环境提供对应值。经明确授权使用 MySQL 空口令时，将 `identity.mysql.allowEmptyPassword` 设为 `true` 并删除 `passwordSecretRef`，两者不能同时设置；pepper 仍必须通过非空 SecretRef 提供。启用 identity 时必须配置精确的 `allowedOrigins`，并强制监听回环地址，由同机 HTTPS 入口代理后再供浏览器访问。启动后访问 `/login`。管理员引导缺省关闭；仅当显式设置 `bootstrapDefaultAdministrator=true`、配置 `bootstrapInitialPasswordSecretRef=env:...` 且库中不存在 `admin` 时，服务端以单事务创建初始管理员、待激活默认工程和工程范围绑定。初始口令须通过口令策略，首次登录只能改密，成功后撤销全部会话并要求重新登录；已有 `admin` 绝不覆盖。遗留已知弱口令不能继续启动服务，须停服后使用有审计的本机恢复命令，具体步骤见 [用户管理与审计实施记录](docs/architecture/用户管理与审计实施记录.md)。

Forward TLS 入口默认关闭。隔离测试时可在启动配置中显式设置
`forwardIngress.enabled=true`、`listenAddress`、`port`、
`serverCertificatePath`、`serverPrivateKeyPath`、`caCertificatePath`，并在
`registrations` 数组中逐项填写小写十六进制 `certificateSha256`、`nodeId`、
`machineIdentityId` 和非空 `projectIds`。证书文件不存入仓库。该登记仅允许
握手。启用身份服务时，启动线程从 MySQL 已生效工程读取登记范围内的修订，
Welcome 仅向相应节点给出该修订；未发布或禁用的工程仍为空。读取失败时
服务拒绝启动。内部协调器在注入 TLS 入口时，单节点持久确认后会更新可信
修订并撤销旧会话，要求重新握手；已开放仅创建待授权任务的 HTTP 入口。TLS 点值快照和增量现可按已生效点表进入单流进程内实时分区；断线后最后值保留为陈旧视图，完整新快照才能恢复为当前值。完整视图异步合并写入 MySQL 检查点，重启时按已生效修订及点位绑定验证后仅作为陈旧值恢复。点值接收仍仅回送 `received` DataAck，不代表数据库持久提交。正常停机按默认 10 秒预算排空检查点队列；预算耗尽或数据库失败会记录未保存数量。

当前也可用 `GET /api/v1/realtime/points/latest?projectId=…&nodeId=…&pointId=…` 按当前会话 `point.read` 权限查询单点最新值；返回值明确标记断线陈旧状态。`/ops` 默认按工程名称选择，左侧通道树筛选已发布点表，右侧按页共用批量实时订阅，显示类型化值、质量、独立源/接收时间和采集状态；可从行内历史按钮或右键打开历史侧栏，也可进入独立历史目录。按 ID 单点监视保留为折叠的高级核对工具，断线旧值明确标为陈旧。入口与保护预算见 [运行点表与历史入口](docs/interfaces/运行点表与历史入口.md)。检查点仓储、三库迁移输入、完整备份记录参与器与往返测试已同步；目前只有 MySQL 适配器接入运行路径，KingbaseES/DM 迁移和真实数据库行为待环境验证。历史记录已有逐点策略判定器、提交后推进选择基线的批处理器、无损样本编码、MySQL 批量追加与时间范围查询仓储、三库 v15/v16 迁移输入及工程包 v3 策略记录。启用 Forward 入站时，生产组合根从已发布修订读取可信点位策略，已验证增量经非合并有界队列异步写入 MySQL；队列满撤销节点会话。单点游标分页及至多四点的有界历史查询和小窗保断点缩减已逐次授权接入，`/ops` 可显示单点和多点散点视图及原始表格。未配置策略的点不写历史，快照不补写。2026-10-24已接入有界大窗聚合、历史/SOE快照导出及默认关闭的受保护保留任务，并完成对应真实MySQL专项；范围见[辅控四项记录](docs/architecture/辅控四项实施与验证-2026-10-24.md)。任意密度完整趋势、运行统计/报表、全实例live恢复与独立激活以及其他协议的完整恢复仍待后续验证；普通实时received确认不提升为持久交接。

本地已完成构建并准备好 `config/local/mysql-test.ps1` 与 `config/local/server.identity.json` 后，也可直接双击根目录的 `start-server.bat`。脚本会加载本地 MySQL 配置、补齐 Qt/MySQL 运行库路径并以前台方式启动服务；按 `Ctrl+C` 停止。脚本中的默认 pepper 只用于本机开发，正式部署必须通过环境变量注入独立密钥。

示例默认监听 `127.0.0.1:8000`。Linux 可执行 `./install/start-server.sh` 前台启动；没有自定义配置时，它会在现有本机 MySQL 中创建独立项目库和账号、生成本地密钥并运行版本化迁移，详见 [本地启动说明](install/README.md)。身份 HTTP 边界已严格解析 v1 JSON，登录、退出和改密要求精确 Origin，使用 `Secure + HttpOnly + SameSite=Strict` 的最小路径 Cookie（Linux 一键启动的局域网 HTTP 预览显式启用无 Secure 前缀 Cookie）；CSRF 令牌由高熵会话令牌单向派生、在登录/me 响应中返回并通过 `X-CSRF-Token` 回传，原始会话令牌不进入 JSON、日志或数据库。`login/me/logout/password` 均通过有界身份线程访问 MySQL，`me` 逐次复核用户、期限、撤销状态和 `authzVersion`，退出幂等撤销。内置 Web shell 不保存口令或令牌到 localStorage，工作区入口只使用服务端的 `availableWorkspaces`。专用 MySQL 8.0.46 测试库已验证默认管理员创建、三个工作区授权、真实 HTTP 登录与改密、旧会话失效及越权拒绝。ProjectRevision v5、LogicalPoint v6 和 Channel v7 公共元数据提供草稿仓储与记录级工程包编解码，v8 增加草稿派生运行工件；草稿写入不切换活动修订。身份管理增量现提供可查询的持久认证与管理审计、工程范围用户/角色/系统主体管理及首次改密受限会话；接口、迁移与验证边界见 [用户管理与审计实施记录](docs/architecture/用户管理与审计实施记录.md)。共享限流、完整工程包任务、所有业务模块审计接入及跨库恢复仍待验收。外部构建范围见 [P0 / W0b 验证记录](docs/architecture/P0-W0b验证记录.md)，身份安全边界见 [身份与会话安全基础设计](docs/architecture/身份与会话安全基础设计.md)，D4/W7a 边界见 [持久化与工程包基础设计](docs/architecture/持久化与工程包基础设计.md)。

## 12. 范围与维护约定

持续开发辅控工程时，可使用本仓可选构建的[独立104/MMS模拟装置](tests/simulators/README.md)，提供常驻数据源、六模块98点配置、报警/恢复/坏品质/断线场景及点值覆盖。该工具经真实协议供Forward采集，保持独立进程，不修改已纳管工程的配置权威。协议测试和长期运行验证的实际范围以专项记录为准。

M2 首版覆盖单机业务闭环、基本画面编辑与受限规则，不包含任意脚本、复杂视频、专用门禁/锁控、自动主备和未经验证的协议能力。当前迭代只实现 MySQL；原 M3 三库目标延后，除非后续重新启动该阶段，否则 KingbaseES/DM 始终标为未适配。

集控与辅控共用采集、点位模型、告警、历史、权限等底座，但各自的设备模型、画面、规则和流程需要根据实际项目补充。仅列出通用模块，不等于已经覆盖所有现场业务。

现场场景与规范适用性登记在 [需求与验收追溯](docs/architecture/需求与验收追溯.md)。尚未逐条核对行业规范，不声明已经符合；原规范文件保持只读。

后续每次架构调整应同步更新职责边界、接口版本、配置归属和对应测试。项目许可证、依赖清单及可复用代码范围由维护者确认后补充。

2026-09-26 事件增量：认证 TLS EventBatch → MySQL 原始输入/去重/连续水位 → locallyPersisted → Forward SQLite 确认清理已接入；200 点 600 条 SOE 和生产 Application 浏览器闭环已实测。仍不代表告警/历史/通知消费者 targetCommitted，详见 [事件交接验证](docs/architecture/Forward事件持久交接验证.md)。现有未提交的首次/二次发布实现与记录保留。

通道管理已以 React 业务切片复用 `@powercomm/channel-ui/v1`，支持真实草稿列表、详情、新增、参数修改及带点位引用保护的删除。共享源码位于 `web/shared/channel-ui/`，Forward 真实管理端直接依赖同包；构建需要 Node.js/npm，运行产物内置 Web 资源。配置权威、认证与发布保持各自服务端边界，见 [实施记录](docs/architecture/共享通道组件实施记录.md)。

2026-10-03 点表增量接入 `@powercomm/point-ui/v1`：SCADA 工程配置支持草稿点定义分页、按通道引用筛选、详情、定义/历史策略编辑及实际移除输入绑定。禁用绑定仍保留引用，解除全部输入后逻辑点的稳定 ID 与类型保留；草稿保存后仍需重新生成工件及独立授权发布。Forward 复用点定义列表，保留原工程 JSON 编辑流程。实现及验证状态见 [共享点表组件实施记录](docs/architecture/共享点表组件实施记录.md)，接口见 [草稿逻辑点管理](docs/interfaces/草稿逻辑点管理.md)；本增量不代表完整点表、映射或运行能力验收完成。

同日输入绑定续增量增加 SCADA 独立 IEC104 输入来源管理，复用点表列表及完整 point PUT、`point.edit` 和双版本校验，无新实体或 API。每批至多 50 个逻辑点、当前批次每页 25 项绑定；不提供全局绑定总数/游标。单项新增、编辑和移除保留所属点及完整其他输入/历史策略，冲突后使用最新完整点重新核对，未知结果不自动重试。`@powercomm/binding-ui/v1` 同时供独立管理区、原点编辑器和 Forward IEC104 输入/输出绑定编辑使用；Forward 转换、组和路由仍由原宿主实现。接口及验证边界见 [草稿输入绑定管理](docs/interfaces/草稿输入绑定管理.md)与 [共享输入绑定实施记录](docs/architecture/共享输入绑定实施记录.md)，本增量不构成完整映射或新增协议运行能力验收。

### DWG 工程输入（2026-10-16）

正式工程资料与 2.5D 弹窗可直接选择 DWG，原件保存/备份与已有 DXF 底图、设备定位、草稿及授权发布流程衔接。当前实现 Linux 上显式配置的 ODA File Converter + bubblewrap 隔离宿主；默认关闭、不捆绑工具，Windows/macOS 仍待原生隔离适配。实测样例为 2000/2007/2018 二维图纸。配置、预算及许可边界见 [DWG 转换契约](contracts/project/engineering/v1/DWG转换.md)，实际结果见 [工程配置验证](docs/architecture/工程配置落地验证记录.md)。
