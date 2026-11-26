# PowerCommSCADA

当前普通安装入口为 `install/bin/install.py`：安装时确定业务并完成数据库初始化，重新安装会提示并删除指定实例目录的全部旧数据。日常登录只认证；使用方法见[安装说明](packaging/product/ONE-CLICK.md)及[ADR-0012](docs/architecture/ADR-0012-安装确定业务与全量重装.md)。

采集转发、电力辅控和集控共用的模块化产品仓库。C++17 / Qt6 服务端统一构建 **Forward + SCADA Server** 两个独立进程，平台提供唯一 Web 管理入口；协议与采集编排复用外部 `PowerCommFramework`。

转发、辅控、集控均默认 `combined`，也可按 `center` / `node` 分机部署。平台持有正式工程和发布权威，Forward 保存已应用运行子集；草稿、已发布版本与节点实际版本分别呈现。见 [ADR-0009](docs/architecture/ADR-0009-统一管理入口与纳管采集部署.md)。

## 构建与测试

需要 Qt 6.10、ZLIB、OpenSSL 3.x Crypto 和匹配的外部 Framework。`QT_ROOT` 指向本机 Qt 套件；依赖版本和校验入口见 [packaging](packaging/README.md)。

```sh
cmake --preset linux
cmake --build --preset linux
ctest --preset linux
```

Linux 默认 Debug，输出 `.build/linux`；发布构建显式使用 Release。Windows 配置预设为 `windows`，构建/测试预设为 `windows-debug`、`windows-release`，输出 `.build/windows`。当前可用环境与待验边界以专项验证记录为准。

```sh
npm --prefix web ci
npm --prefix web test
npm --prefix web run build
npm --prefix web run verify:build
```

正式 Web 手动构建输出 `web/dist/scada`；CMake 输出 `.build/linux/web/scada` 并嵌入服务。开发预览独立，详见 [Web 说明](web/README.md)。

## 交付与本地工具

唯一交付目录为 [packaging](packaging/README.md)。Linux 开发包入口：

```sh
./packaging/package-linux-dev.sh
```

输出 `.build/delivery-artifacts/powercommscada-linux-dev.tar.gz`。开发包不是正式发布验收；安装、升级和恢复使用同目录下的产品交付工具。开发启动和页面预览归 [tools/dev](tools/dev/README.md)，本机维护归 [tools/ops](tools/ops/README.md)，原生 CLI 源码归 `server/tools`。

三业务备份恢复当前按最小范围冻结：提供限定环境的维护备份、待启用恢复核查和启用前回退，不提供恢复副本的业务启用。见[最小操作说明](docs/interfaces/普通ZIP备份恢复最小操作说明.md)。

## 目录职责

| 目录 | 内容 |
| --- | --- |
| `server` | 服务端领域模块、应用装配、Forward 与原生 CLI |
| `web/app`、`web/hosts` | 唯一外壳及平台宿主装配 |
| `web/workspaces` | 工程、监控和维护流程组合 |
| `web/features`、`web/shared` | 业务能力及基础共享组件 |
| `web/dev` | 工程评审、原型与独立预览，排除于正式产物 |
| `contracts` | 跨端版本化契约、schema、共享识别规则 |
| `config` | 脱敏示例配置 |
| `tests` | 单元、契约、集成、E2E、验收 runner 和测试支撑 |
| `tools` | 开发辅助与运维工具 |
| `packaging` | 唯一打包、安装、升级及部署检查入口 |
| `docs/architecture` | 当前架构、职责和 ADR |
| `docs/plans` | 实施计划、范围与验收追溯 |
| `docs/verification` | 按轮次保留的实现、评审和验证证据 |

Repository 接口归所属领域，公共数据库边界和适配实现见 [持久化说明](server/persistence/README.md)。完整目录规则与协作约定见 [AGENTS.md](AGENTS.md)，本轮变化见[目录收敛记录](docs/verification/项目目录职责收敛-2026-11-02.md)。

## 设计与验证依据

- [需求基线](docs/PowerCommSCADA_需求设计_完整合订版_v1.0.md)：内容版本 v1.1，保留原文件名。
- [架构视图](docs/architecture/架构视图.md)与 [ADR 索引](docs/architecture/README.md)。
- [实施评审与计划](docs/plans/实施评审与计划.md)：当前范围、顺序与待决策事项。
- [文档导航](docs/README.md)、[测试入口](tests/README.md)与[验证记录](docs/verification/README.md)。

控制默认关闭；导入只生成待确认工程，激活另行授权。真实设备、真实数据库、Windows、systemd、容量和长稳各自以对应实测记录为准，目录整理与 Linux 构建通过不提升产品成熟度声明。旧概览中的阶段记录保留于[历史快照](docs/verification/项目概览历史-2026-11-02.md)。
