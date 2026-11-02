# Forward 模块与迁移资料

2026-10-11 起，Forward 的产品源码统一在 PowerCommSCADA 本仓维护。旧 `powercommforwarder` 不再作为后续开发或构建依赖；迁移来源为提交 `01fb0ae142f85e3eac4d5ee7e2173e758a7418f4`。本轮本机开发验证的 Framework HEAD 为 `bb2a37ada500439c87c26f0f1df5dd12d4d8f4e1`；release lock 仍保留原 `954a6ed50f6c85c591efa8ffce0fb07985d24f72`，`releaseBaseline=development-migration`，不能将本机验证称为新发布冻结。决定与约束见 [ADR-0003](../architecture/ADR-0003-单仓模块化与Forward迁移.md)。

本目录收纳专项需求、维护流程及旧仓验收记录。验收文件的原提交、包摘要、计数、日期和环境保持历史语境；其中原三仓锁与 `linux-ci` 命令描述原执行过程，不能当作当前单仓的复现命令或本轮验收结论。

## 当前源码路径

| 旧 Forward 路径 | 本仓路径 |
| --- | --- |
| `src/` | `server/forward/` |
| `api/` | `contracts/forward/management/v1/` |
| `web/` | `web/forward/` |
| `tests/` | `tests/forward/` |
| `packaging/` | 现行 `packaging/product/`；旧包维护 `packaging/legacy/forward-v1/` |
| `ARCHITECTURE.md` | `docs/forward/ARCHITECTURE.md` |
| `docs/` | `docs/forward/` |

Forward 的 `integration/scada` 是节点侧适配；`server/integration/forward` 是中心 SCADA 侧适配。两者通过本仓 `contracts/forward/v1` 通信，仍是独立进程，不共享运行对象、数据库连接或采集来源。`PowerCommFramework/core`、`app` 和 `foundation` 继续从外部版本化链接，不复制其源码。

迁入后按 storage、configuration_repository、configuration、runtime、scada_protocol、scada、application、transport 拆编译目标。管理 SQL、连接和事务收敛在 `server/forward/infrastructure/repositories`，ManagementService 与自动维护用例只依赖领域返回值和仓储操作；迁移不是所有 C++ 文件的逐字复制承诺。CLI、存储格式和线格式仍保留既有兼容边界。

## 统一构建，独立转发部署

当前按 [ADR-0005](../architecture/ADR-0005-统一产品构建与场景部署.md) 统一构建两个独立服务，不再提供转发专属产品预设。

```sh
export QT_ROOT=/path/to/Qt/6.10/gcc_64
cmake --preset linux
cmake --build --preset linux --parallel 2
ctest --preset linux --output-on-failure
```

Windows 配置为 `windows`，构建/测试为 `windows-debug` 或 `windows-release`；本轮 Windows 实际验证待登记。转发现场选择 `forward/standalone`，只安装 Forward 组件；辅控/集控 `node` 同样只安装 Forward，但使用纳管配置。两者不是新的编译产品，也不能靠改场景字段自动切换现有配置归属。Forward 目标的传递依赖排除 SCADA 告警、历史、画面、用户等业务模块，仅转发运行无需 SCADA 业务数据库；SQLite、管理鉴权、归属审计和有界队列继续保留。

新的软件交付入口见 [统一打包部署](../../packaging/README.md) 和 [部署契约](../../contracts/deployment/v1/README.md)。旧两 profile 与预设已移除，不保留别名；迁移验收文档中的原命令和计数保持历史语境。

管理端在 `web/forward/` 执行 `npm ci`、`npm run build`、`npm run test:management` 和 `npm run test:sites`；后者在构建后执行。输出为 `web/forward/dist/client/`，共享包从本仓 `web/shared/` 引用；见 [Web 说明](../../web/forward/README.md)。当前交付流程见 [统一打包说明](../../packaging/README.md)，旧 Forward 专项流程保留在 [历史打包说明](../../packaging/legacy/forward-v1/README.md)，专项测试见 [测试说明](../../tests/forward/README.md)。本次源码迁移保留 CLI、数据库和契约格式，不自动迁移或启动现场部署。

底层 API/协议回归入口为 [tools/dev/start-forward.sh](../../tools/dev/start-forward.sh)，默认只启动 Forward，不提供本地管理页面，无需创建或连接 MySQL；产品部署统一从 `packaging/product/deploy.py` 进入；SCADA 与 Forward 的 CMake 安装组件分别选择对应服务产物。当前实际执行结果见 [单仓迁移验证记录](../architecture/Forward单仓迁移验证记录.md)，文档中列出预设不构成全部目标平台已验证。

## 文档入口

- [服务架构及既有能力边界](ARCHITECTURE.md)
- [独立 Forward 与 Web 专项需求](PowerCommForwarder需求设计文档.md)
- [配置归属维护](configuration-authority.md)：本地/纳管模式、停服接管、显式迁移与解绑
- [独立 IEC104 首版验收](acceptance/standalone-iec104.md)
- [SCADA 纳管与 systemd 验收](acceptance/managed-systemd.md)
- [原干净源码发布验收](acceptance/clean-release.md)
- [高优先级收尾验收](acceptance/high-priority-2026-10-03.md)
- [需求审核历史](prototype/requirements-audit.md) 与 [浏览器设计 QA 历史](prototype/design-qa.md)

现行产品基线仍是 [SCADA 需求](../PowerCommSCADA_需求设计_完整合订版_v1.0.md)。专项文档中的目录/分仓描述按迁移路径表与 ADR-0003 阅读；历史图仅作存档。真实设备、现场数据库、物理断电、目标硬件容量、168 小时长稳和生产发布仍需各自的实测证据。

2026-10-18 增量：内部新增[协议控制持久执行日志](../interfaces/Forward协议控制持久执行日志.md)，使用独立 SQLite 文件且尚未装配启动/配置/API；不改变现有模拟控制日志，也不开放协议控制。

2026-10-18 增量：新增[内部协议控制执行器](../interfaces/Forward协议控制执行器.md)，仅可显式注入授权后启动；尚未在产品 CLI/API/TLS 配置装配。

协议控制可在授权隔离环境通过 `--control-protocol-journal` 显式装配，默认不开放，与模拟日志分离；中心需对应开关及当前授权。完整说明和验证限制见[协议控制显式启用](../interfaces/协议控制显式启用.md)。

2026-10-21 纳管只读观测：支持经协商的[中心限时通道状态探测](../interfaces/采集通道当前状态观测.md)，读取原Framework/app统计，旧中心不发送新响应。不新增采集、业务数据库或控制授权；实际验证范围见对应实现记录。
