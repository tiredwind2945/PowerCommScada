# 软件构建与场景部署

新实例统一在 Linux 安装时确定业务。一个完整软件包包含 SCADA Server 与 Forward；单文件安装器和完整包内的 `install/bin/install.py` 使用同一安装流程。 [安装确定业务](../docs/architecture/ADR-0012-安装确定业务与全量重装.md) · [部署 v5](../contracts/deployment/v5/README.md)

## 目录与一键入口

产品打包实现位于 `packaging`，统一安装入口位于 `install/bin`。日常开发包使用以下命令。

```sh
./packaging/package-linux-dev.sh
```

脚本在 `.build/linux-package` 配置 Release 并构建完整产品，输出 `.build/delivery-artifacts/powercommscada-linux-dev.tar.gz`；再次执行替换该文件，不保留单独校验文件。它不运行测试、不安装、不启动，不修改 `.build/linux` 的开发配置；打包器内部完整性和运行依赖检查仍执行。开发包始终 `releaseEligible=false`。可从任意工作目录用脚本绝对路径调用，详见 `--help`。

| 路径 | 职责 |
| --- | --- |
| `product/` | 统一包、固定业务安装、启停、探针与服务模板 |
| `common/` | 无部署副作用的来源核验、发布门禁、Linux 依赖收集 |
| `dependencies/` | 精确依赖锁与严格验证；锁值不因目录迁移改变 |
| `source/` | 产品/Framework 源码候选导出与冻结，不批准发布 |
| `legacy/forward-v1/` | 旧 v1 包维护及回归，不被现行打包器依赖 |

[开发启动工具](../tools/dev/README.md) 位于 `tools/dev`；[审计维护](../tools/ops/AUDIT_RETENTION.md) 位于 `tools/ops`；迁移和实例捕获 CLI 源码位于 `server/tools`，安装后仍为 `bin/` 下原可执行文件名。软件包与实例/工程备份各自版本化。

## 构建与交付入口

配置/构建/测试使用 `linux`，发布包先显式设置 Release：

```sh
cmake --preset linux -DCMAKE_BUILD_TYPE=Release
cmake --build --preset linux --parallel 2
ctest --preset linux --output-on-failure
python3 packaging/product/build_linux_package.py --build-dir .build/linux --output-dir .build/delivery-artifacts --development-evidence
```

新软件包为 PowerCommSCADA，完整发行归档包含 `Forward`、`Scada` 两组件；其 [manifest v2](../contracts/deployment/v2/README.md) 标明构建配置、文件归属、摘要与来源证据。打包器继续核对当前源码、Framework 来源和兼容矩阵，开发脏源码或 `development-migration` 锁不获得正式发布资格。早期开发环境曾出现 Framework 与矩阵版本不匹配；上例显式使用 `--development-evidence`：只记录实际结构输入、摘要和不匹配原因，`compatibility.releaseCompatibilityVerified=false`，不宣称发布兼容，`releaseEligible=false`。不加此选项时沿原严格兼容检查拒绝；如果严格结构兼容检查本身成功，仍保留其 verified/true 结果，但显式开发选项依然使 `releaseEligible=false`。它与 `--release` 互斥；精确 Framework Git 修订属于正式发布的额外门禁。`--release` 的正式门禁不能靠修改标记绕过。

新安装使用 `install/bin/install.py --business forward|auxiliary|central`，或把相同参数传给单文件安装器。部署记录使用 v5，配置、机密和业务数据保存在程序目录之外。已有记录继续用于服务维护。 [安装说明](product/ONE-CLICK.md) · [产品运维](product/README.md)

## 运行依赖与验证

完整构建需要 Qt 6.10、ZLIB、Boost 1.83+ 头文件、OpenSSL 3.x SSL 和 Crypto 与外部 Framework。普通采集转发使用本机 SQLite；辅控和集控使用安装器准备的实例专属 MySQL。SCADA 全实例捕获工具属于 `Scada`，运行包须显式纳入匹配 libcrypto 及许可材料，见[捕获工具](../docs/interfaces/实例快照捕获工具.md)。

`tools/dev/build-qmysql-plugin.ps1` 用本机 Qt 源码和 MySQL 客户端开发文件构建 ABI 匹配的 QMYSQL Release 插件，输出仅进入 `.build/`。实际驱动与客户端运行库部署须按平台验证，不依赖开发机全局 Qt 目录。Windows 的 `windows` 配置和 `windows-debug` / `windows-release` 构建规则同步，实际安装与运行仍待验收。

本轮证据统一登记在[验证记录](../docs/verification/统一构建与场景部署验证记录-2026-10-23.md)。旧 [Forward 打包及验收](legacy/forward-v1/README.md) 保留原包格式和执行语境，不当作新统一软件包已通过的证明。
