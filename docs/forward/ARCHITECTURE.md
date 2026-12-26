# PowerCommForwarder / PowerCommManager Web 架构说明

> 来源与适用范围：从旧 Forward 仓库提交 `01fb0ae142f85e3eac4d5ee7e2173e758a7418f4` 迁入，保留 2026-10-03 实现与验收语境。现行仓库/构建/模块边界由 [ADR-0003](../architecture/ADR-0003-单仓模块化与Forward迁移.md) 规定；旧 `src/`、`api/`、`web/`、`tests/`、`packaging/` 对应 [迁移路径表](README.md)。本次迁移不继承为新的正式发布或现场验收结论。

本文档是项目技术架构、模块边界、目录职责和当前实现状态的统一入口。
修改规则见 [AGENTS.md](../../AGENTS.md)，目标需求见
[需求设计文档](PowerCommForwarder需求设计文档.md)，需求差距见
[需求审核](prototype/requirements-audit.md)。当前实现基线更新于 2026-10-03。

## 1. 正式技术基线

- **PowerCommForwarder**：C++17、Qt 6.10 非 GUI 服务，使用 Core、Network、Sql、WebSockets，
  并由 Framework 能力使用 Xml、Concurrent；链接同级 PowerCommFramework 的 `core` 与 `app`。
- **PowerCommManager Web**：React/Vite 浏览器管理端，是唯一管理界面。旧 Qt/QML 实现已经移除，
  不重新引入 Qt Gui、Qml、Quick 或 QuickControls。SCADA 后续 Web 按 TypeScript + React/Vite
  逐步对齐；当前先复用 `@powercomm/communication-inputs/v1` 无框架字段校验包，保留各自身份与配置权威。
- **本地管理接口**：Forwarder 同源提供 Web 静态资源、REST `/api/v1` 和 WebSocket
  `/api/v1/events`；契约见 `api/openapi.json`、`api/events.schema.json`。
- **构建工具**：CMake 构建服务，Node.js/npm 构建和测试 Web。目标服务运行不依赖 Node.js 或 Nginx。

`powercommforwarder_core` 是本仓服务实现和测试共用的静态目标，不是另一个协议框架。
协议、编解码和通用工程运行时仍来自 PowerCommFramework 的公共 API。

## 2. 运行模式与配置权威

三种入口互斥，不能同时拥有同一个运行工程的配置写权限：

| 模式 | 入口 | 配置和状态权威 | 当前边界 |
| --- | --- | --- | --- |
| 本地 Web 管理 | `--management-port --data-dir --web-root` | Forwarder 的 `forwarder.db` 和实际 `ProjectRuntime` | REST、WebSocket、静态 Web、配置生命周期、通道命令和本地 SOE 队列 |
| SCADA 纳管 | `--managed-snapshot --managed-node-id --managed-authority-id`，可追加完整 `--scada-*` 参数 | SCADA 授权发布；Forwarder 保存实际运行子集 | 认证 TLS、Prepare/Activate 全工程替换/失败恢复、快照恢复、当前值及持久 SOE 交接 |
| 隔离工程验证 | `--project <schema6.json>`，可加 `--validate-only` | 显式提供的本地文件 | 有界加载、预检、启停和信号退出；不提供 Web 管理、配置历史或本地 SOE 持久队列 |

本地管理模式默认仅监听 `127.0.0.1`。非回环地址必须同时配置管理 TLS 证书与私钥；
`--management-hostname` 可登记部署使用的 Host。管理模式与 SCADA 参数组合会被拒绝。

配置归属还由 `authority.json` 跨重启约束，记录 schemaVersion、单调代次、模式、SCADA 归属 ID、节点 ID、快照路径和审计历史，归属与审计原子提交。启动与离线维护都持有 `forwarder.lock`；模式/归属/节点不符、记录损坏/未知版本/权限不当均拒绝启动，SCADA 失联不会变更权威。纳管快照直接位于数据目录，避免不同目录锁保护同一快照。隔离 `--project` 只用于明确隔离验证，不是生产模式切换入口。

历史部署缺少归属记录须由部署管理员显式迁移。停服后的 `enroll` / `release` 检查预期代次、准确归属与操作者/原因；没有 force 或远程接管 API。解绑后本地数据库事务清除旧 active/previous/validated 并审计，保留草稿供重新校验应用。切换使用新事件库，旧队列保留供核查，不跨归属上送或伪造确认清理。本机部署管理员负责维护授权与 SCADA 登记停用；CLI 不代替 SCADA 用户授权。详见 [归属维护](configuration-authority.md)。

浏览器关闭、刷新、断网或升级不参与协议线程的生命周期。Web 断连只影响查看和操作；
已经运行的采集、映射和转发由 Forwarder 继续执行。没有已应用工程时运行态为 `empty`；
空工程或全部通道禁用的工程可以应用和恢复，运行态为 `ready`，不能显示为 `running`。
管理服务的就绪状态与“有协议通道正在通信”是不同判断。

## 3. 三层业务数据流与依赖方向

```text
设备 → Framework/core 协议适配 → Framework/app 统一点值、映射、转发 → 目标系统
                                    ↓
                           Forwarder 配置、诊断和持久化
                                    ↑
浏览器 → 同源 REST/WebSocket → ManagementServer → ManagementService
```

采集与转发协议通过统一点、绑定和路由解耦。Framework/app 提供工程模型、校验、通道编排、
点值内存态和转发规则运行时；产品数据库、配置修订、管理 API、SOE 持久队列和交付恢复由本仓负责。
不能把 Framework 的内存点值或 SCADA 的 `received` 确认当作产品持久化。

仅显式启动 `--management-port` 时，Forward 才会启动独立管理服务。这个兼容入口与正式 Web
共用 `powercomm_network` 的 Boost.Asio 和 Boost.Beast 实现，每个进程独立管理监听和线程。
每条连接的收发经同一个 `strand` 串行调度。非回环监听必须提供证书和私钥，最低使用 TLS 1.3。
该入口保留 HTTP/1.1 单请求短连接、16 KiB 请求头、明确正文长度、拒绝重复请求头和分块传输的约定。
同时最多接入 32 条 HTTP 连接和 16 条事件连接，管理任务最多 32 个，正文总预算为 16 MiB。

`ManagementServer` 在 Qt 线程核对 Host、Origin、管理令牌或一次性事件票据。
事件流只读，单连接最多排队 256 条消息且总量不超过 64 KiB。慢客户端断开后需重新取快照。
网络汇总按分钟记录连接数、积压、拒绝次数和延迟，不改变设备侧 `/api/v1/metrics` 的统计口径。
`ManagementService` 在独立工作线程中执行模型处理、配置数据库操作和运行用例。
`DurableEventQueue` 与 `DurableForwardQueue` 各使用自己的 SQLite 写线程。
协议回调经 App 点存储订阅进入采集器，不直接操作 HTTP 连接或 SQLite。

## 4. 当前目录职责

```text
api/                              已实现的本地管理 OpenAPI、事件 schema
src/app/                          模式选择、启动参数、数据目录锁、信号与退出
src/api/                          HTTP/TLS、WebSocket、令牌、限额、静态文件与 SPA fallback
src/application/                  配置修订、IEC104 CSV 生成、SCL有界检查/模型目录及私有资源快照、CSV/TSV/XLSX 读取与列映射追加导入任务、应用/恢复/回滚、运行日志、审计与窗口指标采样
src/infrastructure/               配置归属、专用 SQLite SOE/普通转发队列、配置库逐版迁移及手动留存维护
src/integration/scada/            内部 v1 编解码、认证 TLS、配置替换/失败恢复、点流、SOE 采集和持久发送
src/runtime/                      ProjectRuntime 装配、普通转发持久记录编解码/重放、跨线程存活验证和 systemd Watchdog
web/src/App.jsx                   统一导航、连接/演示模式选择和原型页面
web/src/api/                      本地管理 API 客户端
web/src/features/management/      真实服务工作区、共享通道/点表/地址绑定宿主适配、通道/点定义/映射及发送策略草稿、点表导入、窗口指标、只读持久队列和手动存储维护
web/src/data/                     明确标识的演示夹具
web/src/styles.css                已确认的科技蓝视觉系统和全局样式
web/tests/                        管理客户端与 Sites 静态 Worker 测试
packaging/                        依赖锁、隔离源码候选冻结、运行库打包、systemd、安装/升级/恢复及故障测试
cmake/                            安装与交付资源集成
tests/                            C++ 运行时/队列和 Python 管理 API 进程测试
```

`src/domain/`、`src/protocols/`、`web/src/components/` 和进一步的页面拆分是按真实职责演进的方向，
不是当前已存在的功能。不得复制 Framework 私有类型或为形式分层建立空壳文件。
`docs/prototype/` 保存原型审核历史和设计 QA；仓库只维护 `web/` 这一份 Web 页面实现。

## 5. 页面与导航边界

统一保留 `home`、`points`、`acquisition`、`forwarding`、`status`、`logs`、`settings` 页面标识。
页面只通过同一导航状态切换，跨页跳转传稳定资源 ID，不依赖协议实现类。

| 页面 | 真实模式当前能力 | 尚未接入的目标能力 |
| --- | --- | --- |
| `home` | 服务版本、运行状态、配置版本、通道/点位数量、窗口吞吐与请求队列、管理入口 | 端到端延迟和异常摘要 |
| `points` | 分页表格、当前值/品质/时标；服务端 ID/名称、绑定通道、品质筛选与 ID/名称排序；点定义管理入口和 IEC104 CSV 导入预览；设置页列映射追加导入 | 旧 XLS、超过有界任务规模的点表导入 |
| `acquisition` / `forwarding` | 实际状态、窗口速率、计数、请求队列、配置查看和运行命令；通道定义管理入口、IEC104/IEC61850 MMS参数与报告草稿、MMS绑定Read | Modbus/UDP专用表单；仍可用工程 JSON |
| `status` | 实际状态、窗口吞吐、内存请求队列、收发/错误计数、事件连接、本地 SOE 及普通转发持久队列诊断 | 吞吐历史、延迟分位图 |
| `logs` | 持久运行日志与独立审计、关键词/级别/资源/时段筛选、排序、暂停刷新、关联通道跳转、诊断 JSON 导出 | PointId/事件 ID/追踪 ID 专用查询、原始报文抓取 |
| `settings` | IEC104 表单/CSV 预览、IEC61850 SCL模型导入与MMS通道/地址/报告配置、CSV/TSV/XLSX 列映射追加导入及来源记录、通道/点定义与绑定/转换/组/路由过滤及发送策略、工程 JSON、草稿、校验、应用、历史、回滚和手动存储维护 | Modbus/UDP专用表单、自动维护和旧配置补发队列人工恢复 |

SOE 队列有受鉴权的状态及分页导出 API。Web 状态页展示数量/容量、正文大小、待写与失败数、
采集器支持/不支持绑定及拒绝计数。本地管理模式不启动 SCADA 上送；纳管模式的持久交接见第 9 节。
状态页可手动分页浏览持久事件、展开原始记录和导出当前页 JSON；每页最多 50 条，游标保持十进制字符串精度。
它不确认或删除事件，也不把逐页读取宣称为全队列一致性快照。
`/api/v1/logs` 保存通道状态、运行错误和请求失败，与审计分开；保留最近 2000 条、正文最多 2048 字符、每秒最多 20 条，返回本次运行省略计数。`/diagnostics` 导出最多 100 条通道、日志和审计，不含令牌。

## 6. 业务映射和演示数据边界

Web 初始显示连接页；用户输入管理令牌后进入真实模式，也可以显式选择交互演示。
真实模式仅使用 `web/src/api/management.js` 返回的数据。鉴权失败、网络失联、非 JSON 响应或 API
版本不兼容会显示错误，不自动退回演示数据。失联时保留最近快照并暂停修改操作。

2026-10-02：真实管理工作区通过 `@powercomm/channel-ui/v1` 复用 SCADA 仓库中的 `web/shared/channel-ui`，共享通道列表、详情、IEC104 Client/Server 字段与草稿编辑器。组件不包含 HTTP、令牌或配置权威；宿主使用 Forward API，保留实际状态、运行启停及指标。通道参数编辑保留稳定 ID、方向、绑定和其他协议字段，只写入本地工程编辑区，随后继续既有保存/校验/应用。参数编辑中的未提交字段切换页面仍保留；工程文本或版本变化时拒绝覆盖并要求重新读取。其他协议仍用高级 JSON，禁用通道的引用合法性由后端校验。

2026-10-03 共享点表增量：点定义草稿列表通过 `@powercomm/point-ui/v1` 复用 SCADA 的 `web/shared/point-ui`，显示稳定 ID、名称、种类/值类型、单位及宿主计算的绑定/转换引用数。新增、复制、编辑、删除、影响预览及工程 JSON 冲突检查继续由 Forward 宿主承担；不套用 SCADA 的输入绑定或历史策略语义。实际点位查询继续显示 Forward 的当前值、品质和时标。该共享切片只统一定义列表，完整点表和映射编辑器仍按各自契约实现。

2026-10-03 共享绑定增量：真实映射工作区通过 `@powercomm/binding-ui/v1` 复用协议地址绑定列表及 IEC104 输入/输出地址字段。点位/通道候选、原始配置详情、其他协议保护、扩展字段合并、文本/修订冲突、删除影响、保存/校验/应用继续由 Forward 宿主负责；SCADA 的独立输入绑定管理及原点编辑器使用同一字段组件。共享校验只覆盖 IOA/TI 地址值，两产品的点类型及禁用通道引用规则分别验证，不把输入绑定等同完整转换映射或转发路由。

共享包版本和代码/CSS 摘要加入跨仓兼容选择，使用同级 `file:` npm 依赖，React 由宿主去重；构建后的部署不依赖另一检出或 Node。演示通道页继续保留明确夹具，不与真实 API 混用。

映射草稿编辑器直接使用 schema 6 的 `bindings`、`mappings`、`mappingGroups` 和 `forwardRules`，
区分协议地址绑定与点值转换。专用地址表单面向 IEC104 Client/Server；其他协议地址字段保留，继续用
工程 JSON 编辑。路由选择已有通道，合法协议组合由服务端确认。记录稳定 ID 编辑时不可修改；映射组删除会先列出关联转换和路由，再显式确认编辑区中的级联删除。
表单未写入字段由同一工作区持有，切换页面保留，阻止保存/校验/应用和自动正文替换；文本或修订变化后拒绝覆盖。
集合按每页 25 条显示、引用建议最多 20 项。它处理已按需读取的配置正文，不新增全量运行点位查询。
客户端只做字段和引用提示，保存/校验/应用仍由服务端检查完整图关系、协议限制和运行资源。

2026-10-03 规则策略增量：schema 6 的 `forwardRules` 可选 `filter` 与 `sendPolicy`，原有工程可以省略；
未编辑策略时 Web 保留缺省状态及嵌套扩展字段。运行过滤针对映射后的输出 PointId，支持有限点集合、
`good`/`suspect`/`bad` validity 集合及有限数值上下限；空品质集合、重复/不存在的点、非法范围或策略即使在禁用规则中也会被拒绝。
启用规则所选点还必须能从其来源到达目标 DataOutput。
数值范围不把 Boolean 隐式转换为数字。发送模式为 `onChange`、`everyUpdate`、`periodic`、`changeOrPeriodic`：
变化判定比较值和完整品质，数值死区为相对上次成功受理值的绝对差，Boolean 变化和品质变化不受数值死区抑制。
周期为 100～86400000 毫秒，使用单调时间，仅在获得真实观测且通过过滤后调度，不生成无观测的默认点值。
每规则/输出绑定独立维护受理基线；`durable:true` 由 Forwarder 接入持久写入，提交成功才推进基线。
这些策略继续经过草稿、完整校验和全工程应用，不构成局部热更新。

2026-10-03：通道和点定义在同一工程草稿中支持新增、复制、编辑及删除。新通道表单支持 IEC104
Client/Server；现有其他协议允许改名、启用、复制或删除，通信字段继续由高级 JSON 编辑。
复制仅复制定义，须填写新的稳定 ID；通道副本默认禁用，并提醒核对监听端口。点定义区分
状态 Boolean/Integer 与测量 Integer/Real，支持名称、描述和单位；已有稳定 ID 只读，扩展字段保留。
删除通道先展示全部关联绑定和路由，确认后按真实外键删除这些记录，保留点、转换与组。
删除点先展示直接绑定、转换和相关路由的可达性估计；仅删除直接引用，保留其他点、通道、组和路由。
预览包含禁用记录，不以无效工程中的重复子项 ID 扩大删除。完整可达性、协议和端口资源仍由
服务端校验与应用确认，编辑区成功不能当作配置生效。定义列表和影响记录有界分页；未写入表单
同样跨导航保留、阻止其他表单与生命周期操作，并参与重新读取和修订冲突保护。

2026-10-03 IEC61850 接入增量：正式服务使用既有 Core libIEC61850 MMS Client/Server，
Forwarder 不复制 MMS 编解码。`application/iec61850resources` 对上传的 SCD/ICD/CID/SCL 做有界 XML/模板
检查，再用公开 ScdParser 生成 IED/AP、ST/MX值及配套q/t、RCB目录。`POST /config/iec61850-resources/inspect`
只读，不保存草稿。Web只处理原件字节和服务器目录，不解析XML；明确写入工程编辑区后继续CAS保存、校验、全工程应用。
通道支持MMS Client报告订阅和Server监听/IED筛选/AP网络绑定；地址支持Observe采集和Publish转发。
目录是建议，完整SCL、FC、类型、RCB必备字段/ConfRev及实际后端能力仍由Framework预检。

本地 schema 6 工程新增 Forwarder 扩展 `iec61850Resources:[{id,fileName,sha256,contentBase64}]`，
id为原件SHA256，单份2MiB、最多4份且合计4MiB；工程正文仍限8MiB。资源嵌入原有修订事务与摘要，
因此保存、导出、保护修订、恢复、回滚和历史清理共用既有规则，无另一个文件库的GC/提交时序。
运行时创建私有临时快照并传 `ResolvedProjectResources`，不接受外部路径。XML深度64、节点100000；
模板递归、DTD/实体及声明count的数组拒绝（当前公共模型仅支持标量），展开节点100000、叶10000、模板深度32、字符串/子树复制预算16MiB；目录每类最多1000项且正文总计1MiB。
完整资源内容进入配置scope摘要，模型改动隔离普通持久转发；重新应用相同正文才能重放旧scope。

`POST /channels/{id}/commands` 的read只接受已生效、启用的DataInput/Observe绑定，返回202和字符串requestId，
完成通过运行日志及点快照观察。单值Read不组合q/t，结果为Suspect且无sourceTime；真实报告才组合值、质量、UTC时标。
Server更新按LocalModelUpdated完成，不代表远端业务持久确认；持久重放仍沿用现有每目标FIFO和可能重复语义。
此增量面向本地管理和隔离工程启动。Forward v1没有SCL资源传输契约，纳管Prepare与恢复显式拒绝该扩展；
SCADA点流/SOE仍保持现有IEC104投影。GOOSE、SV、Control/Operate、61850 SOE、物理IED互操作、
目标设备容量及长期运行不由本地MMS短测替代。

窗口指标由管理 application worker 每秒采样 Framework 通道计数，使用单调时钟和目标 10 秒滚动窗；
请求不会推进采样或改变窗口。`/metrics` 汇总工程吞吐与即时请求队列，`/channels` 附同口径通道速率和容量。
新运行实例或计数下降重置采样并增加进程内 `runtimeEpoch`，进程 UUID 区分服务重启；独立启停/重连不伪造累计归零。
累计计数保持十进制字符串，汇总溢出明确不可用；初始采样、无工程及无启用通道不显示虚构速率。
接收点事件是端点观测次数，提交转发是端点受理 Publish 次数；字节含控制帧，均不表示持久化或目标业务提交。
待提交与处理中请求共同占用配置容量，不与 SOE 持久队列相加，不计算无来源的端到端延迟或健康分数。

真实模式按需分页查询，以 REST 快照为权威；每 3 秒刷新，并用 WebSocket 事件触发刷新。
周期请求使用 `/config/status` 取得修订、操作和运行配置元信息，不携带工程正文；仅配置工作区按需读取
`/config`，正文按草稿修订缓存。工程 JSON 及通道、点定义、映射表单和点表导入任务的未保存状态阻止自动替换编辑区；修订冲突继续由
后端检查。`/system` 不为取得状态而解析工程正文。点位和日志先在服务端筛选、稳定排序，再分页并返回筛选后的总数。
事件重连重新获取快照，不能靠缺失的事件补齐状态。管理令牌仅留在当前页内存，不存入浏览器持久存储。

演示模式继续保留已确认的科技蓝视觉、通道编辑、点表流程、日志和配置交互资产。
`prototypeData.js` 和示例记录必须有持续可见的演示标识；演示计数、成功反馈和图标协议不构成发布能力。
普通静态预览及 Sites Worker 不运行 C++ 后台；需要完整真实模式时应由 Forwarder 同源提供 Web。

2026-10-03：设置页通过 `/config/point-imports` 提交 CSV/TSV 列映射追加任务。浏览器只读取原始文件字节，不实现文件解析；服务器检查 UTF-8、列数、类型、标识与地址冲突，独立单线程池解析，应用 worker 进行完整工程预检。输入上限 2 MiB、10000 条数据记录、64 列、每字段 2048 UTF-16 单元；记录号包含表头并按 CSV 逻辑记录计数，列索引从 0 开始。只为既有启用 IEC104 Client/Server 追加 TI=1/13 点与输入/输出绑定，保持通道、转换、组、路由和未知工程字段；路由合法性仍以完整预检为准。

任务状态、预览与最多 1000 条错误通过 REST 读取，错误总数与截断标记单独保留。最多保留 4 个任务，15 分钟过期，重启丢失未提交任务；取消与关闭不会修改草稿或运行工程。任务 ready 且无错误、预检通过后，显式确认并核对基础草稿修订，才在同一 SQLite 事务写入新草稿、来源记录与审计。来源记录保存文件名、格式、SHA256、大小、列映射、通道、预检结果和单一管理员标识，不保存原文件；仍须独立校验并全工程应用。成功提交沿用 `config.draft` 通知，不新增 WebSocket 导入消息。导入字段与任务跨导航保留，并与其他配置表单和生命周期操作互斥。

2026-10-03 后续增量：`.xlsx` 沿用同一追加导入生命周期。`xlsxpointtable` 使用 Qt Core 的流式 XML 与公共 ZLIB 接口，在内存中校验 ZIP 中央/本地目录、CRC、关系和边界；不依赖 Qt GUI、QXlsx、私有 Qt API、浏览器解析或磁盘解压。最多 2 MiB 上传归档、256 条目、32 工作表、100000 条共享字符串；单项展开最多 16 MiB，总展开最多 32 MiB。读取工作簿真实关系，不假定 sheetN 文件名，不访问外部关系，拒绝路径穿越、重复条目、加密、宏、ZIP64 和 DTD。格式依据为 [PKWARE ZIP 规范](https://pkware.cachefly.net/webdocs/casestudies/APPNOTE.TXT)、[SpreadsheetML 结构](https://learn.microsoft.com/en-us/office/open-xml/spreadsheet/structure-of-a-spreadsheetml-document) 与 [zlib 公共接口](https://www.zlib.net/manual.html)。

XLSX 检查先返回工作表名称/可见性，再按明确的 `sheetName` 和实际 `headerRow`（1～1000）读取表头/样例。稀疏行和单元格保留物理坐标，跳过全空数据行；与 CSV 共用 64 列/10000 非空数据行/2048 UTF-16 字段及业务预检限制。支持共享/内联文本和数字，不读取缓存公式值，公式、错误、明确日期类型或可识别的日期时间样式单元格明确失败；日期样式只用于拒绝，不应用显示格式。错误报告使用 Excel 实际行及从 0 开始的列号。进度阶段与原始归档字节分开表示，来源持久记录工作表与表头行；提交前不改变草稿/运行工程，原文件和未提交任务不持久恢复。旧 XLS/XLSM/XLSB/ODS、公式计算、完整 Excel 格式兼容与超限流式文件不在此能力中。

## 7. API 与安全边界

当前版本化契约为 `api/openapi.json` 和 `api/events.schema.json`。后续变更先同步契约和测试；
破坏性字段变化不能悄悄复用版本号。当前资源包括 system、config、channels、points、forward-rules、
operations、audit-events、logs、metrics、event-queue、forward-queue、storage、health 及 events。

- REST 使用 `data` 成功信封和含 `code`、`message`、`resource`、`traceId` 的错误信封。
- 普通分页使用 `offset`/`limit`，最大页大小 100；SOE 导出使用全局 `queueId` 的 `after` 游标。
- 点位查询支持 `q`、`channelId`、`quality`、`sort`、`order`；品质筛选按当前值 validity，未观察值为
  `unobserved`。日志支持 `q`、`level`、`resource`、`from`、`to`、`sort`、`order`；UTC 时段为左闭右开。
  搜索文本和资源标识有长度限制，未知、重复或无效筛选参数返回 `INVALID_QUERY`。
- 管理令牌文件不存在时生成随机令牌，只允许拥有者访问；已有弱权限文件拒绝使用。
  当前是单管理员 Bearer 令牌机制，尚不是多账号、密码登录、会话管理或 RBAC。
- WebSocket 先经鉴权 POST 获取 30 秒一次性票据；事件包含类型、服务时间、资源、序号和生效修订。
  该事件流是有界通知，不是持久日志或状态恢复存储。
- 实施 Host/Origin 检查、正文/请求头大小限制、请求速率和并发限制，不开放任意 CORS。
  当前 HTTP 连接上限 32、事件连接上限 16，应用待处理请求上限 32/16 MiB；慢事件客户端会断开。
- 存活和就绪端点无需令牌且不返回业务配置。`health/ready` 在配置应用、启动恢复或运行错误时返回未就绪。

## 8. 配置生命周期与持久化

本地管理模式保存 `draftRevision`、`validatedRevision`、`activeRevision`、`previousRevision`，
配合 `runtimeState` 和配置操作状态判断实际运行情况。`activeRevision` 是已提交的有效版本，
不单独证明通道在线。草稿保存基于 `expectedRevision`，应用/回滚基于 `expectedActiveRevision`；
过时版本拒绝覆盖。

应用流程为：预检候选工程 → 记录操作 → 停止旧工程 → 启动候选 → 确认运行条件 →
事务提交有效版本、操作结果和审计。空/全禁用工程确认就绪后提交，不伪造 Running。
这是**全工程停启**，不是只重启变更通道或无缝热更新，应用期间会中断旧工程通信。

失败时停止候选并恢复上一已提交工程；旧版本记录不会提前被覆盖。恢复本身失败时明确进入错误状态，
需人工处理。回滚复用同一应用流程恢复上一有效版本。进程重启把未完成操作标为失败，校验已提交工程摘要，
重新加载该版本；损坏数据或不支持的数据库版本拒绝启动，不静默初始化替代运行配置。

`<data-dir>/forwarder.db` 保存工程修订、操作、审计、运行日志、导入来源、本地节点身份及存储策略；
当前归属的事件库保存 SOE，`forwarding-authority-<generation>.db` 保存普通转发请求。
各库使用 SQLite WAL 与 `synchronous=FULL`，配置写入在应用 worker，两个持久队列各有独立 writer。
`forwarder.lock` 拒绝另一个产品进程占用同一数据目录。

2026-10-03：配置库正式迁移至版本 2。空库经 v1 初始化再迁移，真实 v1 保留工程、摘要和修订元信息，
补齐导入来源表和新的存储策略单例；迁移、版本更新在同一事务中提交。迁移失败回滚，未来版本、
错误列类型/NOT NULL/主键或损坏策略拒绝启动，不覆盖旧数据。历史 v1 主键的 SQLite 约束表示保持兼容。
这是 v1→v2 的实际迁移，后续未知 schema 和复杂跨版本迁移仍须分别实现与验收。

`GET /storage` 提供策略、库/WAL 大小、页数/空闲页/配置库限额、磁盘可用空间及当前删除预览，
只返回队列 basename，不泄露数据目录路径。正常新写入继续保留 64 MiB 低空间保护；手动维护允许在低空间下尝试释放可清理历史。
策略覆盖配置修订数量、已完成操作/审计/导入来源/日志的天数和条数，按超出天数或条数计算。
配置修订至少保留最近两份，并额外保护 draft/active/previous/validated、非终态操作和仍保留的导入来源所引用修订；
未知或 NULL 操作状态保守按非终态处理。受保护关系可能使实际保留数量高于策略上限。
策略更新和明确确认的维护都检查 `expectedDraftRevision` 与字符串 `expectedPolicyRevision`，
策略/清理结果与审计同事务提交。自动维护默认关闭，显式启用后由应用 worker 每分钟检查单调时钟到期，忙时延后；启动和策略变更等待一个完整间隔。每次自动清理共享最多 10～1000 条额度，仍保护仍保留的导入来源和当前归属补发 scope 的最新匹配历史修订；队列保护读取失败时停止维护。维护执行前重新计算，预览只是最近快照。
受控 `wal_checkpoint(PASSIVE)` 在清理事务前执行并记录帧数和阶段，不运行 VACUUM，不承诺立即缩小数据库文件。
SOE 和普通补发库始终排除在留存维护之外，也不改变其确认/删除语义。

### 2026-10-03：普通点值持久补发

本地管理和纳管服务均按配置归属代次打开独立的普通转发 outbox。运行工程 JSON 经过 Qt JSON 紧凑规范化后
计算 SHA256 作为 scope；切换工程时不改写旧记录，其他 scope 标为隔离，仅恢复完全相同的配置 scope 后才重放。
归属变化使用新的数据库，不跨归属发送。队列 schema 2 保留 v1 记录并增加人工隔离与同事务处置审计；REST/Web 可按 scope 分页查看和导出原文。管理员丢弃旧 scope 必须提供精确内容水位、原因及明确确认；当前活动 scope 与正在重放的记录受保护。损坏目标队首可隔离保留原文，仍计入容量，后续有效队首可推进。历史修订仅恢复为新草稿，经过原有校验与应用后，完全相同的 scope 才重放；不会重绑到新配置。

`durable:true` 的输出请求先由专用 writer 以 SQLite FULL 事务提交，成功后才报告受理。
记录使用 schema 1 的 QDataStream（Qt_6_0 编码版本）保留 Boolean/qint64/double 值、完整品质、
可选源时标及其全部时标品质/精度、传播身份、绑定、转换和规则引用，SQLite 行另存 JSON 正文的 SHA256 摘要。
队列全库最多 10000 条、正文合计 64 MiB，每配置/目标最多 2000 条，当前工程最多 256 个启用的持久目标。
容量满或落盘失败拒绝新记录、保留旧记录并诊断，不宣称所有输入零丢失。

重放按目标独立 FIFO，只提交当前队首；不同目标可以独立推进。IEC104 Server 必须有当前代次的 Active 会话，
不能因监听就绪就排空无人接收的队列。损坏摘要、编解码或引用不匹配保留队首并暂停该目标；失败按 1～30 秒退避。
成功请求须具备现有 `LocalModelUpdated`、`ProtocolSubmitted` 或 `ProtocolConfirmed` 完成证据，再事务删除准确队首。
这些证据分别表示本地模型更新、协议提交或协议确认，均不等同目标业务数据库持久提交。
崩溃或确认写入失败可能重发，不能宣称恰好一次。持久路由不再额外生成重连快照，与 SOE 的 SCADA 持久检查点相互独立。
`GET /forward-queue` 只读展示累计/活动/隔离数量、容量、处理中请求、各目标队首、退避和最近完成证据；
浏览器关闭不会停止服务侧写入和重放。

## 9. SCADA 点流与本地 SOE

纳管模式支持单工程首次应用与运行中全工程替换，Prepare 只预检，Activate 才停启；失败恢复旧模型和旧快照。凭显式证书、私钥、CA 和服务端名称建立 TLS 1.3 双向验证；
Welcome 不提供信任配置。首次应用前失联停止进程；已应用后断线继续采集，并以 1～30 秒退避重连。
本地已应用快照有节点归属、大小、记录摘要和模型摘要检查，以 `QSaveFile` 提交，成功才声明实际修订。
通过 capabilityNegotiationV1 协商 iec61850DataV1/iec61850ResourcesV1 后可随 schema 6 模型携带不可变 SCL 原件，容量/摘要/规范 Base64 与本地预检一致。旧对端保留旧 Welcome 信封，不接收新能力数据或资源；纳管模式不接收 Web 本地编辑。

当前值流要求所有点具有唯一启用的 IEC104 Client 或已协商的 IEC61850 Client Observe 输入绑定，最多 4096 点。
发送端通过 Begin/Chunk/Cursor/End 完整快照和连续增量维护一致性，校验 SCADA 的 `received` 水位，
一个快照或增量批次等待确认，10 秒无确认关闭会话。SOE 观测以副本更新当前值，原始事件仍由独立 SOE 订阅保留。序列缺口使订阅失效，connectManaged 在重连前重新订阅并等待新观测。序号连续但来源/质量不可投影的观测只清除该点缓存并使当前传输流失效，保留订阅接收后续可信观测；设备恢复早于 TLS 重连时，新值及来源代次也不会丢失。缺点时仍等待完整观测集合，异常值不进入新快照。该恢复边界已有单元回归与 SCADA 浏览器整链验收覆盖。
Hello 点流上限已从 64 KiB 提高到 v1 允许的 1 MiB，覆盖最长合法绑定 ID 的 4096 点游标；
仅快照容量失败时明确诊断并关闭当前会话，保留有效点源、订阅和缓存；重新协商足够容量后可恢复。

`SoeEventCollector` 独立于当前值流订阅已启用 IEC104 Client 或 IEC61850 Client Observe 输入绑定。混合协议工程仍可采集其中
受支持绑定，其他输入计入 `unsupportedBindings`。采集器只持久化原始输入观测，跳过 `hopCount > 0`
的映射派生输出；派生结果保留源身份用于转发，不作为另一条原始 SOE，也不计入源投影拒绝。
原始输入仍须通过严格的点位、绑定、通道和代次校验。SOE 投影保留类型、品质、来源代次、源/接收时标和
发生时的有效配置修订；没有设备原生事件 ID/序号时保持 `null`。MMS SOE 保留原始标准品质位、UtcTime 分数转换的纳秒值和时标品质；q/t 单独变更也可触发事件。本地队列的 `_sourceProtocol` 防止 raw:null 绕过协商，发送前去掉该本地字段。IEC104 转发支持 TI30/36，必须有 AbsoluteUtc 源时标；时钟失败/未同步映射 CP56 IV，Server 的 stationTimeZone 默认 UTC，TI1/13 保留原行为。

`DurableEventQueue` 在 SQLite 事务中为每个工程/节点分配持久 `streamId`、单调序号和稳定事件 ID，
提交后才发 `eventStored`。默认最多 10000 条/64 MiB，待写最多 256，分页/确认待处理请求最多 64。
满队列、写入失败或无法投影的新事件有明确反馈，旧事件保留；受理写入不等于已经持久化。
正常退出排空已接受写入，已提交事件通过进程强杀后的重开测试。

队列只允许经可信适配器验证的 `locallyPersisted` / `targetCommitted` 检查点清理连续前缀，
`received` 不删除。当前没有 HTTP 清理或伪造确认入口。`ManagedEventSender` 每次读取最多 50 条，受协商字节限额约束，等待当前会话的精确水位。
全工程 Activate 开始时暂停旧会话的事件读取、发送与确认；迟到 DataAck 不清队列，新认证会话重新按实际修订发送，避免替换期间混用两个工件。
SCADA 实际监听派发到有界工作池，按事件有效修订校验点/绑定/通道和类型，在 MySQL 同一事务提交原始输入、去重和连续水位后返回 `locallyPersisted`。
确认丢失时按稳定 ID 重传；`received` 不清理，失联不停止采集。事件原始输入不直接触发告警/通知/控制，不宣称 `targetCommitted`。
实现与实测边界见 [纳管/systemd 验收](acceptance/managed-systemd.md)。

## 10. 构建与发布边界

中间文件位于 `.build/<preset>/`，CMake 安装树位于 `install/<preset>/`。
`linux-ci` 默认开启测试；其他 preset 如需 CTest 须显式设 `POWERCOMMFORWARDER_BUILD_TESTS=ON`。
XLSX 读取通过 CMake 公共 `ZLIB::ZLIB` 链接，构建主机须提供 ZLIB 开发库；交付工具将其非 glibc 运行库纳入包内依赖闭包。
先构建 Web，再安装服务；`web/dist/client/` 进入安装树 `web/`。Web 的 `dist/server/` 和
`dist/.openai/hosting.json` 是 Sites 构建入口，不是设备上的常驻 Node 服务。

完整 Linux 交付由 `packaging/build-linux-package.sh` 生成，包含服务、静态 Web、Qt/非 glibc 动态依赖、
OpenSSL TLS 与 SQLite 驱动、启动/就绪探针、版本 manifest 和逐文件摘要。原始 CMake 安装不等于完整交付包。
部署工具将版本放在 `/opt/powercomm/releases/<packageId>/`，原子切换 `current`，数据独立保存在
`/var/lib/powercomm/`。升级先停服务并备份数据；启动/就绪失败可恢复旧程序和数据，中断事务须显式恢复。
详情及权限边界见 [packaging/README.md](../../packaging/legacy/forward-v1/README.md)。

systemd 单元使用 Type=notify、30 秒 Watchdog、启动就绪检查、异常重启和受控停止。WATCHDOG 心跳须经过主线程与管理工作线程；暂停进程时心跳停止，恢复后继续。只有通知套接字时才启用，不影响容器前台运行。纳管单元使用 LoadCredential 加载双向 TLS 凭据，已应用快照恢复成功或首次认证准入后发送 READY；纳管 WATCHDOG 心跳经过 SQLite 持久队列写线程和主线程，配置替换期间继续使用该存活检查。
部署工具需要 Python 3.10+、systemd 和 `ldd`，服务运行本身不依赖 Python。纳管升级使用 `--readiness systemd` 核验 Type=notify 的 READY，不访问本地 HTTP；独立模式保留 HTTP 探针。
依赖版本锁见 `packaging/dependencies.lock.json`；开发包记录工作区状态，未提交源码或锁不匹配时
`releaseEligible=false`，正式 `--release` 会拒绝。打包还核对 CMake 源目录；正式包要求 Release、按锁文件重新构建 Web，并在封包前复核源码状态未变。

兼容组合由同级 `powercommscada/contracts/compatibility/matrix.json` 登记，依赖锁选择具体行并保存
内部协议 schema/共用示例及共享 Web 包摘要。依赖检查与打包均验证两产品/App 版本、模型 schema、
协议和共享包来源/摘要，结果写入交付 manifest；原有精确 Git 修订锁和 CTest 继续生效。
当前仅登记协议 v1 / App 0.7 / 模型 schema 6 的配套组合，不能据此宣称任意独立升级或 N/N−1 兼容。
公共 Web 包从同级 SCADA 源码通过版本化 npm 本地依赖构建，运行交付包不依赖 SCADA 安装。
Vite与Node管理测试保留本地包符号链接身份，并从Forwarder自身node_modules解析peer依赖；干净构建不依赖SCADA先执行npm安装。
正式打包和依赖验证先检查精确锁定 SCADA 提交的 Git 对象，要求兼容文件和所选共享包的必要源码真实入库；
新 HEAD 或未提交工作区文件不能补足旧锁。缺失时在构建前列出路径与只读核查命令，开发包仍按工作区兼容检查。
2026-10-03 配套源码入库后，精确锁推进至 Framework `954a6ed50f6c85c591efa8ffce0fb07985d24f72` 与 SCADA `e77b8a1d125e07167f2b26d806fbedfcc5287b62`，包含兼容检查器、契约和所选共享包源码。`packaging/export_source_candidate.py` 保存三个 Git HEAD bundle 和当前非忽略源码，导出可重建的开发评审候选，始终 releaseEligible=false。
`packaging/freeze_release_candidate.py` 在新的隔离目录保留原 HEAD 作为父提交，按当前源码字节创建三个私有候选提交，仅更新候选 Forwarder 的精确锁并复核兼容摘要。原仓库、索引、锁及未提交改动不变；候选源码、Git bundle 与 manifest 可供重建和评审。候选仍需实际干净构建、测试和 `--release` 门禁；通过门禁表示满足机器检查，不代表人工批准、远程 CI 或生产部署。

历史上曾配置手动触发的自托管 Linux 验证工作流，现已移除；远程 CI 执行未作为已完成验收记录。
本机真实 systemd 已完成隔离安装、自动重启、Watchdog 与升级回滚；目标 CPU/glibc ABI、真实设备、断电和 7×24 稳定性仍待目标环境验收，
当前开发包不宣称可直接生产发布。

## 11. 验证记录与后续工作

2026-09-24 已验证隔离运行、SCADA 首次应用/快照恢复及模拟 IEC104 当前值链路；当时 Web 全部为演示。
2026-09-26 新增本地管理、配置持久化/恢复、Web 真实模式、SOE 本地队列、容量修复和交付工具。
当前 CTest 登记十三套，包含运行时、SOE/普通转发队列、存储维护、CSV/XLSX 解析、Python 管理/导入/策略/存储 API、配置归属、打包故障及真实 IEC104 双通道 200 点验收；Web 单独运行管理客户端
和 Sites 测试，具体范围见 [tests/README.md](../../tests/forward/README.md)。
2026-10-03 本轮最终统一 CTest 十三套全部通过，无失败，93.40 秒；同级 Framework 独立三套通过，127.67 秒。
这些记录验证本轮源码及所列故障路径，不代表新增量已有干净正式发布包或目标环境长期验收。

2026-10-03 后续收尾已补齐 MMS SOE、带时标104转发、旧 scope 人工处置与草稿恢复、默认关闭的自动留存维护及纳管 MMS 资源/点流/原始事件链路。最新回归和交付候选证据见 [高优先级收尾验收](acceptance/high-priority-2026-10-03.md)，历史套件数量和日期保留当时语境。
最新隔离精确候选从零构建，CTest19/19通过（111.81秒）、Web95/4和纯工具60项通过；`--release`机器门禁、完整包验证及私有目录真实升级/回滚/失败恢复通过。Ubuntu24包内MMS两方向及同PID200点72.701秒IEC104负载/重连/强杀恢复实测通过。候选冻结时未修改原锁；随后配套源码入库并推进精确锁，原候选提交、包及验收回执保留。机器门禁不代表人工生产批准、远程CI或目标设备验收。

后续重点是超限点表/持久任务恢复、Modbus/UDP配置表单、指标历史与端到端延迟、多账号权限、下游告警/通知业务提交，
以及目标设备容量、协议互操作、后续跨 schema 升级迁移和长期稳定性验收。
本轮规则策略、普通点值补发和 v1→v2 手动留存维护已有实现；现有回环和故障注入测试不替代上述目标环境验证。

## 12. 首版验收约定

用户明确指定：Ubuntu 24.04 Docker + 包内 Qt6，最小一个 IEC104 采集通道、一个 IEC104 转发通道、200 个辅控点、本地 Web 管理；SCADA 纳管另行验收。首版点表支持 TI=1 单点遥信与 TI=13 短浮点遥测，保留品质；本条范围不等同全部 IEC104 服务、SOE 恰好一次或遥控交付。

`POST /config/iec104-preview` 解析 UTF-8 CSV（1 MiB、1–2000 点、引号与 CRLF），检查 ID、方向内 IOA 唯一性、类型和地址，生成 schema 6 工程预览，不写草稿。页面使用既有保存/校验/应用生命周期。`GET /points` 的 current 为本次运行观察值；尚未采集时为 null，整数使用字符串保持精度。工程 JSON 和诊断文件可从 Web 导出。

真实验收同时运行 IEC104 设备模拟器、打包后的 Forwarder 和目标客户端，逐点核对值、品质和地址，覆盖总召、采集/目标断连、进程 SIGKILL 恢复和 SIGTERM 退出。干净容器只挂载交付包与测试程序，不挂载宿主 Qt/源码，不联网安装软件。记录见 `docs/acceptance/standalone-iec104.md`，脚本见 `tests/docker_acceptance.py`。
