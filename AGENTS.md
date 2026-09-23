# AGENTS.md

本文件面向在本仓库中工作的 AI 编码代理与协作者，说明项目边界、目录约定和协作规则。

需求背景与目标架构以 [`docs/PowerCommSCADA_需求设计_完整合订版_v1.0.md`](docs/PowerCommSCADA_需求设计_完整合订版_v1.0.md)（内容版本 v1.1，保留原文件名，含附录 A～D）为准；根目录 [`README.md`](README.md) 是概览，二者不一致时以需求文档为准。当前图见 [`docs/architecture/架构视图.md`](docs/architecture/架构视图.md)，历史 PNG 不作开发依据。本文件只补充“怎么改”的约定，不重复“是什么”。

实施顺序、已核对的外部仓库能力、已实测的工具链与待决策事项，见 [`docs/architecture/实施评审与计划.md`](docs/architecture/实施评审与计划.md)。**Forward 后端尚未交付，需复用 Framework/app 补齐服务化**，动手前先读该计划。

## 1. 项目一句话

`PowerCommSCADA` 是电力集控 / 辅控共用的 SCADA 产品仓库：**C++17 / Qt6 服务端** + **统一 Web 三工作区**（运行监控 / 工程配置 / 调试维护）+ 统一登录与权限 + 多数据库适配 + 完整工程包导入导出与完整备份。

辅控与集控共用同一套模块、页面、数据模型和工程格式，按容量改变部署，**不维护第二套业务内核**。协议与采集编排优先复用外部 `PowerCommFramework/core` 和 `app`；Forward 是需补齐的独立服务，SCADA 经契约纳管。

## 2. 硬性边界（不要突破）

- **不复制外部仓库源码。** 可复用能力来自同级仓库 `PowerCommFramework`：`core`（协议通信库，需求文档称 `PowerCore`）、`foundation`（基础库）、`app`（采集 / 转发运行编排层，已补入 v1.1）。文档所称 `PowerForward` 对应的 `powercommforwarder` 目前只有入口骨架与前端演示原型，**不具备可用采集/转发后端能力**，不得当作已交付能力引用。接入一律通过版本化契约与适配器，唯一落点是 `server/integration/`；禁止粘贴源码后分叉维护，禁止为配合新命名重写协议栈。
- **不重复采集。** 同一采集来源由唯一 Forward 节点负责；SCADA 不因需要显示而再连一次设备。
- **浏览器不直连设备、不绕过服务端执行控制、不直接访问数据库。** 所有路径必须经过 `server/transport` 与业务模块；Web 不持有数据库账号，菜单隐藏不构成授权。
- **控制链路单向收敛：** `transport → control → integration/forward`。命令携带 `commandId`、`projectId`、目标绑定、类型化参数、`configRevision`、`sourceGeneration`、`deadline` 与授权上下文；客户端提交的 `approved=true` 之类字段**不构成授权**。上级平台经转发通道发来的遥控同样必须进入该路径。
- **首版控制默认关闭**，只在模拟设备或经授权的隔离测试环境验证；SCADA 失联时禁止控制自动降级为直通。
- **工作区选择页只由工作区数量决定**（0 / 1 / 多），不由角色数或操作权限数决定；不能用历史选择、深链接或请求头绕过。
- **授权按“同一条角色绑定”同时满足动作与数据范围**计算，禁止动作并集 + 范围并集的错误合并；服务端对每个 API、任务、下载与 WebSocket 订阅逐次校验，撤权要影响存量连接。
- **配置唯一权威：** 纳管后正式工程配置权威在 SCADA，Forward 只保存运行子集；不出现第二处可独立改写正式配置的入口。
- **草稿不等于生效：** 保存草稿不改变运行配置；“数据库保存成功”不等于“Forward 应用成功”，必须分别呈现草稿版本、已发布版本、节点实际生效版本。
- **导入即不可信，且只生成待确认工程：** 导入提交不改 activeRevision、不自动连现场/转发/执行规则；激活另行授权并复用发布流程。激活前失败保持原运行工程；激活后部分失败按逐节点版本与补偿策略处理。
- **恢复输入不等于实时触发：** 补发告警按原规则和检查点隔离重建，保留确认记录；资料不足报告缺口，快照不补造离线事件。补发不重放历史通知或触发设备动作。
- **上级系统身份与节点身份分离：** 合法 Forward 机器身份不能代替上级控制主体授权。审批绑定具体命令内容和版本，发送前重新授权，失联不使用缓存授权继续发送。
- 业务点位使用稳定逻辑点 ID（`projectId + pointId`），协议地址、设备 IP、点名变化不改变身份；保留双点、累计量、枚举等源语义，不强制转 `bool` / `double`。
- 时间与质量不可丢失：时标与接收时间分开保存，缺失或不可信时标显式标记，不用接收时间覆盖源时间。

## 3. 目录职责

| 路径 | 职责 |
| --- | --- |
| `server/app` | `QCoreApplication`、组合根、模块装配、生命周期、受控停止 |
| `server/identity` | 认证、角色、数据范围、会话、工作区注册与选择 |
| `server/project` | 工程、草稿 / 版本 / 发布、导入导出与完整备份任务 |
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
| `web/shell` | 登录、工作区选择页、公共布局、任务中心 |
| `web/workspaces/ops` | 运行监控工作区 |
| `web/workspaces/engineering` | 工程配置工作区 |
| `web/workspaces/diagnostics` | 调试维护工作区 |
| `web/features` | 通道 / 点表 / 转发 / 图元等共享业务组件 |
| `contracts` | Web 与 Forward 契约、schema、版本、错误码 |
| `config` | 脱敏示例配置（本仓库补充项，需求文档未单列） |
| `tests` | 单元、契约、集成、E2E、故障、性能测试 |
| `packaging` | Windows / Linux 打包与部署检查 |
| `docs/*.md` | 需求基线及其附录 |
| `docs/architecture` | 架构细节与设计决策（ADR） |
| `docs/interfaces` | 接口说明与交互时序，与 `contracts` 保持一致 |
| `docs/images` | 架构图等静态资源 |
| `docs/标准规范` | 外部规范 / 标准原文，只读，不修改 |

## 4. 编码与提交约定

- 新增跨进程字段或消息时：先改 `contracts`，再改 `server/` 与 `web/`，并同步 `docs/interfaces`。
- 载荷携带版本信息（`schemaVersion` / `protocolVersion`）；兼容性变更走新增字段，破坏性变更升版本。
- **业务代码不得直接拼接 SQL。** 只能经 `server/persistence/repositories` 的 Repository 与事务边界；方言、DDL、分页、UPSERT、批量差异收敛在 `SqlDialect` / `DbAdapter` / `DbCapabilities`，并由仓储层返回领域对象，不向 Web 或规则引擎泄漏 `QSqlQuery`、数据库句柄或厂商游标。
- 数据库连接由拥有它的线程创建、使用和释放；不跨线程借出连接，不持有连接跨越异步回调。
- 公开接口使用领域值对象；不跨进程发送 QObject 指针、C++ 内存布局或原生指针。依赖经组合根注入，不引入可任意访问协议、SQL、页面的全局万能 Manager。
- 协议回调内不做同步写库、大报告或 Web 请求；网络请求、文件解压 / 导入、密码哈希、SQL 查询分离到受限任务池并设超时。
- 队列与缓冲必须声明容量、溢出策略和运行指标；SOE、告警状态变化、控制回执、审计流不得按“只保留最后一条”合并。慢客户端允许丢弃可合并的显示更新但须发 `ResyncRequired`。
- 后端重启后缓存旧值或持久化快照不得直接视为当前有效数据，需暴露陈旧 / 待同步状态、源时间与质量。
- 权限改动递增 `authzVersion`；敏感动作使用时重新核验最新授权状态。
- 日志不得输出凭据、口令、密钥与堆栈内部路径；机密经 `SecretRef` / 加密载荷管理，与普通工程配置分开存储。
- 提交信息使用简明中文或英文祈使句，一次提交只做一类事；不提交构建产物、IDE 配置与本地数据。

## 5. 同步更新要求（漏一项即视为未完成）

- 新增持久化实体 → Repository、三库迁移、工程包参与器（清单 / 导出 / 导入 / 校验 / 引用重写）、往返测试。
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

已实测组合：Windows / MSVC 19.44 / Qt 6.10.0 `msvc2022_64` / CMake 4.2.1。

```bash
cmake --preset windows-msvc-qt6            # 配置
cmake --build --preset windows-msvc-qt6-debug    # 构建
ctest --preset windows-msvc-qt6-debug      # 测试
```

运行服务端前需要 Qt 的运行时库：把 `<Qt>/bin` 加入 `PATH`，或后续用 `windeployqt` 部署。

```bash
powercommscada-server -c config/server.example.json   # 默认读 <可执行文件目录>/server.json
```

启动失败会以可读原因退出：配置错误退出码 2，监听失败退出码 3。停止用 Ctrl+C / SIGTERM，走优雅停止路径。当前仅监听回环地址；已实现 health、身份登录/会话/改密与授权工程目录及工程范围用户查询和分页目录接口，具体边界见 `contracts/README.md`。

## 9. 当前状态

仓库已有可运行后台骨架：CMake 工程、传输契约层与 Qt 实现层、组合根、启动配置、健康检查，以及 14 个模块的可链接工厂与依赖/生命周期注册。已有 MySQL Project/Identity/Authorization/Session 等仓储切片、身份 HTTP API、内置 Web 登录及工程工作区只读目录；运行监控与调试维护仍为占位外壳。身份、工程和 Forward 仍未形成完整业务闭环，模块工厂保持 `ModuleMaturity::Skeleton`，**不得描述为相应业务能力已具备**。测试数量及实测平台以当次 CTest 和实施记录为准。

`PowerCommFramework` 的已验证构建/模拟回归范围见 `docs/architecture/P0-W0b验证记录.md`；真实设备互操作和 Forward 服务能力仍待验证。已登记契约见 `contracts/README.md`；Forward 握手、恢复和其余业务接口仍待形成并冻结。

按模块关闭前置门槛：`D1` 复用/独立 Forward 服务 ADR（优先在既有转发仓库链接 app）、`D2` 技术与发布许可、`D3` 数据/事件恢复契约、`D4` 持久化语义；W7a 包参与器从首个实体同步建设。无关骨架验证无需等待全部门槛关闭。详见需求 §21 与实施计划第 5 节；大容量和高可用分别验收。
