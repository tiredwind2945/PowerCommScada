# 软件构建与场景部署

当前决定见 [ADR-0005](../docs/architecture/ADR-0005-统一产品构建与场景部署.md)：一个 PowerCommSCADA 产品版本，完整构建生成 Forward + SCADA Server，按转发、辅控、集控场景选择安装组件。首轮实现 Linux 新安装及显式启停；Windows 与 systemd 的实际安装和运行另行验证。当前两套 Web 保持过渡状态。

## 构建与交付入口

配置/构建/测试使用 `linux`，发布包先显式设置 Release：

```sh
cmake --preset linux -DCMAKE_BUILD_TYPE=Release
cmake --build --preset linux --parallel 2
ctest --preset linux --output-on-failure
python3 packaging/product/build_linux_package.py --build-dir .build/linux --output-dir .build/delivery-artifacts --development-evidence
```

新软件包为 PowerCommSCADA，完整发行归档包含 `Forward`、`Scada` 两组件；其 [manifest v2](../contracts/deployment/v2/README.md) 标明构建配置、文件归属、摘要与来源证据。打包器继续核对当前源码、Framework 来源和兼容矩阵，开发脏源码或 `development-migration` 锁不获得正式发布资格。当前外部 Framework App 0.8 与既有发布矩阵 App 0.7 / 精确锁不一致，上例显式使用 `--development-evidence`：只记录实际结构输入、摘要和不匹配原因，`compatibility.releaseCompatibilityVerified=false`，不宣称发布兼容，`releaseEligible=false`。不加此选项时沿原严格兼容检查拒绝；如果严格结构兼容检查本身成功，仍保留其 verified/true 结果，但显式开发选项依然使 `releaseEligible=false`。它与 `--release` 互斥；精确 Framework Git 修订属于正式发布的额外门禁。`--release` 的正式门禁不能靠修改标记绕过。

部署器为 `python3 packaging/product/deploy.py verify|plan|install|start|stop|status`，参数和完整步骤见 [产品交付说明](product/README.md)。`plan` 只读，`install` 只接受新安装；启动是独立操作。

| 场景 | 角色 | 安装组件 |
| --- | --- | --- |
| `forward` | `standalone` | `Forward`，独立本地管理 |
| `auxiliary` / `central` | `combined`（默认） | `Forward`、`Scada`，Forward 纳管 |
| `auxiliary` / `central` | `center` | `Scada` |
| `auxiliary` / `central` | `node` | `Forward`，纳管节点 |

配置、机密和业务数据保存在安装树外；安装记录只含 [配置引用与场景信息](../contracts/deployment/v1/README.md)。部署器不自动创建数据库、建表迁移、初始化管理员、签发证书、接管节点、发布工程、升级、回滚或转换场景。已有部署按其配置归属与维护流程处理。场景名称不构成集控容量、多节点补偿或高可用证据。

## 运行依赖与验证

完整构建需要 Qt 6.10、ZLIB、Qt HttpServer、OpenSSL 3.x Crypto 与外部 Framework。仅 Forward 安装保留专用 SQLite、鉴权、审计和有限队列，不要求 SCADA 业务数据库或 SCADA 业务可执行文件。SCADA 全实例捕获工具属于 `Scada`，运行包须显式纳入匹配 libcrypto 及许可材料，见[捕获工具](../docs/interfaces/实例快照捕获工具.md)。

`build-qmysql-plugin.ps1` 用本机 Qt 源码和 MySQL 客户端开发文件构建 ABI 匹配的 QMYSQL Release 插件，输出仅进入 `.build/`。实际驱动与客户端运行库部署须按平台验证，不依赖开发机全局 Qt 目录。Windows 的 `windows` 配置和 `windows-debug` / `windows-release` 构建规则同步，实际安装与运行仍待验收。

本轮证据统一登记在[验证记录](../docs/architecture/统一构建与场景部署验证记录-2026-10-23.md)。旧 [Forward 打包及验收](forward/README.md) 保留原包格式和执行语境，不当作新统一软件包已通过的证明。
