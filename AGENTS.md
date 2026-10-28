# AGENTS.md

2026-10-28 辅控 v2 正式 Web 总览及设备级中央控制入口已接入，前端验证与现场待验边界见[接入记录](docs/architecture/辅控v2正式界面接入-2026-10-28.md)。原型目录仅为历史设计基线，正式运行继续复用现有订阅、设备、告警、历史、控制和工程发布服务。

2026-10-28 辅控数据链路功能收尾：可配置原始离线保留预算、中心四帧原子组交接、告警/计算历史批提交与恢复快照门禁已接入正式路径。按用户本次要求仅完成功能，不继续构建、测试或压测；30分钟混合负载、5分钟离线及容量结论仍未验收。已有失败记录与最新修复范围见[功能状态及历史验证记录](docs/architecture/辅控混合负载与离线预算验证-2026-10-26.md)，不得把实现完成写成实测通过。

2026-10-26 数据链路内部收敛：Forward 显式数据/恢复边界阶段、统一停止与旧回调代次栅栏；中心已校验批次类型化交接；现有 health 增加同次采样的 `data-pipeline` 总览。线协议、库表、实时/持久确认等级及容量边界保持，实际回归范围见[本轮记录](docs/architecture/数据链路内部收敛与验证-2026-10-26.md)。

2026-10-26 原始流升级为必选 `recoveryObservationTransportV2`，1024条/1MiB帧、4帧窗口、中心有界组提交和累计持久ACK；两端同时升级，原记录/库表保持。4096点各1Hz、30分钟通过7372800次全链路守恒，正式浏览器p95=33ms；1000点长测按用户要求取消。四组辅控联合及完整原生回归通过；实际数据库配置、跳过项与范围见[本轮记录](docs/architecture/原始流传输V2实施与验证-2026-10-26.md)，不构成百万更新或全业务并发证明。

2026-10-25 辅控数据链路/RTDB首轮改造见[实施与验证](docs/architecture/辅控数据链路与RTDB首轮实施与验证-2026-10-25.md)：64槽不可变页与View，v1/4096边界和既有业务保持；实际通过范围以记录为准，mmap、生产多分区及百万更新验收仍单列。

2026-10-24 辅控四项首版开发闭环见[实施记录](docs/architecture/辅控四项实施与验证-2026-10-24.md)：固定模板生命周期、同工程多节点中心计算与派生输出、IEC104同节点可证明区间告警恢复、四类原始流/历史治理已通过本轮原生、真实MySQL及正式浏览器联合场景。最新schema45、55参与器；未知查原号、SQL完成不重发激活、清理默认关闭及旧回调代次栅栏保持。MMS/中心计算/跨节点完整离线恢复、Windows、国产库实库、现场/容量/72小时长稳和全实例live恢复激活仍单列；Linux开发交付不等于正式发布。

2026-10-24 设备主归属与可信范围实施见[首轮记录](docs/architecture/设备安全底座首轮实施与验证-2026-10-24.md)。当前安全目录独立于草稿/旧修订，范围策略缺省精确匹配；未知发布/提交/装载结果闭锁并查原任务。SQL 已完成任务的中心重建不得重发激活。单库有效实例租约失效后须显式重启，不能自动恢复过期证明。该安全底座首轮记录不包含后续模板、计算点和派生输出，后续开发验证范围以上述四项记录为准。

本文件面向在本仓库中工作的 AI 编码代理与协作者，说明项目边界、目录约定和协作规则。

需求背景与目标架构以 [`docs/PowerCommSCADA_需求设计_完整合订版_v1.0.md`](docs/PowerCommSCADA_需求设计_完整合订版_v1.0.md)（内容版本 v1.1，保留原文件名，含附录 A～D）为准；根目录 [`README.md`](README.md) 是概览，二者不一致时以需求文档为准。当前图见 [`docs/architecture/架构视图.md`](docs/architecture/架构视图.md)，历史 PNG 不作开发依据。本文件只补充“怎么改”的约定，不重复“是什么”。

实施顺序、已核对的外部仓库能力、已实测的工具链与待决策事项，见 [`docs/architecture/实施评审与计划.md`](docs/architecture/实施评审与计划.md)，动手前先读该计划。2026-10-11 起 Forward 单源迁入本仓，旧仓不再维护；现行归属与模块以 [`ADR-0003`](docs/architecture/ADR-0003-单仓模块化与Forward迁移.md) 为准；2026-10-23 用户采纳的统一构建与三场景部署以 [`ADR-0005`](docs/architecture/ADR-0005-统一产品构建与场景部署.md) 为准，替代旧两 profile 决定。旧验证记录保留原环境与提交语境，不表示迁移后重新验收。

统一 Web 的目标以 [`ADR-0004`](docs/architecture/ADR-0004-统一Web与产品能力裁剪.md) 为准：一套应用外壳与公共采集转发页面，完整 SCADA 装配其业务模块，独立转发版裁剪 SCADA 模块。第四阶段首轮的静态宿主装配见 [`ADR-0006`](docs/architecture/ADR-0006-统一Web宿主与静态装配.md)：根 Web 构建生成两份服务宿主资源，应用外壳与依赖锁统一；实测范围以本轮验证记录为准。

## 1. 项目一句话

`PowerCommSCADA` 是采集转发与电力集控 / 辅控共用的模块化产品仓库：**C++17 / Qt6 服务端**，统一构建 **Forward + SCADA Server** 两个独立服务，按转发 / 辅控 / 集控场景及部署角色选择安装和启动组件。SCADA 提供统一 Web 三工作区（运行监控 / 工程配置 / 调试维护）、统一登录与权限、多数据库适配、完整工程包导入导出与完整备份的目标能力。

辅控与集控共用同一套模块、页面、数据模型和工程格式，按容量改变部署，**不维护第二套业务内核**。协议与采集编排复用外部 `PowerCommFramework/core` 和 `app`；Forward 服务源码位于 `server/forward/`，保持独立进程与独立交付能力，SCADA 经契约纳管。功能成熟度以相应验证记录为准，不因合仓提升能力声明。

画面方式按 2026-10-16 用户决定区分默认入口：**辅控默认使用固定业务页面，以模块选择、设备目录和点位绑定完成配置；图元编辑器主要服务集控，并作为辅控特殊画面的备选。** 固定页面与图元画面共用设备、逻辑点及业务服务，常规辅控交付不得强制逐图元编辑。固定业务页面首切片已接入正式 SCADA 与工程预览，现有辅控图元模板保留，不自动转换或改写；模块清单、设备上下文与角色检查的后续增量及完整模板生命周期等剩余范围见 [`接入记录`](docs/architecture/辅控固定业务页面接入验证记录.md)及 ADR-0004 的画面方式补充。

## 2. 硬性边界（不要突破）

- **Framework 保持外部依赖，不复制后分叉。** `PowerCommFramework/core`（协议通信库，需求文档称 `PowerCore`）、`foundation`（基础库）、`app`（采集 / 转发运行编排库）继续版本化链接。用户授权的 Forward 一次性迁移已改变旧分仓约束：产品实现只在 `server/forward/`、`web/forward/` 等本仓目录维护，不再依赖或同步维护旧 `powercommforwarder` 仓库。SCADA 侧外部适配落在 `server/integration/`，Forward 侧纳管适配落在 `server/forward/integration/scada/`；业务模块不得直接调用协议对象，禁止为配合新命名重写协议栈。
- **一个统一构建，按场景部署。** 根构建始终包含 Forward + SCADA Server 两进程，不再提供 `POWERCOMM_PRODUCT_PROFILE` 或旧产品预设/别名。转发 `forward/standalone` 仅安装 Forward；辅控/集控 `combined` 安装两组件，`center` / `node` 分别安装 Scada / 纳管 Forward。Forward 目标的传递依赖不得包含 SCADA 身份、工程、告警、历史、画面等业务目标，仅转发运行不能要求 SCADA 业务数据库；必须保留自身鉴权、配置归属、审计和专用持久队列。统一构建不将采集嵌入 SCADA 进程，也不自动转换现有配置归属。
- **Web 统一，按能力装配。** 采集、点表、转发和通信维护属于公共模块，不继续维护独立 Forward/SCADA 两套应用外壳。完整 SCADA 页面只能通过 SCADA 工程权威与当前授权修改纳管配置；不能将本地 Forward 管理 API 嵌入统一外壳后直连节点。产品裁剪须覆盖前端产物、路由与服务端能力，不能只隐藏菜单；统一入口按 ADR-0006 与宿主契约实现，不因页面整合提升业务成熟度声明。
- **不重复采集。** 同一采集来源由唯一 Forward 节点负责；SCADA 不因需要显示而再连一次设备。
- **浏览器不直连设备、不绕过服务端执行控制、不直接访问数据库。** SCADA 路径经过 `server/transport` 与业务模块，独立 Forward 管理路径经过 `server/forward/api` 与 application；Web 不持有数据库账号，菜单隐藏不构成授权。设备控制仍收敛到下一条规定的中心授权路径。
- **控制链路单向收敛：** `transport → control → integration/forward`。命令携带 `commandId`、`projectId`、目标绑定、类型化参数、`configRevision`、`sourceGeneration`、`deadline` 与授权上下文；客户端提交的 `approved=true` 之类字段**不构成授权**。上级平台经转发通道发来的遥控同样必须进入该路径。
- **首版控制默认关闭**，只在模拟设备或经授权的隔离测试环境验证；SCADA 失联时禁止控制自动降级为直通。
- **工作区选择页只由工作区数量决定**（0 / 1 / 多），不由角色数或操作权限数决定；不能用历史选择、深链接或请求头绕过。
- **授权按“同一条角色绑定”同时满足动作与数据范围**计算，禁止动作并集 + 范围并集的错误合并；服务端对每个 API、任务、下载与 WebSocket 订阅逐次校验，撤权要影响存量连接。
- **设备可信范围按 ADR-0007：** PointAssignment 唯一主归属与设备槽引用分开；旧绑定默认 exact_v1，只有显式 descendant_read_v1 在冻结运行读取入口继承。配置、控制、导出不因祖先解析扩权；历史按当前安全目录/墓碑授权。发布及撤权覆盖最终出站栅栏，节点实际未知或图装载未完成时不报中心就绪。
- **配置唯一权威：** 纳管后正式工程配置权威在 SCADA，Forward 只保存运行子集；不出现第二处可独立改写正式配置的入口。
- **草稿不等于生效：** 保存草稿不改变运行配置；“数据库保存成功”不等于“Forward 应用成功”，必须分别呈现草稿版本、已发布版本、节点实际生效版本。
- **导入即不可信，且只生成待确认工程：** 导入提交不改 activeRevision、不自动连现场/转发/执行规则；激活另行授权并复用发布流程。激活前失败保持原运行工程；激活后部分失败按逐节点版本与补偿策略处理。
- **恢复输入不等于实时触发：** 补发告警按原规则和检查点隔离重建，保留确认记录；资料不足报告缺口，快照不补造离线事件。补发不重放历史通知或触发设备动作。
- **上级系统身份与节点身份分离：** 合法 Forward 机器身份不能代替上级控制主体授权。审批绑定具体命令内容和版本，发送前重新授权，失联不使用缓存授权继续发送。
- 业务点位使用稳定逻辑点 ID（`projectId + pointId`），协议地址、设备 IP、点名变化不改变身份；保留双点、累计量、枚举等源语义，不强制转 `bool` / `double`。
- 时间与质量不可丢失：时标与接收时间分开保存，缺失或不可信时标显式标记，不用接收时间覆盖源时间。

## 3. 目录职责

共享能力与专属业务的归属按 [ADR-0008](docs/architecture/ADR-0008-共享能力与业务目录边界.md)：公共领域不反向依赖专属业务；辅控、集控和后续 EMS 复用同一能力内核。正式 Web 模块不得依赖原型/工程评审/演示目录，演示入口复用正式实现。

| 路径 | 职责 |
| --- | --- |
| `server/app` | `QCoreApplication`、组合根、模块装配、生命周期、受控停止 |
| `server/identity` | 认证、角色、数据范围、会话、工作区注册与选择 |
| `server/project` | 工程、草稿 / 版本 / 发布、导入导出与完整备份任务 |
| `server/business` | 专属业务组合；当前 `auxiliary` 为辅控工程规划独立静态目标，后续集控/EMS 按实际需求增加 |
| `server/realtime` | 数据分区、实时状态（值 / 质量 / 时间）、查询与订阅 |
| `server/equipment` | 设备、模板、属性与点位绑定 |
| `server/alarm` | 告警规则判定与激活 / 恢复 / 确认状态 |
| `server/event` | SOE 与设备事件的接收、去重、持久化与查询 |
| `server/history` | 历史记录策略、异步批量写入与趋势查询 |
| `server/control` | 控制授权、命令状态机、幂等、审计与结果核查 |
| `server/rules` | 计算点与联动规则（依赖校验、循环检测、坏质量传播） |
| `server/screens` | 场景、图元模板、资源、校验与发布 |
| `server/diagnostics` | 受控诊断、报文跟踪、仿真/替代值与长任务 |
| `server/integration/forward` | Forward 纳管、节点身份与内部协议适配 |
| `server/integration/powercore` | 复用 PowerCore 解析门面的适配 |
| `server/transport` | HTTP / WebSocket（WSS）实现适配，保留替换能力 |
| `server/persistence/repositories` | 业务 Repository 与 UnitOfWork 事务边界 |
| `server/persistence/adapters/mysql｜kingbase｜dameng` | 各数据库适配器、方言与能力探测 |
| `server/persistence/migrations` | 版本化库表迁移脚本与迁移器输入 |
| `server/forward/app` | 独立 Forward CLI、组合根、模式与生命周期 |
| `server/forward/api` | Forward 本地管理 HTTP/TLS/WebSocket、鉴权和静态资源 |
| `server/forward/application` | 工程校验/应用/恢复、导入、指标、日志与维护用例 |
| `server/forward/infrastructure` | 配置归属、专用 SQLite SOE/普通转发队列与迁移 |
| `server/forward/infrastructure/repositories` | SQLite 管理仓储、领域返回值和事务边界 |
| `server/forward/runtime` | Framework/app 运行装配、转发恢复、线程与 Watchdog |
| `server/forward/integration/scada` | Forward 侧内部契约、纳管 TLS、点流与事件交接 |
| `web/app` | 唯一 React 外壳、登录、工作区选择、账号、路由与请求代次 |
| `web/hosts` | 静态宿主注册、身份/配置权威适配及业务模块挂载；SCADA 挂载器位于 `scada/views.jsx` |
| `web/shell/assets` | 两宿主公共外壳的现有导航图片及图标授权 |
| `web/workspaces/ops` | 运行监控工作区 |
| `web/workspaces/engineering` | 工程配置工作区 |
| `web/workspaces/diagnostics` | 调试维护工作区 |
| `web/features` | 设备 / 转发 / 图元等共享能力及 `auxiliary` 专属模块；公共设备模块不反向依赖专属页面 |
| `web/forward` | Forward 本地业务模块/适配与专项测试，不再拥有独立 npm 入口或应用外壳 |
| `web/dev-preview` | 独立开发演示，排除于正式资源与安装包 |
| `web/shared` | 统一 Web 复用的版本化输入与 UI 组件；过渡期间供现有入口共同使用 |
| `contracts` | Web 与 Forward 契约、schema、版本、错误码 |
| `contracts/forward/management/v1` | Forward 本地管理 OpenAPI 和事件 schema |
| `config` | 脱敏示例配置（本仓库补充项，需求文档未单列） |
| `tests` | 单元、契约、集成、E2E、故障、性能测试 |
| `tests/forward` | Forward 运行时、队列、管理 API 与协议专项测试 |
| `packaging` | Windows / Linux 打包与部署检查 |
| `packaging/forward` | Forward Linux 依赖锁、打包、安装升级与恢复 |
| `docs/*.md` | 需求基线及其附录 |
| `docs/architecture` | 架构细节与设计决策（ADR） |
| `docs/interfaces` | 接口说明与交互时序，与 `contracts` 保持一致 |
| `docs/forward` | Forward 专项需求、配置归属维护和原仓历史验收 |
| `docs/images` | 架构图等静态资源 |
| `docs/标准规范` | 外部规范 / 标准原文，只读，不修改 |

## 4. 编码与提交约定

- 新增跨进程字段或消息时：先改 `contracts`，再改 `server/` 与 `web/`，并同步 `docs/interfaces`。
- 载荷携带版本信息（`schemaVersion` / `protocolVersion`）；兼容性变更走新增字段，破坏性变更升版本。
- **业务代码不得直接拼接 SQL。** SCADA 经 `server/persistence/repositories` 的 Repository 与事务边界；方言、DDL、分页、UPSERT、批量差异收敛在 `SqlDialect` / `DbAdapter` / `DbCapabilities`，并由仓储层返回领域对象，不向 Web 或规则引擎泄漏 `QSqlQuery`、数据库句柄或厂商游标。Forward 管理 SQL/连接/事务经 `server/forward/infrastructure/repositories`，ManagementService 和自动维护层只持领域返回值；专用 SQLite 队列保留 infrastructure 的自身持久化边界，不改接 SCADA 业务库，不扩散 SQL 到 Web、协议回调或其他业务模块。
- 数据库连接由拥有它的线程创建、使用和释放；不跨线程借出连接，不持有连接跨越异步回调。
- 公开接口使用领域值对象；不跨进程发送 QObject 指针、C++ 内存布局或原生指针。依赖经组合根注入，不引入可任意访问协议、SQL、页面的全局万能 Manager。
- 协议回调内不做同步写库、大报告或 Web 请求；网络请求、文件解压 / 导入、密码哈希、SQL 查询分离到受限任务池并设超时。
- 队列与缓冲必须声明容量、溢出策略和运行指标；SOE、告警状态变化、控制回执、审计流不得按“只保留最后一条”合并。慢客户端允许丢弃可合并的显示更新但须发 `ResyncRequired`。
- 后端重启后缓存旧值或持久化快照不得直接视为当前有效数据，需暴露陈旧 / 待同步状态、源时间与质量。
- 权限改动递增 `authzVersion`；敏感动作使用时重新核验最新授权状态。
- 日志不得输出凭据、口令、密钥与堆栈内部路径；机密经 `SecretRef` / 加密载荷管理，与普通工程配置分开存储。
- 提交信息使用简明中文或英文祈使句，一次提交只做一类事；不提交构建产物、IDE 配置与本地数据。

## 5. 同步更新要求（漏一项即视为未完成）

- 新增 SCADA 业务持久化实体 → Repository、三库迁移、工程包参与器（清单 / 导出 / 导入 / 校验 / 引用重写）、往返测试。Forward 专用 SQLite 队列/配置 schema 变更 → 自身逐版迁移、备份恢复、故障与格式往返测试；不借合仓将 SCADA 实体排除在完整工程包之外。
- 新增用户动作 → 权限字典、API 授权、越权测试。
- 新增工作区或模块 → 能力清单注册、工作区选择逻辑、部署能力装配。
- 架构调整 → 职责边界、接口版本、配置归属、对应测试与文档。

## 6. 规划外事项（不要顺手实现）

- 复杂视频编解码、三维数字孪生、任意脚本执行、专用门禁 / 锁控接口、大规模自动调度、任意第三方插件热加载。
- Kubernetes、全自动扩缩容、通用插件平台（大型集控先做显式节点分配）。
- 双机热备 / 主备切换 / 灾备：需单独冻结 RTO/RPO、仲裁与持久化范围，不能靠“多一个实例”宣称高可用。
- 未经实测的容量、吞吐与实时性结论；“百万点”指配置管理的逻辑点数，不构成容量证明。
- 以“参数待定”为由省略用户、画面资源、多库语义、权限或导入导出的需求。
- 在只有“连接通过”或“扩展名存在”的情况下声称已支持某数据库或某协议文件格式。

## 7. 测试关注点

对齐需求文档附录 D：

- **功能与整合**：零 / 单 / 多工作区进入行为、越权与订阅撤权、同一来源单次采集多方消费、草稿 / 发布 / 回滚与并发冲突、质量变化与同毫秒多事件、控制幂等与结果未知、诊断动作白名单。
- **数据库与工程包**：三库（MySQL / KingbaseES / DM）全部九种源-目标组合迁移、完整工程包含用户与画面资源、完整备份一致性高水位与计数摘要、损坏 / 未知版本包拒绝、压缩炸弹与路径穿越。
- **故障**：SCADA 停止后原始采集与转发继续、Forward 断线续传或显式重同步、数据库不可写、审计不可留存、发布部分失败、磁盘不足、主备切换防双主。
- **容量与长稳**：按 N / U / Upeak / E / H / C / S / F / R 记录并冻结参数，长稳建议不低于 72 小时；报告须列出硬件、版本与数据分布。

主要逻辑用模拟设备与回放数据验证；真实设备与真实数据库测试只在授权环境内进行。缺少环境时标为“待验证”，不得用 mock 或另一兼容数据库的测试代替真实适配结论。

## 8. 构建与运行

根 CMake 统一生成两服务；配置预设为 `linux` / `windows`，Linux 构建与测试为 `linux`（`.build/linux`，默认 Debug，发布显式 Release），Windows 构建与测试为 `windows-debug` / `windows-release`（`.build/windows`）。`QT_ROOT` 指向本机 Qt 套件；构建要求 Qt 6.10、ZLIB、Qt HttpServer、OpenSSL 3.x Crypto 与外部 Framework。旧两产品预设和 `POWERCOMM_PRODUCT_PROFILE` 入口移除，不保留 alias。部署选择 `Forward` / `Scada` 组件；仅 Forward 运行保留独立依赖闭包，不要求 SCADA 业务数据库。Linux 新安装及显式启停见 [`packaging/README.md`](packaging/README.md)，Windows 与 systemd 实际部署仍待验证。以下旧工具链记录保留历史语境。

SCADA 的实例快照捕获新增 OpenSSL 3.x Crypto 开发依赖及匹配运行库；统一构建包含该工具，但 Forward 目标不链接它，仅 Forward 安装不交付它。Linux本轮已验证，Windows和最终安装包依赖部署仍待验证，见[捕获工具](docs/interfaces/实例快照捕获工具.md)。

历史已实测组合：Windows / MSVC 19.44 / Qt 6.10.0 `msvc2022_64` / CMake 4.2.1。下列为当前统一预设命令，Windows 本轮实际构建与部署仍待验证。

```bash
cmake --preset windows                    # 配置
cmake --build --preset windows-debug       # 构建
ctest --preset windows-debug               # 测试
```

运行服务端前需要 Qt 的运行时库：把 `<Qt>/bin` 加入 `PATH`，或后续用 `windeployqt` 部署。

```bash
powercommscada-server -c config/server.example.json   # 默认读 <可执行文件目录>/server.json
```

启动失败会以可读原因退出：配置错误退出码 2，监听失败退出码 3。停止用 Ctrl+C / SIGTERM，走优雅停止路径。当前仅监听回环地址；已实现 health、身份登录/会话/改密、授权工程目录、工程范围用户目录及授权发布任务状态查询接口。启用 Forward 入口和身份服务时还注册单点最新值查询与 WebSocket 订阅，具体边界见 `contracts/README.md`。

## 9. 当前状态

2026-10-23 统一Web首轮：生产入口收敛到web/app共同React外壳、web/hosts静态宿主及根依赖锁，一次完整构建两宿主资源；旧登录/工作区外壳与Forward独立npm入口移除。Forward内存令牌/单工作区，SCADA原会话/工作区/双CAS及中心发布语义保持。辅控固定页继续复用已发布设备/点服务，账号导航委托共同外壳；演示独立预览不入包。实测和明确待验范围见[本轮记录](docs/architecture/统一Web首轮实施与验证-2026-10-23.md)，不关闭规则/设备模型后续或整体第四阶段。

2026-10-16 DWG 增量：工程输入原件格式新增 dwg，授权无持久副作用转换接口接独立 ODA 进程与既有 DXF Worker/底图/真实设备定位/发布。仅 Linux 装配 bubblewrap 隔离宿主，默认关闭，部署配置显式指定工具路径；不捆绑第三方二进制，不改 Forward/Framework 或控制链路。2000/2007/2018 自建二维样例实际转换、原件包往返及 MySQL 已验证，任意 DWG 实体、现场和其他平台仍待验证。详见 [DWG 契约](contracts/project/engineering/v1/DWG转换.md) 与 [工程配置记录](docs/architecture/工程配置落地验证记录.md)。

2026-10-16 DXF 衔接增量：正式工程预览可直接读取工程原件到有界 Worker，筛选图层/范围、确认单位、生成嵌入式底图并从同工程设备目录定位。scene v1 可选 cadBackground/equipmentId 随场景持久化，克隆与完整备份保留并重写目录引用；画面事务核对关联与提交前当前授权，目录变更不得留下悬空定位引用。原图替换保留 fileId、图元/设备/点身份与人工位置，运行页共用已发布底图和实际点流。仅 ASCII DXF 已适配实体；工程原件单份2MiB/合计8MiB，不承诺任意DXF/DWG、自动设备身份识别、自动定位或完整工程包恢复。当前证据见[落地验证](docs/architecture/工程配置落地验证记录.md)。

2026-10-15 工程配置增量：正式 SCADA Web 接入保留工程初始化、多通道/多文件输入、缺项检查、三方差异与原子组态生成。schema 33 两表同步 Repository、三库迁移输入、草稿继承、完整工程/完整备份参与器及克隆重写，生产完整备份注册35项。真实范围为 MySQL8、IEC104 单点/双点/模拟量、UTF-8 CSV/TSV/XLSX；CAD仅原图附件，启用沿既有授权发布。两台独立模拟装置、两通道首次/二次发布与实时显示已实测，原工程与逻辑点身份保持；国产库/现场/容量、自动CAD、其他自动协议、完整工程包恢复与统一Forward Web不因此关闭。详见[落地验证](docs/architecture/工程配置落地验证记录.md)与[接口](docs/interfaces/工程初始化与自动组态接口.md)。

2026-10-13 SQL隔离增量：v32新增recovery_generations/recovery_chunks与Job Isolating/Isolated，完整原typed载荷以目标受保护key分块AES256GCM保存，SQL读回完整重验后封存；不写live工程/身份/历史/控制/实时表，不改activeRevision或推进消费者。Job/代次/审计开始、封存、取消与启动中断使用同一事务；原准备取消和旧JobRepo拒隔离跃迁。新增第33项FullBackup归档包含全部实际块，旧source30/31保留31/32项，实际MySQL目标32。输出isolatedDataPersisted仅Sealed=true，pendingRegistrationComplete/liveDataInstalled/activationEligible恒false；目标key提供者默认不可用、无HTTP/AppConfig装配。固定计划blockers与历史内容/唯一键、IAM/机密、live存储代次/屏障及独立激活前置仍保留，不能把Isolated说成PendingActivation或完整恢复已完成。接口见[SQL隔离恢复载荷](docs/interfaces/实例恢复隔离与完成状态.md)，实测结果见[收口](docs/architecture/实施收口顺序与联合验收.md)。

2026-10-13 恢复计划增量：认证 Staged 密文建立有界源目录，目标通过原生 MySQL 同一 RR 快照盘点；类型化稳定键、规范登录名、主体类型和全局修订归属冲突阻断覆盖。SecretRef 只记录未知/兼容/缺失/重置/重封装等依赖证据，不读取秘密，默认全部未核验。内部计划和复核绑定当前同条实例 grant、任务 owner/版本、源证据、部署与目标配置/IAM/授权、机密/信任版本及120秒时效；持续追加 inventory 另行报告，不授执行资格。输出始终 executionEligible=false / activationEligible=false，无新持久实体/迁移、HTTP、业务恢复提交、存储 generation/写入屏障或激活。Required 引用闭包不代替历史逐行去重/内容 join 和 checkpoint↔anchor header 完整关联证明。真实验证与边界见[实施收口](docs/architecture/实施收口顺序与联合验收.md)和[门禁](docs/interfaces/恢复计划与安全门禁.md)。

2026-10-13 工程包准备增量：v31新增持久任务与仅FullBackup的历史任务参与器，当前32项参与器、41表库存及38表载荷；旧v30/31项捕获继续按原范围验证。实例授权要求单条显式部署grant同时具备完整备份/IAM/Secret权限，当前人类会话逐次复核；配置默认停用，尚未接入AppConfig或HTTP。私有密文上传/认证/typed预检已由内部准备服务关联持久CAS任务，状态与共享audit同事务，Staged报告始终`commitEligible=false`。来源pepper实际引用必须在清单声明；目标身份冲突、秘密解析/重封装、业务SQL提交、应用写入屏障和独立激活仍待实施。UNIX受保护文件路径已实现，Windows ACL适配保持关闭。当前验证和限制登记在[实施收口](docs/architecture/实施收口顺序与联合验收.md)，接口见[持久任务](docs/interfaces/持久工程包任务基础.md)和[实例授权](docs/interfaces/实例工程包操作授权.md)。

2026-10-13 工程包阶段增量：生产注册31参与器、format2全实例清单和原事件输入流水位已落地；独立MySQL连接可在同一只读RR快照捕获40表的37表领域载荷，包含全球账号/共享角色/无成员身份/NULL工程审计及全部当前保留业务记录，会话与迁移日志不恢复。OpenSSL AES-256-GCM捕获/认证工具已实测，实库并发与故障专项、联合Chrome及模拟控制非空捕获通过。当前只关闭共同数据库快照与密文捕获，不关闭P7完整导入/备份恢复、应用写入屏障、实例任务授权、秘密重封装、已有工程切换与独立激活；外部Forward未交接队列及未提交输入不在文件中。范围与记录见[实施收口](docs/architecture/实施收口顺序与联合验收.md)及[快照工具](docs/interfaces/实例快照捕获工具.md)。

2026-10-13 实施收口增量：正式 CAD Worker 的 Vite/CMake/Qt Resource/精确路由装配已补齐；Forward 精确识别纯输出待首值诊断，原始输入/队列/其他错误仍使恢复捕获失效。两 profile 构建、Web 575/575、普通 CTest、15 组临时真实 MySQL 专项及正式 Chrome 的 CAD/设备/转发/画面/告警/发布失败恢复/actual_unknown/重启/撤权联合闭环通过；模拟控制、诊断和 MMS API 尾段分别验证。普通 CTest 的环境跳过不计实库通过，初轮旧浏览器选择器失败与针对性复验分别保留。具体证据、限制与用户确认的全实例完整备份范围见[实施收口顺序与联合验收](docs/architecture/实施收口顺序与联合验收.md)。完整工程包、完整恢复/targetCommitted、统一 Web、规则与设备模型剩余能力及现场/容量/正式发布门槛未因此关闭。

2026-10-11 单仓模块化迁移：Forward 服务、管理契约、React/Vite Web、专项测试、打包和文档已迁入本仓，源码来源 `01fb0ae142f85e3eac4d5ee7e2173e758a7418f4`，旧仓不再维护。当前结构见 [ADR-0003](docs/architecture/ADR-0003-单仓模块化与Forward迁移.md)。下文 9 月/10 月历史记录中的“同级 Forward”“两仓”和当时缺口保留当次语境；Forward 后续既有能力与验收见 [docs/forward](docs/forward/README.md)，迁移后的实测结果单独记录，不以路径迁移宣称新的现场或生产验收。

2026-09-26 二次发布续增量：SCADA 根据非空生效基线要求节点 `configReplace` 能力；只将明确恢复到同一旧版本的 `failed / ACTIVATION_FAILED` 回执落为失败，其余激活不确定情况仍为 `actual_unknown`。终态失败撤销发布会话，要求旧版本重新快照。真实浏览器/MySQL 联调覆盖从一个点扩充为两个点、快照保存失败恢复、另建任务成功换版及两服务重启；见 `docs/architecture/M1单节点二次发布验证记录.md`。该结果扩展以下首次验证范围，不等于多节点补偿、人工历史版本回滚或持久补发完成。

2026-09-26 首次闭环：已在临时真实 MySQL 8、Chrome 和独立 SCADA/Forward 进程中，从页面登录、草稿/IEC104 通道/单点录入、生成工件和首次授权激活走到实时订阅及历史显示，并验证设备重连、两服务进程重启和退出会话影响存量订阅。复现脚本为 `tests/tools/run_minimal_loop.py`，记录见 `docs/architecture/M1单节点首次闭环验证记录.md`。本增量还在同级 Forward 修复了设备恢复早于 TLS 重连时丢失可信观测的问题。仅覆盖单节点首次应用，不能据此关闭完整 M1、D3/D4 或宣称运行中替换、持久补发与完整业务能力。下面历史增量中“实库/真实链路待验证”的描述按该记录中明确覆盖的范围更新，其他范围仍待验证。

仓库已有可运行后台骨架：CMake 工程、传输契约层与 Qt 实现层、组合根、启动配置、健康检查，以及 14 个模块的可链接工厂与依赖/生命周期注册。已有 MySQL Project/Identity/Authorization/Session 等仓储切片、身份 HTTP API、内置 Web 登录及工程工作区目录、草稿创建与按 ID 核验、IEC 104 采集通道和单来源逻辑点草稿录入入口；运行监控已有单点监视页面，调试维护仍为占位外壳。Forward TLS 监听已可在主进程显式启用并按证书指纹登记准入；单节点发布状态机可校验再授权和版本条件，并要求注入运行模型校验器。可选 Framework/app 适配器执行规范字节、静态校验和无外部资源预检，未链接时拒绝校验。工程修订可保存按草稿行版本绑定的派生运行模型工件，通道已有 IEC 104 Client 类型化参数草稿切片，逻辑点已有 IEC 104 输入绑定草稿切片；内部生成器可从一致性快照投影单节点 IEC 104 输入模型，也可从多节点草稿按节点生成结果，并检查全工程来源冲突。MySQL 节点工件仓储可按修订/节点保存结果并在草稿变化后判定过期。MySQL 发布任务仓储已支持待授权、准备、激活、完成与实际未知等状态；内部协调器按当前会话、节点会话及一致性草稿/工件逐次复核，发送两阶段配置并异步持久化回执，并已接入组合根的有界生产派发入口。发布工作线程启动时恢复中断任务并读取登记工程的已生效修订，失败则拒绝服务启动；授权 `project.publish` 的用户可按工程查询任务持久状态，也可通过带 Origin/CSRF 的入口为已启用工程创建仅待授权任务；待启用导入工程仍走独立激活流程。已启用工程的待授权任务可经 Origin/CSRF 与当前发布权限核验派发给在线 Forward 节点，每次发送前重新授权并检查来源；其他协议来源、映射/转发规则、完整模型生成及外部资源处理仍缺失，只有当前草稿、节点与生效基线均匹配且模型通过校验时才可派发。身份、工程和 Forward 仍未形成完整业务闭环，模块工厂保持 `ModuleMaturity::Skeleton`，**不得描述为相应业务能力已具备**。测试数量及实测平台以当次 CTest 和实施记录为准。

`PowerCommFramework` 的已验证构建/模拟回归范围见 `docs/architecture/P0-W0b验证记录.md`；真实设备互操作和 Forward 服务能力验收仍待完成。同级 Forward 仓库已有本地工程预检、运行时启动/停止、单工程首次准备/激活、本地已应用快照恢复和已应用后断线重连；已将 IEC 104 Client 输入点的快照与连续增量经认证 TLS 上送 SCADA，但无完整管理 API、持久续传或运行中替换。SCADA 主进程已有默认关闭的双向 TLS 入站监听，启动时可将 MySQL 已生效工程修订按部署登记范围写入 Welcome；内部协调器可在单节点持久确认后更新可信修订并撤销旧会话，生产派发入口已装配该路径，仍无业务登记仓储或真实设备纳管。已登记契约见 `contracts/README.md`；单流点值快照与增量现已在已认证 TLS 会话内按已生效点表进入进程内分区，断线保留陈旧读视图并要求新快照，成功接收只回送 `received` DataAck。点值完整视图现异步写入 MySQL 检查点，按已生效修订及可信绑定在重启时恢复为陈旧值；事件跨批序号仍仅有纯检查点判定。持久 DataAck、可执行续传及现场设备与真实数据库联调待完成，D3 尚未冻结。

当前会话逐次授权的单点最新值 HTTP 查询与 WebSocket 订阅已接入；`/ops` 可输入工程/节点/逻辑点 ID 监视单点，并显示当前/陈旧/待同步状态。点值检查点的 MySQL 仓储、启停装配、只恢复陈旧值的入口、三库迁移输入和完整备份记录参与器已实现；真实数据库与国产库迁移仍待授权环境验证。历史模块已有逐点策略判定器、提交后推进基线的批处理器、无损样本编解码、MySQL 批量追加/范围查询仓储、三库 v15/v16 迁移输入、工程包 v3 策略记录与完整备份参与器。生产组合根按当前已发布修订加载可信节点策略，并将已验证增量交由有界非合并队列异步写入 MySQL；队列满撤销会话。单点游标分页及至多四点的有界历史查询和小窗保断点缩减已逐次授权接入，`/ops` 可查看单点和多点散点视图及原始表格。尚无实库回归、大窗口聚合/完整趋势、保留清理或持久 DataAck，不能宣称已完成端到端历史能力。

按模块关闭前置门槛：`D1` 复用/独立 Forward 服务 ADR（优先在既有转发仓库链接 app）、`D2` 技术与发布许可、`D3` 数据/事件恢复契约、`D4` 持久化语义；W7a 包参与器从首个实体同步建设。无关骨架验证无需等待全部门槛关闭。详见需求 §21 与实施计划第 5 节；大容量和高可用分别验收。

2026-09-26 事件增量：认证 TLS EventBatch → MySQL 原始输入/去重/连续水位 → locallyPersisted → Forward SQLite 确认清理已接入；200 点 600 条 SOE 和生产 Application 浏览器闭环已实测。仍不代表告警/历史/通知消费者 targetCommitted，详见 [事件交接验证](docs/architecture/Forward事件持久交接验证.md)。现有未提交的首次/二次发布实现与记录保留。

2026-09-27 架构修复增量：Forward 配置归属跨重启持久化，旧数据须显式迁移；SCADA 增加经当前授权的单节点 actual_unknown 只读状态核查，不自动重发激活。事件历史采用显式 inputSource、幂等样本及独立消费水位，重启按原修订策略恢复；告警/通知与 targetCommitted 仍未完成。新增兼容矩阵和版本化共享输入包，项目 HTTP 与事件验证/装配已拆分。验证和升级边界见 [双项目架构修复记录](docs/architecture/双项目架构修复记录.md)，不覆盖既有未提交的首次/二次发布增量。
