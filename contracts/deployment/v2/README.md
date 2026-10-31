# 统一软件交付清单 v2

2026-10-23，见 [ADR-0005](../../../docs/architecture/ADR-0005-统一产品构建与场景部署.md)。[manifest.schema.json](manifest.schema.json) 描述可部署软件文件，不是 `contracts/package` 下的工程或备份清单，不改变 Forward 协议、数据库 schema 或工程格式。

清单固定 `schemaVersion=2`、`product=PowerCommSCADA`，含统一 `productVersion`、安全 `packageId`、`build.layoutVersion=2`（唯一平台 Web；历史 layout 1 仅可核验） 与实际构建 `configuration`。完整发行归档的 `components` 必须恰为 `Forward`、`Scada`；按角色安装后的清单可仅含所选组件，并记录 `sourceManifestSha256`。Schema 同时允许发行与选定清单，二者的组件闭包由各自读取入口继续检查。

`requiredFiles` 按组件列出不可省略的相对文件路径。`files` 为每个常规文件登记 SHA-256、字节数、可执行位及一个或两个组件归属。读取者还须核对：清单组件与 `requiredFiles` 键一致；必需文件存在且属于对应组件；文件至少属于一个已声明组件；实际文件集合与清单一致（清单文件自身除外）；摘要、长度和权限匹配。共享文件安装一次，文件归属不得因角色筛选被伪造。仅有合法 schema 不表示运行依赖或软件来源可信。

路径禁止绝对路径、盘符、反斜杠、空段、`.` / `..` 段和控制字符；解包与安装仍须拒绝链接、非普通文件、越界及冲突目标。组件裁剪按文件归属完成，不按菜单隐藏或目录命名完成。

`sources`、`compatibility`、`releaseEligible` 以及实际适用的 `releaseBaseline`、平台、构建时间、运行探针和依赖清单保留交付证据。`forwarderVersion`、`scadaVersion` 及旧 Web/API 元数据可继续记录；它们不产生第二产品版本。内部协议/App/共享包仍由现有兼容检查器核验。`releaseEligible=true` 仅由显式 `--release`、Release 配置及全部正式门禁成功后生成；普通开发打包即使来源干净且结构匹配也保持 false。开发脏源码或开发锁不因统一包装获得正式发布资格。显式 `--development-evidence` 先执行原严格结构兼容检查，成功时保留 `compatibility.status=verified`、`releaseCompatibilityVerified=true`；只有出现可报告的矩阵/版本/摘要差异时，才在模型/协议/共享路径等基础结构仍合法的前提下记录实际输入与不匹配原因，标记 `status=development-evidence`、`releaseCompatibilityVerified=false`。只要使用该开发选项，`releaseEligible=false`，不能与 `--release` 同用。默认严格路径核验原矩阵、声明版本、schema与输入摘要；精确 Framework Git 修订、干净源码与已评审基线另由正式发布门禁核验。

旧 Forward 软件包 manifest v1 保留原历史格式；新统一部署入口拒绝把它当 v2 安装。工程包 manifest v1/v2 与此处软件清单的版本数字没有兼容关系。

来源证据的每个仓库对象须含 40 位 Git `revision`、布尔 `dirty` 和 64 位 `workingDiffSha256`。读取器拒绝重复 JSON 键、非对象清单、非有限数及控制字符路径。Forward/Scada 专属可执行文件、各自服务模板和 Forward Web 不得伪装为共享文件；共享运行库仍按实际依赖闭包登记。

2026-10-31：新安装/计划使用 [deployment.schema.json](deployment.schema.json) 与 [plan.schema.json](plan.schema.json)，详见[统一管理部署](统一管理部署.md)。layout 2 清单禁止 `web/` 本地页面，平台资源由 SCADA 内嵌；安装拒绝旧 layout 1，原记录不自动转换。
