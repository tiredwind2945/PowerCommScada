# 单仓产品与 Framework 兼容矩阵

`matrix.json` 当前登记统一产品 0.1.0（SCADA 与 Forward 服务共用版本）/ Framework App 0.7.0、
内部协议 v1、模型 schema 6 的组合。这是结构兼容范围，不是正式发布版本或独立升级承诺。

本仓 `packaging/dependencies/dependencies.lock.json` 选择矩阵行并锁定五类内容摘要：

- `contracts/forward/v1/` 全部 JSON schema 与共用示例；
- `web/shared/communication-inputs/` 包声明、执行代码与字段 schema；
- `web/shared/channel-ui/` 包声明、React 组件、字段模型与 CSS；
- `web/shared/point-ui/` 包声明、React 组件、字段模型与 CSS；
- `web/shared/binding-ui/` 包声明、React 组件、字段模型与 CSS。

`verify_compatibility.py` 检查统一产品/App 版本、Framework 模型声明、发布消息协议/模型、
共享包版本、`web/package.json` 的本仓 `file:shared/…` 路径、精确 peer 版本及上述摘要。
Forward 本地管理契约独立保存在 `contracts/forward/management/v1/`；它与纳管协议不互相替代。

```sh
python3 contracts/compatibility/verify_compatibility.py --framework-dir ../powercommframework
python3 tests/contracts/test_compatibility.py
```

打包和依赖验证使用同一检查器，结果写入交付 manifest。不再需要 Forward 独立仓库或第二个
SCADA Git 修订锁。Framework 仍为独立依赖，正式发布要求其精确修订、干净产品/Framework 源码、
产品 HEAD 中完整的契约/共享包/服务输入、Release 构建以及运行依赖验证。

当前锁为 `releaseBaseline=development-migration`，只登记本次迁移输入，不能作为正式发布基线。
私有冻结候选标为 `development-candidate`，同样不能通过正式发布门禁。须完成配套回归、评审及
正式锁更新后才可设置 `reviewed`；修改标记本身不构成验收。

修改契约后先完成两服务回归，再用 `--print-digests` 查看候选摘要并审核更新锁。新增不兼容版本
须新增矩阵行/协议或包主版本，不能只替换摘要宣称兼容。滚动升级和 N/N−1 仍待验收，当前采用
配套版本发布和维护窗口升级。摘要匹配不替代 C++、Web、交付和真实链路测试。

2026-10-13 补齐此前工程工作台 `compact/advancedOnly` 组件与两份告警恢复锚点
schema 的开发摘要。逐提交核对输入后，两产品回归、正式工程浏览器流程及真实
锚点持久化均通过；详见[能力修复记录](../../docs/verification/SCADA恢复能力协商修复与验证记录.md)。
这里只同步现有兼容扩展输入，`releaseBaseline=development-migration` 和矩阵版本
不变。`test_compatibility.py` 使用重算摘要的临时夹具；仓库实际锁是否匹配须另行
运行上面的真实 `verify_compatibility.py --framework-dir ...`，不能由夹具测试代替。

`requiresExplicitAuthorityMigration` 保留旧部署的显式持久配置归属迁移前置：停机、备份后按
[Forward 配置归属维护](../../docs/forward/configuration-authority.md)执行，不自动迁移现场数据。
`QueryConfigState` / `ConfigState` 仍通过 `configStateQuery` 协商，只提供当前认证会话的只读证据。

## 2026-10-23 统一构建与开发证据

[ADR-0005](../../docs/architecture/ADR-0005-统一产品构建与场景部署.md) 不更改矩阵行、内部协议、工程格式或精确 Framework 发布锁。新软件包 v2 从同一根产品版本构建两个服务；场景和安装角色由 deployment 契约表达，不新增辅控/集控兼容分叉。

当前开发 Framework App 0.8 与既有 App 0.7 发布行/摘要不一致。默认打包仍通过此处严格检查器拒绝不匹配。仅显式 `--development-evidence` 允许在基础模型/协议声明、共享包本仓路径与peer关系仍合法时，记录实际 `observed`、`currentInputDigests` 和经裁剪的 `strictFailure`；仅发生可报告差异时输出 `status=development-evidence`、`releaseCompatibilityVerified=false`；如果原严格检查成功，保留真实的 verified/true 结果。但只要显式采用开发选项，`releaseEligible=false`。此模式与 `--release` 互斥，不放宽原检查器、不更新精确锁，也不宣称当前差异输入已获得正式兼容或发布资格。默认严格检查核对声明与摘要，精确 Framework Git 修订属于正式发布的额外门禁。

2026-10-23：累计量输入新增 `scada-0.1-forward-0.1-app-0.9-model6` 开发行，声明 Core1.5/App0.9，检查器复核显式 Core 版本。原 App0.7 行保留历史含义；当前选择和共享点表/绑定组件摘要已同步。源构建拒绝 Core<1.5 或 App<0.9，安装包至少要求 App0.9。该锁继续是 development-migration，原 frameworkRevision 不冒充本次尚未提交的外部工作树；正式冻结仍须新精确修订、干净输入及发布门禁。只读输入与暂缓范围见[累计量契约](../forward/v1/iec104-counter.md)。

2026-10-24：辅控计算派生输出开发组合新增 `scada-0.1-forward-0.1-app-0.10-external-input1-model6`，要求Core1.5/App0.10的外部输入API v1；源与安装包均拒绝旧App。本轮外部源码仍为未提交开发工作树，锁的frameworkRevision保留来源，不伪造已提交发布基线。旧App0.9行保留旧证据。

2026-11-01：`forwardingStateV1` 为通道状态的可选有界运行统计扩展；`configEmptyStateV1` 为首次启用失败的可靠空配置证明。均须显式协商，旧节点继续报告未知；不依赖旧节点解释新枚举。空证明只终结原失败任务，不触发激活。见 [接口说明](../../docs/interfaces/采集转发运行状态与空配置核查.md)。
