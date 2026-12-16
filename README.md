# PowerCommSCADA

**中文** · [English](README.en.md)

**面向电力场景的变电站 SCADA 软件。** 从 IEC 104 / IEC 61850 MMS 采集、点表维护和转发配置，到站区监控、图形组态、告警、历史和授权控制，覆盖工程配置与运行两个阶段。

`C++17 / Qt 6` · `React` · `IEC 60870-5-104` · `IEC 61850 MMS` · `MySQL / SQLite`

[界面预览](#界面预览) · [工程亮点](#工程亮点) · [架构 Wiki](https://github.com/tiredwind2945/PowerCommScada/wiki) · [验证记录](#验证记录) · [本地预览与构建](#本地预览与构建)

## 界面预览

| 采集转发 · 实时点表 | 变电站辅控 · 站区总览 |
| --- | --- |
| [![科技蓝实时点表：采集通道、点值与数据质量](docs/images/product/forward-realtime.png)](docs/images/product/forward-realtime.png) | [![变电站鸟瞰：设备区域、楼层入口与告警摘要](docs/images/product/auxiliary-birdseye.png)](docs/images/product/auxiliary-birdseye.png) |
| 通过模拟 IEC 104 装置展示点值、质量与接收时间。 | 评审环境中按站区和楼层定位设备、查看状态。 |

[楼层平面图](docs/images/product/auxiliary-floor-plan.png) · [分系统总览](docs/images/product/auxiliary-overview.png) · [安全防卫位置视图](docs/images/product/auxiliary-security-monitoring.png)

## 三种业务，一套 Web

| 业务 | 典型工作流 | 存储 |
| --- | --- | --- |
| **采集转发** | 配置采集通道 → 维护点表 → 配置上送映射 → 查看实时数据和通信异常 | SQLite |
| **电力辅控** | 导入点表和 PDF 图纸 → 匹配设备并复核位置 → 在站区、楼层与子系统中监控设备和告警 | MySQL |
| **集控** | 配置采集 → 组态画面和接线图 → 发布 → 查看实时、告警、趋势、SOE 和报表 | MySQL |

安装时确定业务模式。采集转发、辅控和集控复用同一 React 应用外壳及点表维护组件；独立采集转发不承担 SCADA 业务告警和长期历史存储。

## 工程亮点

- **把采集和转发从中心业务中拆开。** Forward 独立采集与转发；SCADA Server 提供工程配置、授权、实时订阅、告警和留史。纳管通信采用双向 TLS，站端协议与运行编排复用 PowerCommFramework。
- **区分草稿、发布版本与节点实际运行版本。** 浏览器不直接访问设备或数据库。发布运行包按节点分配，运行状态需节点确认；点值保留来源、时标和品质，浏览器先读快照，再订阅增量。
- **把协议回执和设备反馈分开。** 中心的认证入口支持已配置目标的 IEC 104 遥控与遥调，在隔离环境验证了预置后执行和直控。直控省去协议预置，仍保留授权、独立审批和独立反馈；结果不明时按原命令核查，不自动重发。**辅控、集控的上级明文 IEC 104 仍只用于收数，不接收控制命令。**

```mermaid
flowchart LR
    Devices["设备 / IED"] -->|"IEC 104 / IEC 61850 MMS"| Forward["Forward：采集与转发"]
    Forward -->|"IEC 104 数据"| Master["上级系统"]
    Forward -->|"双向 TLS：点值与 SOE"| Center["SCADA Server"]
    Center -->|"双向 TLS：发布配置 / 已授权命令"| Forward
    Center <-->|"HTTP / WebSocket"| Web["React：三个业务工作区"]
    Center --- MySQL[("纳管业务：MySQL")]
```

[架构视图](docs/architecture/架构视图.md) · [模块文档](docs/README.md) · [控制闭环与边界](docs/forward/acceptance/managed-iec104-control-ingress.md)

## 验证记录

- **20 万点重启专项。** 在单台 Linux 主机、模拟 IEC 104 来源和独立 MySQL 环境中，逐点核对接收端实际收到的 20 万个地址及其值和品质。专项分别记录采齐输入、出口模型就绪、对端收齐三个时刻，也保留失败轮次及优化对照。这里的点数是该夹具的试验规模，不是现场容量承诺。[试验条件与原始证据](docs/verification/20万点IEC104重启与高密度月报-2026-12-02.md)
- **协议、发布和 UI 回归。** 仓库包含 IEC 104 / MMS 接入、发布与回退、授权控制、独立设备反馈和共享页面的测试与专项记录。现场验收、长稳和交付资格单独确认。[验收索引](docs/verification/README.md) · [测试入口](tests/README.md)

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
