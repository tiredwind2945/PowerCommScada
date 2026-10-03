# 跨仓兼容矩阵与发布门禁

`matrix.json` 当前只登记 SCADA 0.1.0 / Forward 0.1.0 / Framework App 0.7.0、
内部协议 v1、模型 schema 6 的组合。**这是当前结构兼容范围，不是已发布版本或任意独立升级承诺。**
Forward 的 `packaging/dependencies.lock.json` 选择矩阵行并锁定五类内容摘要：

- `contracts/forward/v1/` 全部 JSON schema 与共用示例；
- `web/shared/communication-inputs/` 的包声明、执行代码与字段 schema；
- `web/shared/channel-ui/` 的包声明、React 组件、字段模型和 CSS（`sharedChannelUiVersion` / `sharedChannelUiSha256`）；
- `web/shared/point-ui/` 的包声明、React 组件、字段模型和 CSS（`sharedPointUiVersion` / `sharedPointUiSha256`）；
- `web/shared/binding-ui/` 的包声明、React 绑定列表 / 字段组件、字段模型和 CSS（`sharedBindingUiVersion` / `sharedBindingUiSha256`）。

`verify_compatibility.py` 检查实际两产品/App 版本、Framework 模型声明、发布消息协议/模型、
共享包版本和实际依赖目录、点表包对绑定包的精确 peer 版本以及上述摘要。旧的精确 Git 修订锁与干净源码要求仍由 Forward
发布门禁检查；新增矩阵不改写它们。当前工作区可通过结构检查，但未提交或未更新审核后的
修订锁仍不能作为正式发布包。发布还必须执行现有 C++ 共用示例/配置应用测试、Web 测试及
交付测试，摘要匹配不能替代运行互操作验证。

```sh
python3 contracts/compatibility/verify_compatibility.py \
  --forwarder-dir ../powercommforwarder --framework-dir ../powercommframework
python3 tests/contracts/test_compatibility.py
```

Forward 的依赖检查（现有手动发布 CI）和打包脚本均执行该工具；结果写入交付 manifest。
共享 Web 采用 npm 本地包，当前构建工作区须将 SCADA 与 Forward 按上述同级名称检出。
改用其他目录时，必须显式修改并审核 npm 的 `file:` 依赖与 lockfile，使其指向所选 SCADA
检出，不能只给 CMake 换一个路径后继续使用旧 Web 代码。

修改契约后先完成双方回归，再用 `--print-digests` 查看候选摘要，人工审查并更新 Forward
锁中的对应字段。新增不兼容版本须新增矩阵行/协议或包主版本，不能只替换摘要宣称兼容。
滚动升级和 N/N−1 矩阵尚未验收；当前采用配套版本发布与维护窗口升级。

Forward 新增持久配置归属登记后，旧部署须停机并执行显式归属迁移，再以正确 SCADA
权威 ID 启动；不能把没有登记文件当作无人管理。具体命令和失败恢复按 Forward 的架构与
部署说明执行。矩阵字段 `requiresExplicitAuthorityMigration` 记录这一升级前置，不会自动
迁移现场数据，也不将配置应用失败当作可安全回滚整个二进制/存储格式的证明。


本轮新增 `QueryConfigState` / `ConfigState` 仍在协议 v1 内，通过 `configStateQuery` 单独协商；
仅支持当前认证会话的只读版本证据核查，不向旧节点发送未声明的消息。新增两份 schema 的
摘要在严格 Codec 与真实 Forward 进程核查/版本不匹配只读会话回归通过后登记；这不改变
原有 Git 修订发布锁，也不扩展为任意旧版本兼容。完整发布验收仍按各项实测记录判断。
