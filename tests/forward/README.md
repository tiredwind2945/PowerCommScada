> 2026-10-11 单源迁移：下文保留历史测试记录；本轮迁移后的结果以新的执行记录为准。
> 当前服务源码为 `server/forward/`，测试为 `tests/forward/`，管理 Web 为 `web/forward/`。
> 本仓使用 `cmake --preset linux`、`cmake --build --preset linux` 和
> `ctest --preset linux --output-on-failure`。统一构建包含 Forward 与 SCADA，Forward 目标依赖闭包仍隔离 SCADA 业务；构建会自动生成管理 Web；可选 Schema 核验使用
> `contracts/forward/management/v1/openapi.json`。真实 systemd/Docker/长测仍须显式授权环境。

# 验证范围

CMake 使用 `POWERCOMMSCADA_BUILD_TESTS=ON` 开启测试；`linux` preset 已默认启用。
各产品 preset 按实际编译的服务登记测试；可显式关闭该选项。Linux 完整验证：

```sh
cmake --preset linux -DCMAKE_PREFIX_PATH=/path/to/Qt/6.10.0/gcc_64
cmake --build --preset linux --parallel 2
ctest --preset linux --output-on-failure
```

已有 Debug 构建可使用 `ctest --test-dir .build/linux --output-on-failure`。
测试中的进程是当前构建的 `powercomm-forwarderd`，不是手工选择的旧二进制。
管理 API 进程测试依赖 `.build/linux/web/forward/index.html`，daemon 构建依赖会生成它。
管理 Web 与 Sites 回归也已登记为 CTest 项。新增配置仓储回归覆盖草稿/校验/应用审计失败
同事务回滚、已提交版本重开、运行中操作重启失败、归属代次重置及导入来源全或无。

## 初始登记的 CTest 十三套测试（后续增量见下）

| 测试套件 | 当前覆盖 |
| --- | --- |
| `powercommforwarder_runtime_tests` | 工程加载/预检、启停和信号退出、SCADA 握手与首次应用、快照损坏/写入失败、TLS 拒绝、点值/事件投影、快照与增量确认。最长合法 ID 的 4096 点快照和小协商容量恢复；单调窗口采样、重置、延迟、累计精度和汇总溢出；SOE 经真实映射后仅持久化源事件且不误报，原始绑定错配仍拒绝 |
| `powercommforwarder_durable_event_queue_tests` | 正常退出排空、重启身份/序号、收到提交回执后 SIGKILL 恢复、拒绝 received 清理、持久确认前缀、容量拒绝、分页/工程隔离、错误路径以及混合协议 SOE 采集 |
| `powercommforwarder_durable_forward_queue_tests` | 独立 SQLite FULL writer、全库/目标容量与准确队首确认、重开和配置 scope 隔离、完整值/品质/源时标编解码与整数精度、摘要/坏结构/未来版本拒绝、IEC104 Active 会话前保留与 FIFO 重放、确认写入失败保留及有界退避 |
| `powercommforwarder_storagepolicy_tests` | 真实 v1→v2 数据保留及幂等、迁移失败回滚、未来版本/同名坏结构拒绝、NULL 非终态引用保护、策略字段范围、双 CAS 与大整数版本、保护修订和来源、预览无写入、清理与审计同事务回滚重试、实际库/WAL 诊断及持久队列排除 |
| `powercommforwarder_management_api_tests` | Python 进程场景：鉴权/健康、Host/Origin/分页、HTTP 边界、静态文件隔离、修订冲突、空/禁用工程、真实通道命令、失败应用恢复旧监听、回滚/重启审计、一次性事件票据、令牌权限、重复写进程和远程明文拒绝；配置元信息无正文、真实 IEC104 品质筛选、组合查询/稳定排序及坏参数；真实非零吞吐、快速读取不改变样本、Ready/禁用工程和应用/失败恢复/重启的指标身份 |
| `powercommforwarder_pointtableimport_tests` | CSV/TSV UTF-8、BOM/引号/逻辑记录、列映射与复用、ID/地址/绑定冲突、关系与字段保留、取消以及行/列/字段上限 |
| `powercommforwarder_xlsxpointtable_tests` | 有界ZIP/CRC/关系、工作表选择、实际行列、共享/内联文本、数值规范、公式/错误/日期拒绝及取消 |
| `powercommforwarder_point_import_api_tests` | 真实管理进程的检查/异步任务/分页/取消、鉴权与参数、完整预检、修订冲突、提交与持久来源、重启丢失任务及保留来源；XLSX 工作表/表头/来源及失败保护；不宣称超限大文件能力 |
| `powercommforwarder_forward_policy_api_tests` | 真实 IEC104 源/服务/目标的持久提交后 SIGKILL 恢复、Active 会话前不删除和逐值 FIFO、品质/范围过滤与死区、无观测不产生周期值、非法策略不覆盖运行配置及只读队列 API |
| `powercommforwarder_storage_api_tests` | 独立真实进程的鉴权/预览、双 CAS 与活动/未应用草稿保留、明确确认与未知键/整数边界、旧 v1 恢复与 future/迁移失败拒绝、实际维护/历史削减/保护修订、未确认 events/outbox 与水位保留、审计失败回滚后同 CAS 重试、真实 TCP GI 启动期间忙拒绝、超过 2^53 的策略版本 |
| `powercommforwarder_config_authority_tests` | 持久归属、停服迁移/纳管/解绑、代次与数据目录锁、旧配置清除及事件库隔离，详见后文增量 |
| `powercommforwarder_packaging_tests` | 临时目录及 Git 仓场景：包完整性/路径/链接、离线安装、备份/升级/回滚/失败恢复、中断恢复、健康探针；精确依赖提交缺源、工作区冒充旧锁、完整源码及软链接检查 |
| `powercommforwarder_iec104_acceptance` | 真实 IEC104 源/Forwarder/目标双通道 200 点、总召、品质、两端重连、强杀恢复和受控退出，详见后文 |

2026-09-26 本地记录：运行时 QtTest 31 passed，队列 QtTest 8 passed（均包含 init/cleanup），
管理 API 16 passed，交付工具 17 passed。Web 管理客户端 9 项、Sites Worker 4 项通过。
另以新服务进程的 28 条真实 HTTP/WebSocket 响应核对 JSON Schema，通过；这是一轮契约核验记录。
计数描述该次运行，不代替后续改动的重新验证。

## 环境与证据边界

- TLS 场景需要 Qt TLS 后端与 OpenSSL CLI；本仓示例来自
  `POWERCOMMSCADA_FORWARD_CONTRACT_DIR`。发布工作流拒绝 required C++ 用例跳过。
- Python 进程测试需要 Python 3.10+；打包测试注入假服务控制器，不会注册、启停真实 systemd 服务。
- Web 管理测试覆盖认证信封、修订前提、错误传播、分页/票据、指标精度和不以演示替代错误；通道、点定义和映射模型测试覆盖新增/复制、编辑/删除影响、引用约束、字段保留、修订与文本冲突和有界分页。浏览器视觉与交互记录
  另见 `docs/forward/prototype/docs/verification/视觉评审历史-2026-10-16.md`。Sites 测试只验证静态 Worker，不证明 C++ API。
- 回环、模拟设备和进程强杀覆盖特定故障路径。强杀恢复证明相应用例中已提交 SQLite 事件或转发记录恢复，不证明断电、
  所有输入零丢失、真实工业设备互操作或 7×24 稳定性。
- 本地队列测试不能作为 SCADA 持久接收或端到端续传证据；双方实际 TLS/MySQL 交接的独立记录见下方纳管增量。
- 自托管 CI 工作流已配置，远程 runner 执行和目标环境生产验收仍需独立记录。

## 首版 IEC104 完整链路

`powercommforwarder_iec104_acceptance` 使用服务端 CSV 预览入口生成 200 点，经过草稿、校验、应用后连接真实 IEC104 源和目标。验证 TI=1/TI=13、品质、IOA、分页实时值、总召、两端重连、强杀后有效版本恢复与受控退出。`FORWARDER_ACCEPTANCE_ROUNDS` 增加更新轮数，默认 5；`FORWARDER_ACCEPTANCE_DAEMON` 和 `FORWARDER_ACCEPTANCE_WEB` 指定待验收产物。

`docker_acceptance.py` 使用干净 Ubuntu 24 镜像对完整包重复此验收；测试专用 QtTest 库独立于服务运行包。Watchdog 测试另外以 Unix 通知套接字和 SIGSTOP/SIGCONT 验证真实进程心跳；CSV 测试覆盖引号/CRLF、重复 ID、错误类型、越界地址及不写入配置的预览语义，运行日志测试验证重启保留、诊断鉴权和不含 token。

`delivery_acceptance.py --package <包>` 使用真实打包进程和临时安装/数据目录验证升级、回滚及失败恢复。两个合成版本 ID 仅用于触发版本切换，运行文件不变；不调用 systemd。`docker_acceptance.py` 按轮数设置 QTEST_FUNCTION_TIMEOUT，避免 QtTest 默认五分钟上限终止长轮次测试；产品超时不随之改变。

## 纳管与 systemd 增量

运行时回归新增全工程替换、启动超时后恢复旧快照及激活期间失联；队列回归覆盖严格持久回执、旧会话和超前水位拒绝。`tests/forward/systemd_acceptance.py` 仅在 root 显式 `--run-systemd` 时注册独立临时服务，验证真实 Watchdog 和部署回滚后清理。

跨仓 `tests/acceptance/run_minimal_loop.py --events`（SCADA 仓库）使用真实临时 MySQL、生产浏览器流程和独立 Forwarder，覆盖 200 点/600 条 SOE、提交后回执丢失、注入持久化失败、进程强杀/恢复与实际 Application 持久确认。详见 [验收](../../docs/forward/acceptance/managed-systemd.md)。


## 持久配置归属回归（2026-09-27）

`powercommforwarder_config_authority_tests` 使用真实服务子进程覆盖本地已应用→纳管→误切回本地拒绝；纳管实际恢复 IEC104 监听并 SIGKILL 后保留归属；显式解绑后旧监听关闭直至重新校验应用；代次、owner/node/path、目录锁冲突；旧本地/纳管数据显式迁移；损坏/未知版本/超限/软链接/不安全权限拒绝。切换保留旧事件库并使用新库。`tests/forward/systemd_acceptance.py` 已适配新参数及以服务用户执行的离线迁移；本增量不宣称重跑真实 systemd、断电或现场迁移验收。


2026-10-03 Web 定义管理增量：通道模型 13 项、点定义模型 11 项覆盖完整 schema 6 字段范围、仅复制定义、精确引用删除、可达性预览与分页；`test:management` 同时执行管理客户端、映射、通道和点模型四个文件。浏览器实际创建/复制/编辑、生命周期与无效删除拒绝、IEC104 新派生点输出见 `docs/prototype/docs/verification/视觉评审历史-2026-10-16.md`。本次不新增后台 API 或 C++ 持久化能力。

## CSV/TSV 异步追加导入增量（2026-10-03）

新增独立解析 QtTest 与真实 API 进程套件，CTest 合计八套。Web `test:management` 增加导入模型测试，覆盖服务器列选择、通道范围、提交前提、晚响应与错误报告截断。任务进度表示真实字节/逻辑记录扫描，预检与运行应用仍分开。真实浏览器流程与回环 IEC104 应用证据见 `docs/prototype/docs/verification/视觉评审历史-2026-10-16.md`；此增量不代表 Excel、物理断电或长测验收。

本批最终记录：解析 QtTest 13 passed（11 业务 slots + init/cleanup），真实导入进程 11 项、Web 导入模型 12 项通过，完整 CTest 8/8（88.34 秒）。可加 `--validate-openapi` 执行实际响应 Schema 核验（可选依赖 jsonschema）；本轮 95 份响应、22 种接口/状态组合通过。四个终态淘汰有进程覆盖；没有专门等待完整 15 分钟 TTL 或人为延长四个同时活动任务。历史测试计数继续按各次运行保留。

## XLSX 工作表追加导入增量（2026-10-03）

新增QtCore/ZLIB真实ZIP QtTest，CTest合计九套。覆盖真实部件关系、工作表发现/选取、可调表头、稀疏物理行列、共享/内联/富文本、精确数字、日期样式拒绝、CRC与声明/实际展开限制、宏/外链/DTD、取消和10000非空行。嵌套/重复单元格值、公式绕过、无效样式/继承及推导行溢出已有明确回归；不使用Qt GUI或私有ZIP接口。

真实管理进程套件增加5个XLSX场景至16项，覆盖原归档身份、选表/表头来源跨重启、全或无、取消、修订和坏文件保护。最终源码linux-ci构建/CTest9/9通过，81.76秒；XLSX QtTest12、CSV QtTest13 passed（均含init/cleanup）、导入模型15项。150份真实响应、22个接口状态组合通过OpenAPI Schema核验。该次记录无失败/跳过，后续修改仍须重新验证。

浏览器到实际IEC104的独立短测和开发包内ZLIB闭包/XLSX读取证据见docs/verification/视觉评审历史-2026-10-16.md最新增量；包内探针和真实管理服务不依赖构建主机LD_LIBRARY_PATH。此记录不扩大正式协议矩阵、不代表已生成正式发布包、实际设备/物理断电或7×24验收。

## 规则策略、普通补发与存储维护增量（2026-10-03）

新增普通转发队列 QtTest、存储维护 QtTest、真实策略 API 和存储 API 四套，当前 CTest 登记十三套。
Framework/app 的独立回归覆盖四种发送模式、过滤输出点/品质/范围、死区、真实观测后的单调周期、
受理失败基线与重连边界；它们属于同级 Framework 测试，不计入本仓十三套。
Web 管理聚合新增规则策略/存储模型，覆盖缺省与扩展字段保留、非法策略、双修订精度、确认和冲突保留。

本轮独立存储 QtTest 15 passed（包含数据驱动坏结构三组及 init/cleanup）；
`storage_api_test.py --validate-openapi` 的九个真实进程场景通过，耗时 5.008 秒。
62 条实际 HTTP 响应、11 种 method/path/status 组合按 OpenAPI 3.1 / Draft 2020-12 核验，
包含 usage/preview/lastMaintenance 的严格嵌套字段、200、400、401、409 和注入审计失败的 503。
依赖 `jsonschema` 的契约模式可执行：

```sh
python3 tests/forward/storage_api_test.py --executable .build/linux/server/forward/powercomm-forwarderd --validate-openapi
```

`forward_policy_api_test.py` 三个真实 IEC104 进程场景已通过：确认三条请求先落盘而不提前排空，
SIGKILL 后相同 scope 恢复，目标进入 Active 后按 10/20/30 原顺序接收；
品质/范围/死区只提交三条符合条件的观测；周期策略无观测时不生成记录，非法策略保留原活动配置。
完成证据按端点实际返回值检查，此处 IEC104 Server 为 `localModelUpdated`，不据此宣称目标业务持久提交。

存储回归使用各自临时数据目录，保留真实未确认 SOE 的事件/水位及普通 outbox 记录，维护前后和重启后逐行核对。
迁移测试保留工程正文、SHA256 和修订元信息，失败回滚不覆盖旧库；不存在自动维护定时删除。
这些短测不代替物理断电、整机重启、目标设备 ABI/容量、长期稳定性、复杂后续版本迁移或新正式包验收。
本轮最终统一 `ctest --preset linux-ci --output-on-failure` 十三套全部通过，0 失败，93.40 秒。
普通转发队列 QtTest 9 passed（含 init/cleanup），套件 2.25 秒；存储 QtTest 15 passed，1.23 秒；
真实策略 API 三场景 2.62 秒，存储 API 九场景 4.69 秒，IEC104 双通道/200 点验收 47.41 秒。
同级 Framework 独立三套全部通过，总计 127.67 秒：`app_tests` 8.88 秒、`app_risk_tests` 2.73 秒、
`app_package_consumer` 116.06 秒；不计入 Forwarder 十三套。上述全套统计与此前 5.008 秒/62 响应的
独立 schema 模式是两次不同验证记录，后续修改仍须重新验证。

## IEC61850 MMS 本地接入验证（2026-10-03）

`iec61850resources_tests.cpp` / `powercommforwarder_iec61850resources_tests` 覆盖精确原件与SHA256、
严格Base64/文件名、2MiB原件/4MiB合计、private快照权限和生命周期，以及DTD/实体、XML节点/深度、
模板循环/深度/展开节点与叶子、16MiB字符串及DA XML子树复制预算、数组显式拒绝、双AP报告归属、
兼容类型/q-t建议和1000项目录截断。最终QtTest15 passed，无失败/跳过。

`iec61850_api_test.py` 使用自建真实Forwarder及公开Core MMS源，三个进程场景验证：
检查鉴权/非法字段/恶意XML/大小且不修改草稿、SCL原件随修订保存/重启/回滚与摘要篡改失败、
已应用Observe绑定Read的严格请求与404/409、202 requestId、Suspect/无sourceTime和实际完成日志。
合法SCL布尔别名1生成BRCB目录；schema模式检查实际inspect及commands响应：

```sh
python3 tests/forward/iec61850_api_test.py --executable .build/linux/server/forward/powercomm-forwarderd --validate-openapi
```

本轮该模式三个场景通过，1.237秒；它与最终CTest进程场景1.31秒是不同运行，未把其合并统计。

`iec61850_acceptance.cpp` / `powercommforwarder_iec61850_acceptance` 直接启动实际服务并使用独立
Core MMS/IEC104真实TCP端点；两个业务场景加init/cleanup：

- MMS URCB报告→IEC104：BOOLEAN/FLOAT32、Good→Bad+oldData、源时标在管理点值保留、
  线上单点SIQ与客户端解码均为0xc0；输出仅TI1/13，明确无CP56。单值Read为Suspect且无sourceTime。
  SCL随保存/预检/应用、服务重启和回滚保持；CO控制引用坏草稿422不改变活动版本/原监听。
- IEC104→MMS Server：真实TI30输入UTC/oldData与TI13测量，由外部MMS Client读取值/q/t；
  目标停用后outbox确实积压，SIGKILL与相同配置重启后重放排空，回读值及原UTC时标保持。
  完成证据LocalModelUpdated，不是远端业务持久确认。

`powercommforwarder_iec61850_fixture` 是测试专用MMS源/观察端：
`--mode source|observer --port N --scd PATH --seconds N`；源实际提交bool/FLOAT32/质量/UTC，
观察端实际启动URCB/GI并通过MMS读取值/q/t。最小SCD在 `tests/forward/data/iec61850_minimal.scd`。
浏览器记录见docs/verification/视觉评审历史-2026-10-16.md，仅本机独立IED模型两数据点，不连接厂商或现场IED。

该验收发现并修复共享Framework的两项品质问题：typed IEC61850枚举须转换为后端位掩码
（标准BER Invalid034000 / Reserved038000，decoder和enum保持），LEGACY同样识别raw invalid2；
IEC104输出Bad不能提前返回而丢失NT/SB/BL/OV。App新增独立golden完整ASDU与外部客户端回归，
SCL Parser的buffered/TrgOps/OptFields统一接受true/false/1/0。

最终 `cmake --build --preset linux-ci` 及 `ctest --preset linux-ci --output-on-failure`：
**16/16通过，0失败，103.41秒**；MMS真实链路5.64秒，资源0.32秒，IEC61850 API1.31秒，
原IEC104双通道200点47.28秒。首次失败的品质位序和标志丢失运行未计入通过结果。
Web build、Sites 1测试文件、management 7测试文件均通过。

共享Core另在既有Qt6.10 Release缓存验证：LIBIEC61850完整29/29（138.56秒）、LEGACY完整30/30（139.99秒），
均实际构建public_headers及安装package_consumer/SclData组件消费。每套另有4个未配置现场HOST/SCD/XLSX的可选用例跳过，
这些不计为现场验收；8组标准品质字节和8组SCL布尔别名均通过，LEGACY真实TCP品质回读通过。

范围是本地MMS数据路径。数组、Enum/Float64映射、GOOSE/SV、Control/Operate、61850 SOE投影与
Forward v1纳管SCL资源传输未补齐；纳管显式拒绝资源扩展。以上不等同厂商IED互操作、61850 TLS、
物理断电、整机重启、目标设备容量、168小时长测或新的干净源码正式发布包。

最终配套Framework `.build/build-default` 全构建后，App三套也全部通过，81.61秒：
App实际协议/品质回归9.05秒、risk2.73秒、真实安装包消费者69.81秒。
该三套不合并到Forwarder16套或Core两个后端的统计中。


## 高优先级收尾验证增量（2026-10-03）

当前新增三套：IEC61850原始SOE+带时标104实际TCP回归、SCADA MMS来源/能力协商回归、真实HTTP队列维护/配置恢复回归，CTest合计19套。
存储QtTest同时覆盖v2→v3迁移、默认关闭、调度单调时钟、忙跳过、重启等待完整间隔、有限批次共享额度、实际保留来源关系、自动审计失败回滚。
队列QtTest/API覆盖原文导出、大整数游标、水位CAS、活动/在途保护、坏队首隔离与原文容量、丢弃审计失败回滚、精确历史恢复、来源配置留存保护。

`forward_queue_maintenance_api_test.py --validate-openapi` 与 `storage_api_test.py --validate-openapi` 对当前真实响应验证本仓OpenAPI。
MMS SOE独立测试验证value/q/t原因联合、Boolean/float变化、标准品质原始位与UtcTime分数、派生输出排除、稳定事件ID重开、持久outbox之后TI30/36逐字节ASDU、时区和IV。
Core还修复嵌套DA/BDA变化触发继承，并分别做两个MMS后端与公共头/安装consumer回归；未配置现场HOST/SCD/XLSX的可选用例继续如实跳过。

`docker_acceptance.py --suite iec61850` 对完整交付包运行已有真实MMS双向套件。
`--duration-seconds 604800 --interval-ms 1000` 在同一进程做200点持续负载，保留每分钟 `SOAK_SAMPLE`、最大RSS、SQLite文件占用、实际吞吐与outbox。
配置时长与实际完成时长分别记录；失败/超时不报告168小时完成。只有成功实测超过168小时才会标记。
当前执行时长和最新测试结果见 [本轮验收](../../docs/forward/acceptance/high-priority-2026-10-03.md)，不把工具存在或短测当成长期验收。

交付工具最终60项包含隔离三仓冻结、真实SIGTERM取消及MMS完成证据。MMS容器以两条实际协议路径、退出码与零失败/零跳过摘要判断；IEC104持续运行另外严格要求指标、同PID、观测间隔和真实时长。共享Web包的peer依赖从Forwarder自身安装解析，干净构建不要求SCADA node_modules。
