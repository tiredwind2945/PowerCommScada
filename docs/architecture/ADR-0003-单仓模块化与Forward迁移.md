# ADR-0003：单仓模块化与 Forward 迁移

状态：**采纳并实施**。日期：2026-10-11。依据：用户明确要求将 Forward 核心迁入本仓，后续不再维护旧 Forward 仓库，按所需功能构建。

本 ADR 替代 [ADR-0001](ADR-0001-Forward服务归属.md) 的独立 Forward 仓库归属决定，以及 [ADR-0002](ADR-0002-跨仓兼容与Web复用.md) 的两产品分仓与跨仓共享包路径。两份 ADR 的历史实现记录、独立进程、配置权威、授权和版本兼容要求继续有效。

> 2026-10-23：本文“两种产品构建”由 [ADR-0005](ADR-0005-统一产品构建与场景部署.md) 的统一构建与场景部署替代。下文 profile、预设和迁移验收保留原决策/执行语境，不再是当前构建入口；单仓归属、两进程、配置权威、独立 Forward 运行依赖及授权约束继续有效。

## 决定

`PowerCommSCADA` 是 SCADA 与 Forward 的唯一产品源码维护仓库。将旧 `powercommforwarder` 的服务、管理契约、Web、测试、打包工具及文档整体迁入，不重写其协议或运行内核，不在两仓同步开发。旧仓只保留迁移来源与历史提交，不作为后续构建依赖或新功能落点。本次不删除旧仓或改变其远程状态。

`PowerCommFramework` 仍是外部版本化依赖。`core` 提供协议/解析，`app` 提供工程运行编排，`foundation` 按已验证能力复用；不将其源码迁入本仓，也不为产品统一命名重写协议栈。

仓库统一，运行时保留两种独立服务：

- `powercomm-forwarderd`：采集、映射、原始转发、独立模式配置与管理、SQLite 持久队列、SCADA 纳管适配。
- `powercommscada-server`：身份/权限、工程权威/发布、实时监控、告警、事件、历史、规则、画面与受控操作；功能成熟度按各模块实际验收判定。

SCADA 停止、升级或重启不得停止已经独立运行的 Forward 原始采集/转发。SCADA 不创建第二次现场连接；双方依旧经版本化内部契约通信，不共享进程内协议对象或数据库连接。

## 产品构建与裁剪

根 CMake 通过 `POWERCOMM_PRODUCT_PROFILE` 选择完整依赖闭包，未知值拒绝配置。

| Profile | 构建服务 | 适用部署 |
| --- | --- | --- |
| `SCADA`（默认） | SCADA Server + Forward | 单机完整组合或同时生产中心与节点产物 |
| `FORWARD` | Forward | 只需要采集、映射、转发与本地管理的现场 |

用户最终确认只保留转发版与完整 SCADA 两种产品。Linux 预设为 `linux-scada`、`linux-forward`；Windows 对应为 `windows-scada`、`windows-forward`。通过 `QT_ROOT` 指定 Qt 套件，两种组合均要求 Qt 6.10 与 ZLIB；完整 SCADA 默认启用 Framework/app 运行模型校验器。

完整 `SCADA` 构建包含两个独立进程，通过 `Forward` / `Scada` 安装组件选择节点或中心安装树，支持分机部署；构建产品形态与部署位置分别决定，不另维护仅中心后端产品预设。初迁期间曾验证的第三预设已移除，其原执行证据只保留在迁移验证记录，不作为现行构建入口。

`FORWARD` 不配置、不编译、不链接 SCADA 的 `server/app`、身份、工程、告警、历史、画面等业务目标，不要求 MySQL/KingbaseES/DM 作为独立转发运行前提。它仍保留自身配置归属、SQLite、审计、有限队列、鉴权与管理 API；产品裁剪不能通过关闭必要约束获得。

本次产品级裁剪采用明确组合预设，未增加任意业务模块排列组合的支持承诺。未构建的服务不会安装其可执行文件或静态资源；服务内后续裁剪仍需能力注册、API/工作区装配、权限和对应测试，不能仅隐藏菜单。

## 目录与编译职责

| 路径 | 职责 |
| --- | --- |
| `server/forward/app` | Forward 模式、CLI、组合根、数据目录锁、生命周期 |
| `server/forward/api` | 本地管理 HTTP/TLS/WebSocket、认证与请求边界、静态文件 |
| `server/forward/application` | 工程校验/应用/恢复、导入、指标、日志、维护用例 |
| `server/forward/infrastructure` | 配置权威、专用 SQLite 队列、迁移、持久化策略 |
| `server/forward/infrastructure/repositories` | SQLite 管理仓储、领域返回值和事务边界 |
| `server/forward/runtime` | Framework/app 装配、转发恢复、线程与 Watchdog |
| `server/forward/integration/scada` | Forward 侧纳管编解码、TLS、配置/点值/事件交接 |
| `server/integration/forward` | SCADA 侧节点身份、运行模型校验和契约适配 |
| `contracts/forward/management/v1` | 原 Forward 本地管理 OpenAPI 与事件 schema |
| `contracts/forward/v1` | SCADA/Forward 内部线格式与恢复契约 |
| `web/forward` | 原 Forward React/Vite 管理端与显式演示模式 |
| `web/shared` | 本仓两个管理应用复用的版本化输入与组件包 |
| `tests/forward`、`packaging/forward` | Forward 专项测试和交付工具 |
| `docs/forward` | Forward 专项需求、配置归属维护和历史验收 |

Forward 原单一编译目标拆为 `powercommforwarder_storage`、`powercommforwarder_configuration_repository`、`powercommforwarder_configuration`、`powercommforwarder_runtime`、`powercommforwarder_scada_protocol`、`powercommforwarder_scada`、`powercommforwarder_application`、`powercommforwarder_transport`。保留 `powercommforwarder_core` 接口聚合目标兼容已有使用者；组合根只装配这些明确依赖，不链接 SCADA 业务模块。协议快照编解码位于 storage 和纳管传输共同依赖的下层，避免配置归属检查产生循环依赖。

此次源码迁移未重新设计 Web。Forward 的 API 客户端、页面、样式和资源原样迁移，四个共享包改为 `file:../shared/*`。独立管理模式的凭据入口、显式演示与连接失败行为保留；SCADA 的统一登录与零/单/多工作区规则继续由其外壳和后端负责。用户随后明确统一 Web 目标：现有两个入口是过渡实现，后续按 [ADR-0004](ADR-0004-统一Web与产品能力裁剪.md) 收敛为同一应用，完整 SCADA 装配公共采集转发与 SCADA 业务模块，独立转发版裁剪 SCADA 部分；该整合尚未实现。

## 不变的运行与数据约束

独立模式配置由本地 Forward 管理；纳管后正式配置只由 SCADA 发布。`authority.json`、归属代次、节点绑定及数据目录锁跨重启有效，断线不会自动退出纳管或重新开放本地写入口。合仓、切换构建 profile 和更换程序路径均不构成归属迁移授权，已有部署沿 [配置归属维护](../forward/configuration-authority.md) 的显式停服流程处理。

浏览器经所属服务的 transport/API 与应用层执行操作，不直连设备或数据库。设备控制继续默认关闭；未来控制经 `transport → control → integration/forward` 收敛，Forward 机器身份不能代替上级控制主体或 SCADA 用户授权，失联不能使用缓存授权直通。

草稿、已发布版本与节点实际生效版本分别记录。SOE、普通转发队列、点值、质量、源时标与接收时间的语义保留；`received`、`locallyPersisted`、`targetCommitted` 继续区分，不能因合仓升级持久确认结论。CLI 名称、管理 API、运行模型 schema、SQLite schema 和内部线格式在此次路径迁移中不主动破坏兼容；后续变更仍按 contracts 先行和版本化迁移要求实施。

SCADA 业务持久化继续经过 Repository/UnitOfWork 和三库适配边界；Forward 保留其专用 SQLite 持久化模块，不把运行队列改接 SCADA 业务库或向 Web 泄漏数据库句柄。此次必要模块化将管理 SQL、连接和事务抽至 `server/forward/infrastructure/repositories`，ManagementService 与自动维护用例依赖领域值和仓储操作，不持有数据库句柄；不以路径迁移为由保留应用层 SQL 耦合。新增 SCADA 业务实体仍需三库迁移和工程包参与器；Forward 队列 schema 的升级需自身迁移、恢复及故障测试。

## 迁移来源、兼容与验证

迁移来源为旧 Forward 提交 `01fb0ae142f85e3eac4d5ee7e2173e758a7418f4`；本轮本机开发验证使用 Framework HEAD `bb2a37ada500439c87c26f0f1df5dd12d4d8f4e1`，不是新的发布冻结。只迁 tracked 产品源文件与说明，不迁 `.build`、`node_modules`、`dist`、本地数据库、密钥和浏览器截图；迁入后执行目标拆分与仓储抽离等必要模块化，不能声称所有 C++ 字节不变。来源提交是迁移追溯，不再要求后续检出旧 Forward 仓库。

兼容权威仍为 `contracts/compatibility/matrix.json`。内部契约、共享包及 Framework 的精确锁/摘要继续在依赖检查和打包中核验；原 Forward/SCADA 配对改为本仓产品修订与外部 Framework 修订，不因单仓放宽干净源码或正式发布检查。迁入的 release lock 保留原 Framework `954a6ed50f6c85c591efa8ffce0fb07985d24f72`，`releaseBaseline=development-migration`；本轮本机 HEAD 验证不推进该精确发布锁。合仓期间的新工作区不能冒充旧锁定提交，迁移后的正式包仍须完整、干净、审核过的源码重建。

迁移验收应分别验证 `FORWARD` / `SCADA` 两种 profile 的配置/编译依赖，Forward 现有运行时/队列/API/协议测试，SCADA 单元/契约测试，共用内部线格式与 Web 构建/测试，以及交付脚本与构建路径。完整构建的两个安装组件分别检查，独立转发 profile 的目标图须证明没有 SCADA 业务依赖；运行时的独立与纳管模式都沿既有测试验证。

[历史 Forward 验收](../forward/README.md) 的日期、提交、测试计数、包摘要与环境边界保留原语境，不改写为本轮证据。迁移后的实测结果见 [Forward 单仓迁移验证记录](../verification/Forward单仓迁移验证记录.md)；Windows 运行、真实工业设备、三种真实目标数据库、systemd/容器部署、物理断电、长稳与新正式发布均只按本轮实际覆盖范围声明。D2/D3/D4、容量与 HA 门槛不会因仓库迁移自动关闭。
