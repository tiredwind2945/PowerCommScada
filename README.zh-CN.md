# PowerCommSCADA

[English](README.md) · **简体中文**

面向电力系统的 SCADA 平台，覆盖 IEC 104 / IEC 61850 MMS 采集、上送转发、变电站辅控和集控组态。隔离测试已核对 **20 万采集点和 20 万条转发映射**。

[看演示](#产品演示) · [本地预览](#本地预览与构建) · [系统架构](#系统架构) · [项目导览](docs/PROJECT-GUIDE.zh-CN.md)

## 业务模式

| 业务 | 主要用途 |
| --- | --- |
| **独立采集转发** | 导入点表、配置通道与映射，查看实时值、品质、通道状态及 SOE。[实录](#独立采集转发实录) |
| **变电站辅控** | 在站区和楼层图定位设备，查看分系统状态、告警、趋势和报表。[实录](#变电站辅控实录) |
| **集控** | 管理多站采集，组态并发布监控画面和电气接线图，查看告警、趋势和报表。[实录](#集控图形编辑器与接线图实录) |

安装时选择业务。三种业务共用采集和转发配置页面；独立模式使用 SQLite 和有界 SOE 日志，辅控与集控使用 MySQL，共用留史、报表和授权服务。

## 协议支持

| 方向 | 支持范围 |
| --- | --- |
| **设备侧采集** | 三种业务均支持 IEC 60870-5-104 和 IEC 61850 MMS；MMS 支持报告订阅和轮询。 |
| **上级转发** | IEC 60870-5-104，支持 **IEC 61850 MMS 采集 → IEC 104 转发**。独立采集转发已验证单点、双点、遥测和累计量的映射。不支持原生 IEC 61850 转发。 |
| **其他输出** | 纳管转发接口另支持只读 Modbus TCP Server 与 UDP Sender 映射。EV8000 参考格式的辅控巡视链路已有隔离联调记录，实际对端兼容性需单独确认。[转发接口](docs/interfaces/中心转发配置接口.md) · [辅控巡视接口](docs/interfaces/辅控单点巡视接口.md) |
| **遥控与遥调** | 支持已配置的 IEC 104 单命令与短浮点设点；预置后执行与直控均做过隔离验证。辅控和集控从认证应用发起控制，上级明文 IEC 104 接口只转发数据，不接收控制命令。[控制边界与验证](docs/forward/acceptance/managed-iec104-control-ingress.md) |

## 点位规模与验证

| 范围 | 规模 | 数字代表什么 |
| --- | ---: | --- |
| 独立采集转发 | **20 万采集点 + 20 万条映射** | 隔离 IEC 104 验证：40 路 × 5,000 点、1 路上送，独立接收端核对重启和断线恢复。[首值与重连](docs/verification/独立转发20万点首值恢复-2026-12-17.md) · [点表导入](docs/verification/多通道20万点表导入与重导-2026-12-17.md) · [变化率与背压](docs/verification/独立转发突发过载隔离与保序-2026-12-17.md) |
| 辅控 / 集控快捷建工程 | **4 万 / 10 万行** | 快捷建工程的点表预算。集控另有 [10 万点 IEC 104 专项试验记录](docs/verification/集控十万点统一104出口与告警SOE联合故障验证-2026-11-04.md)。 |
| 辅控 / 集控留史 | **每工程 5 万个选定留史点** | 每点可记录多条样本。隔离 MySQL 验证：[留史专项](docs/verification/辅控集控5万留史点-2026-12-17.md) · [保留与报表](docs/verification/留史保留和报表联合验证-2026-12-17.md) |
| IEC 104 命令配置 | **每工程 2,048 个命令点 / 8,192 条转发映射** | 是配置档位，不是并发命令数，也不代表已取得现场操作授权。[专项验证](docs/verification/控制点2048档容量-2026-12-17.md) |

以上是配置预算或隔离试验结果，不代表现场验收、持续吞吐或留史期限。

## 产品演示

三段均为实际界面录屏，直接在页面循环播放。测试环境不代表现场运行。

### 独立采集转发实录

把采集点号 **1** 映射到上送点号 **101**，保存生效后，模拟遥信从 **0 变为 1**。独立的 IEC 104 接收端也核对到了这次变位。

![独立采集转发实录：点位映射、保存生效和实时变位](docs/demo/forward-preview.webp)

[完整版与上级接收证据](docs/demo/iec104-loopback.md)

### 变电站辅控实录

从站区鸟瞰进入二层 **2.5D 楼层视图**，再打开环境监控，展示如何从全站定位到设备。

![辅控实录动态预览：站区鸟瞰、二层 2.5D 楼层、环境监控](docs/demo/auxiliary-preview-full.webp)

[完整版录屏（61 秒 MP4）](https://raw.githubusercontent.com/tiredwind2945/PowerCommScada/main/docs/demo/powercommscada-auxiliary-walkthrough.mp4) · [演示章节](docs/demo/README.md)

### 集控图形编辑器与接线图实录

在图形编辑器为 10 kV 接线图上的 **101 QF** 绑定遥信点，再到运行画面看图元随模拟遥信从**分闸变为合闸**。未下发现场命令。

![集控实录：接线图组态、断路器绑点和模拟遥信变位](docs/demo/central-preview.webp)

[集控组态说明](docs/modules/集控组态与报表.md)

### 界面展示

[查看完整界面图册](docs/images/product/GALLERY.zh-CN.md)，包括点位维护、转发配置、辅控分系统、集控告警与报表。

## 系统架构

Forward 独立负责采集和上送；纳管模式下，Forward 与 SCADA Server 通过双向 TLS 连接。SCADA Server 管理工程版本、授权与留史，React 通过 HTTP 和 WebSocket 访问服务，不直连设备或数据库。配置发布后，仍需目标节点确认实际生效。

[![系统架构：共享 React Web、独立和纳管服务、Forward 节点](docs/images/architecture/architecture.zh-CN.webp)](docs/images/architecture/architecture.zh-CN.svg)

**技术栈：** C++17、Qt 6、[Boost.Asio 和 Boost.Beast](docs/architecture/ADR-0013-Web网络传输与调度.md)、PowerCommFramework、React、MySQL、SQLite。

[架构 Wiki](https://github.com/tiredwind2945/PowerCommScada/wiki) · [验证索引](docs/verification/README.md) · [测试入口](tests/README.md)

### 网络链路与通信边界

独立模式用 Unix 套接字做本机进程间通信；纳管模式由 Forward 主动向中心建立双向 TLS。浏览器通过 HTTP 和 WebSocket 访问，启用 Web TLS 时对应 HTTPS 和 WSS。纳管模式的上级明文 IEC 104 只上送数据，不接受下令。

[查看网络链路图](docs/images/architecture/network.zh-CN.svg)

### 从建工程到投运

**按通道导入并校验点表 → 维护点位和转发映射 → 发布 → 核实运行版本与实收点值。** 辅控增加设备匹配和 PDF 楼层定位；集控增加 HMI 组态和接线图发布。

[查看点位流程图](docs/images/architecture/point-flow.zh-CN.svg)

- **运行查看：** 查看实时值、品质、通道诊断、日志和带时标事件；辅控和集控还支持告警、历史趋势和 Excel 报表。
- **工程运维：** 版本化发布、原操作回执、配置与实例备份、Linux 原地更新。协议回执、设备反馈、事件补传分别核查。
- **继续阅读：** [完整项目导览](docs/PROJECT-GUIDE.zh-CN.md) · [模块说明](docs/README.md) · [版本化接口](contracts/README.md) · [Linux 部署](packaging/product/ONE-CLICK.md)。

## 本地预览与构建

### 无设备预览

只想浏览界面，可启动独立开发预览。它不代表现场设备连接或控制授权：

```sh
npm --prefix web ci
npm --prefix web run dev:preview
```

### 原生构建

原生构建需要 CMake 3.22+、C++17、Qt 6.10+、Boost 1.83+ 开发头文件、ZLIB、OpenSSL 3.x SSL 与 Crypto 以及匹配的 PowerCommFramework。Web 依赖要求 Node.js 20.19+（20.x）或 22.12+。

Boost 可由系统开发包提供，也可在配置时指定 `-DBoost_ROOT=/path/to/boost`。构建时无需下载 Boost，部署机无需额外安装 Boost。默认测试构建还需 Qt Test、HttpServer 和 WebSockets。

```sh
cmake --preset linux
cmake --build --preset linux
ctest --preset linux
```

Framework 源码默认从同级目录查找，也可指定 `POWERCOMMFRAMEWORK_SOURCE_DIR`。本机原生 IEC 104 控制构建可设 `POWERCOMMSCADA_REQUIRE_NATIVE_104_BRIDGE=ON` 检查 SDK 接口；开发构建依赖和正式发布锁是不同的验收范围。[依赖锁](packaging/dependencies/README.md) · [安装与维护](packaging/product/ONE-CLICK.md)

> 统一安装器适用于新实例，会清空指定实例目录。已有实例请按运维文档执行备份和原地更新。

---

**作品集方向：工业软件、SCADA、边缘采集与实时数据系统。** [GitHub 主页](https://github.com/tiredwind2945)
