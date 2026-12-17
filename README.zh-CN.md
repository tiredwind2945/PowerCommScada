# PowerCommSCADA

[English](README.md) · **简体中文**

**面向电力场景的 SCADA 平台，从设备采集到运行监控。** 支持配置采集、维护点表、映射上送；同一套 Web 还可用于变电站辅控监控和集控画面组态。

**三种业务** · **IEC 104 + IEC 61850 MMS 采集** · **隔离环境验证 20 万点采集转发**

独立采集转发 · 变电站辅控 · 集中监控与控制

[业务模式](#业务模式) · [协议支持](#协议支持) · [点位规模](#点位规模与验证) · [界面展示](#界面展示) · [系统架构](#系统架构) · [架构 Wiki](https://github.com/tiredwind2945/PowerCommScada/wiki) · [项目导览](docs/PROJECT-GUIDE.zh-CN.md) · [预览与构建](#本地预览与构建)

## 变电站辅控实录

从站区鸟瞰点进二层 2.5D 楼层，再打开环境监控。下方是辅控测试实例的真实录屏片段，会直接循环播放。

![辅控实录动态预览：站区鸟瞰、二层 2.5D 楼层、环境监控](docs/demo/auxiliary-preview-full.webp)

[完整版录屏（61 秒 MP4）](https://raw.githubusercontent.com/tiredwind2945/PowerCommScada/main/docs/demo/powercommscada-auxiliary-walkthrough.mp4) · [演示章节](docs/demo/README.md)

## 独立采集转发实录

录自独立采集转发的 IEC 104 隔离回环环境。把采集点号 **1** 映射到上送点号 **101**，保存生效后，模拟遥信在实时点表里从 **0 变为 1**；独立上级接收端也核对到了同一次变位。

![独立采集转发实录：点位映射、保存生效和实时变位](docs/demo/forward-preview.webp)

[完整版与上级接收证据](docs/demo/iec104-loopback.md)

## 集控图形编辑器与接线图实录

在图形编辑器打开 10 kV 接线图，为 **101 QF** 断路器绑定遥信点，再到运行画面查看图元随模拟遥信从**分闸变为合闸**。

![集控实录：接线图组态、断路器绑点和模拟遥信变位](docs/demo/central-preview.webp)

录自实际网页，后台和数据为隔离测试，不下发现场命令。[集控组态说明](docs/modules/集控组态与报表.md)

## 业务模式

| 业务 | 用户能做什么 |
| --- | --- |
| **独立采集转发** | 配置采集通道、导入和维护点表、发布 IEC 104 转发映射，查看实时值、品质、通道状态和事件。使用本机 SQLite；提供有界 SOE 日志，不承担纳管业务的长期留史和报表。 |
| **变电站辅控** | 从站区、楼层和分系统查看设备。导入点表和 PDF 平面图，匹配设备与点位，查看状态、告警、趋势、事件和报表。 |
| **集控** | 配置多站采集，组态并发布监控画面和电气接线图，查看告警、趋势和报表。辅控与集控均可从认证入口对已配置的 IEC 104 目标执行授权遥控、遥调。 |

安装时选择业务模式。三种业务复用同一套 React 采集配置和转发配置页面；辅控与集控使用 MySQL，共用历史、报表及授权服务。

[![变电站辅控总览：站区、楼层入口与告警摘要](docs/images/product/auxiliary-birdseye.png)](docs/images/product/auxiliary-birdseye.png)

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
| 独立采集转发 | **20 万采集点 + 20 万条映射** | 隔离 Linux 环境用 40 条模拟 IEC 104 通道，每通道 5,000 点，接一个 IEC 104 出口。独立接收端核对重启及一路模拟断线恢复后的地址、值和品质。另有多通道导入及突发背压试验。[首值与重连](docs/verification/独立转发20万点首值恢复-2026-12-17.md) · [点表导入](docs/verification/多通道20万点表导入与重导-2026-12-17.md) · [变化率与背压](docs/verification/独立转发突发过载隔离与保序-2026-12-17.md) |
| 辅控 / 集控快捷建工程 | **4 万 / 10 万行** | 对应快捷建工程的点表行数预算，不是持续吞吐。集控另有 [10 万点 IEC 104 专项试验记录](docs/verification/集控十万点统一104出口与告警SOE联合故障验证-2026-11-04.md)。 |
| 辅控 / 集控留史 | **每工程 5 万个选定留史点** | 每点可以写入多条历史样本。已在隔离 MySQL 中验证选点、写入、清理与报表读取；这不是样本写入速率或保留期限。[留史专项](docs/verification/辅控集控5万留史点-2026-12-17.md) · [保留与报表](docs/verification/留史保留和报表联合验证-2026-12-17.md) |
| IEC 104 命令配置 | **每工程 2,048 个命令点 / 8,192 条转发映射** | 是配置档位，不是并发命令数，也不代表已取得现场操作授权。[专项验证](docs/verification/控制点2048档容量-2026-12-17.md) |

以上是配置上限或隔离试验结果，不等于现场验收，也不是每秒 20 万次变化的吞吐承诺。

## 界面展示

点击图片看大图。截图来自演示、评审或隔离测试环境。

| 独立采集转发 · 实时点表 | 辅控 · 楼层平面图 | 集控 · 电气接线图 |
| --- | --- | --- |
| [![实时点表：采集通道、点值和品质](docs/images/product/forward-realtime.png)](docs/images/product/forward-realtime.png) | [![辅控楼层平面图上的监控设备](docs/images/product/auxiliary-floor-plan.png)](docs/images/product/auxiliary-floor-plan.png) | [![集控运行页渲染 10 kV 接线图模板](docs/images/product/central-single-line.png)](docs/images/product/central-single-line.png) |

[打开完整界面图册](docs/images/product/GALLERY.zh-CN.md)：公共点位维护、转发配置、辅控分系统、集控告警与报表。

## 从建工程到投运

**按通道导入并校验点表 → 维护点位和转发映射 → 发布 → 核实运行版本与实收点值。** 辅控增加设备匹配和 PDF 楼层定位；集控增加 HMI 组态和接线图发布。

下图用一个母线电压点串起这条流程。

[![点位全流程：点表导入、来源绑定、发布后用于实时显示、转发和纳管留史](docs/images/architecture/point-flow.zh-CN.webp)](docs/images/architecture/point-flow.zh-CN.svg)

- **运行查看：** 查看实时值、品质、通道诊断、日志和带时标事件；辅控和集控还支持告警、历史趋势和 Excel 报表。
- **工程运维：** 版本化发布、原操作回执、配置与实例备份、Linux 原地更新。协议回执、设备反馈、事件补传分别核查。
- **继续阅读：** [完整项目导览](docs/PROJECT-GUIDE.zh-CN.md) · [模块说明](docs/README.md) · [版本化接口](contracts/README.md) · [Linux 部署](packaging/product/ONE-CLICK.md)。

## 系统架构

Forward 独立负责采集和上送；纳管模式下，Forward 与 SCADA Server 通过双向 TLS 连接。SCADA Server 管理工程版本、授权与留史，React 通过 HTTP 和 WebSocket 访问服务，不直连设备或数据库。配置发布后，仍需目标节点确认实际生效。

[![系统架构：共享 React Web、独立和纳管服务、Forward 节点](docs/images/architecture/architecture.zh-CN.webp)](docs/images/architecture/architecture.zh-CN.svg)

### 网络链路与通信边界

独立模式用 Unix 套接字做本机进程间通信；纳管模式由 Forward 主动向中心建立双向 TLS。浏览器通过 HTTP 和 WebSocket 访问，启用 Web TLS 时对应 HTTPS 和 WSS。纳管模式的上级明文 IEC 104 只上送数据，不接受下令。

[![网络链路：独立模式的 Unix 套接字、纳管双向 TLS 与现场数据方向](docs/images/architecture/network.zh-CN.webp)](docs/images/architecture/network.zh-CN.svg)

**技术栈：** C++17、Qt 6、PowerCommFramework、React、MySQL、SQLite。
[架构 Wiki](https://github.com/tiredwind2945/PowerCommScada/wiki) · [验证索引](docs/verification/README.md) · [测试入口](tests/README.md)

## 本地预览与构建

只想浏览界面，可启动独立开发预览。它不代表现场设备连接或控制授权：

```sh
npm --prefix web ci
npm --prefix web run dev:preview
```

原生构建需要 CMake 3.22+、C++17、Qt 6.10+、ZLIB、OpenSSL 3.x Crypto 和匹配的 PowerCommFramework。Web 依赖要求 Node.js 20.19+（20.x）或 22.12+。

```sh
cmake --preset linux
cmake --build --preset linux
ctest --preset linux
```

Framework 源码默认从同级目录查找，也可指定 `POWERCOMMFRAMEWORK_SOURCE_DIR`。本机原生 IEC 104 控制构建可设 `POWERCOMMSCADA_REQUIRE_NATIVE_104_BRIDGE=ON` 检查 SDK 接口；开发构建依赖和正式发布锁是不同的验收范围。[依赖锁](packaging/dependencies/README.md) · [安装与维护](packaging/product/ONE-CLICK.md)

> 统一安装器适用于新实例，会清空指定实例目录。已有实例请按运维文档执行备份和原地更新。

---

**作品集方向：工业软件、SCADA、边缘采集与实时数据系统。** [GitHub 主页](https://github.com/tiredwind2945)
