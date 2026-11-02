# Forward 单仓迁移验证记录

日期：2026-10-11。决定与边界见 [ADR-0003](../architecture/ADR-0003-单仓模块化与Forward迁移.md)。本记录验证源码归并、模块依赖与现有能力回归，不将迁移视为新的现场、容量或完整 SCADA 业务验收。

用户随后确认只保留 `FORWARD` 转发版和 `SCADA` 完整两服务两种产品；初迁曾实测的 `SCADA_SERVER` / `linux-scada-server` / `windows-scada-server` 第三预设已移除。完整 SCADA 通过 `Forward` / `Scada` 安装组件分机部署。下文首轮第三预设、测试计数和依赖图描述保留当时证据，不作为现行命令或收敛后回归结果；本次收敛的实测见末节。

## 来源与迁移范围

- Forward 来源：`powercommforwarder` 的 `01fb0ae142f85e3eac4d5ee7e2173e758a7418f4`。迁入服务、管理 Web、OpenAPI/schema、专项测试、交付脚本及文档；不迁构建产物、数据库、密钥或 `node_modules`。
- Framework 开发验证：`bb2a37ada500439c87c26f0f1df5dd12d4d8f4e1`，继续外部版本化链接，不复制协议栈。
- 发布锁仍为原 Framework `954a6ed50f6c85c591efa8ffce0fb07985d24f72`，迁入锁标记 `development-migration`。本轮工作区验证不是已审核的正式发布冻结。
- 旧 Forward 仓的 README/AGENTS 已加入停止维护和新入口说明，历史代码及提交保留，远程状态未修改。活跃构建、集成测试和打包不再依赖旧产品仓。

Forward 拆为八个库目标及独立组合根；管理配置的 SQL、连接及事务抽入专用 Repository。SCADA 和 Forward 共用一套外部 Framework 解析入口。Web 保留原页面、行为和独立凭据入口，四个共享包改用本仓 `web/shared`；本轮没有合并两个应用的登录外壳。

## 本机环境

Ubuntu 24.04 / Linux x86_64，GCC 13.3.0，CMake 3.28.3，Ninja，Qt 6.10.0 `gcc_64`，Node.js 22.23.3；真实数据库为 MySQL 8.0.46，浏览器为 Google Chrome 155.0.8059.39。所有协议设备由本机 IEC104/MMS 模拟器提供，不连接现场设备。实库运行器自行创建并停止临时 MySQL 实例，未改写已有业务数据库。

## 产品构建、目标依赖与安装

迁移首轮曾为三种 profile 分别使用独立构建目录；实际配置均传入 `-DQt6_ROOT=/home/epacs/Qt/6.10.0/gcc_64`。以下是当时构建与测试记录，第三预设现已按用户决定移除。

| 预设 | 构建结果 | 验证范围 |
| --- | --- | --- |
| `linux-forward` | 全量构建成功 | Forward 及专项测试、生产 Web；24/24 CTest 通过 |
| `linux-scada` | 全量构建成功 | 两服务及测试；85 个 CTest 条目中 82 Passed、3 Skipped、0 Failed |
| `linux-scada-server`（历史，现已移除） | `powercommscada-server` 目标构建成功 | 服务启动参数帮助、实际依赖图；未执行此 profile 的全量 CTest |

复现转发版：

```sh
export QT_ROOT=/path/to/Qt/6.10.0/gcc_64
cmake --preset linux-forward
cmake --build --preset linux-forward --parallel 4
ctest --preset linux-forward --parallel 3 --output-on-failure
```

现行完整组合将上述 preset 改为 `linux-scada`，该构建包含两进程并默认启用 Framework/app 模型校验器。分机部署使用完整构建的 `Forward` / `Scada` 安装组件，不再使用已移除的仅中心服务预设。

首轮 `tests/contracts/test_product_profiles.py` 检查 CMake File API 的真实目标和传递依赖：Forward profile 没有 SCADA 业务目标，Forward 库/可执行目标的依赖闭包没有 SCADA 业务模块，完整组合包含两服务，当时第三种中心 profile 不含 Forward。未知 profile 在依赖发现前拒绝配置。当时三种实际构建目录均通过该检查；第三种已移除后的两产品回归结果不改写为这次检查证据。

在临时目录分别执行完整组合的 `cmake --install --component Forward` 与 `--component Scada`：Forward 安装包含 daemon、runtime probe 和生产 Web，没有 SCADA daemon 或 Framework 库开发目录；Scada 安装包含中心 daemon 与示例配置，没有 Forward daemon 或 Forward Web。该检查验证组件隔离，不代替部署包的运行库收集与实际部署验收。

## 回归结果

Forward 24 项 CTest 覆盖已有运行装配、IEC104/MMS 模拟协议、持久队列、配置归属、本地管理 API、点表/资源导入、存储维护及 Web 管理/Sites 检查，并包含兼容和产品依赖图检查。新增管理仓储测试覆盖审计失败时完整事务回滚、应用完成/重启中断/归属代次变化，以及批量导入原子性。`application`、`api`、`runtime`、`app` 已检查无 SQL 或数据库句柄。

完整组合的普通 CTest 未设置实库专用变量，因此 `minimal_loop`、`managed_iec61850`、`mysql_probe` 三个条目按设计跳过；部分 QtTest 数据库场景也有内部环境跳过，不能将 CTest Passed 理解为已运行全部实库分支。下面两次专门运行另行提供实库与进程证据。

兼容检查的 20 项 Python 测试和交付脚本的 62 项 Python 测试通过。交付回归中修复了模拟器接收 SIGTERM 时可能重复输出待处理一条报文的测试工具竞态，并增加取消场景回归；该改动只涉及验收工具。迁入 Web 的锁定依赖安装、生产构建、8 个管理测试文件和 Sites 检查通过。Linux 启动脚本语法、安装隔离及差异空白检查通过。

### IEC104、浏览器与 MySQL

```sh
python3 tests/tools/run_minimal_loop.py \
  --build-dir .build/linux-scada \
  --browser /usr/bin/google-chrome --events --reconcile
```

运行退出码 0，覆盖：

- MySQL 迁移、Project/Identity/Authorization/Session、HTTP 登录/退出/改密，点表分页与类型、禁用引用、通道删除和引用保护。
- Event inbox 持久重试、身份冲突、序号缺口、事务回滚、重开和备份记录往返；200 点、600 条 SOE 的 TLS 失联与进程重启交接场景通过。
- 真实浏览器登录 → 草稿/通道/点位 → 授权激活 → 独立 Forward → HTTP/WebSocket 当前值 → MySQL 历史及检查点 → 替换/失败回退 → 重启和撤权。
- SCADA 提交失败 → `actual_unknown` → 两进程重启 → 经授权的节点配置证明 → 持久完成；没有自动重发激活。
- 5 个保留原始来源的事件历史样本，无重复实时历史；生产 Application 持久接收 7 条唯一 SOE，Forward 待确认队列清空。

### IEC61850/MMS 与 MySQL

```sh
python3 tests/tools/run_managed_iec61850.py \
  --scada-build-dir .build/linux-scada \
  --responses .build/linux-scada/mms-responses.json
```

运行退出码 0，52 个 HTTP 响应检查通过：HTTP 草稿/模型/SCL → 授权发布 → 双向认证 TLS → MMS 当前值 → MySQL 原始 SOE/`locallyPersisted` → 两服务重启和重放。重启前持久接收 7 条输入。Forward 程序和 MMS 模拟器均从本仓同一构建目录取用，SCD 夹具位于 `tests/forward/data`，无旧产品仓运行依赖。

## 保持的边界与待验证范围

SCADA 与 Forward 仍为独立进程；配置权威、显式接管、跨重启归属和默认关闭的控制路径继续保留。队列、线格式、CLI 和管理 API 沿原兼容语义迁入，`received` / `locallyPersisted` / `targetCommitted` 不因合仓改变含义。只转发部署不需要 SCADA 业务数据库。

本次没有实际运行 Windows/MSVC 新预设、systemd 或 Docker 部署，也没有生成新的正式发布包、操作现场设备、验收国产数据库、物理断电、长稳/容量或 HA。对应历史实测见 [Forward 专项资料](../forward/README.md)，不能替代本轮覆盖。完整 SCADA 业务、D2/D3/D4 与现场互操作仍按各自验收门槛推进。

## 两种产品收敛回归（2026-10-11）

按用户确认删除仅后端的第三预设，根 CMake 只接受 `FORWARD` / `SCADA`。Linux/Windows 的第三种配置、构建和测试预设、启动脚本候选路径及集成测试的仅后端备用装配已删除。完整 SCADA 总是构建本仓 Forward，两进程和 `Forward` / `Scada` 安装组件继续保留。

在上述本机 Qt 6.10.0 环境，`linux-forward` 和 `linux-scada` 均重新配置、增量构建成功。实际 CMake 缓存的 profile 候选只有 `SCADA;FORWARD`；产品依赖回归检查两种实际目标图，并验证旧 `SCADA_SERVER` 和未知值均在配置阶段被拒绝。

```sh
ctest --preset linux-forward \
  -R '^(powercomm_product_profiles|powercommscada_contract_compatibility|powercommforwarder_runtime_tests|powercommforwarder_packaging_tests)$' \
  --parallel 2 --output-on-failure
ctest --preset linux-scada \
  -R '^(powercomm_product_profiles|powercommscada_contract_compatibility|powercommscada_integration_forward_process_publication)$' \
  --parallel 2 --output-on-failure
```

结果：转发版定向 4/4 CTest 通过（9.31 秒），完整 SCADA 定向 3/3 通过（5.39 秒），无失败或跳过。Forward 运行测试内 37 个 QtTest 场景通过，交付测试内 62 个 Python 测试通过，兼容检查内 20 个 Python 测试通过；进程发布测试继续调用本仓 Forward。启动脚本语法与差异空白检查通过，现行文档已同步两种产品。

本次仅重跑受产品组合与装配改动影响的检查；前述 24/24、82 Passed / 3 Skipped 和真实 MySQL/Chrome/MMS 闭环属于初迁时证据，本次没有重跑这些完整套件或扩展现场与部署验收范围。
