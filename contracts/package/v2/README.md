# 工程包 v2 契约

格式与模块版本分别表达兼容性，不因文件扩展名或源数据库名称宣称可恢复。完整实例清单见 [manifest.schema.json](manifest.schema.json)，认证容器见 [encrypted-capture.md](encrypted-capture.md)，私有暂存与准备服务见 [import-preparation.md](import-preparation.md)，持久任务及不可执行归档见 [job-lifecycle.md](job-lifecycle.md)。实例权限来自独立的[受保护部署 grant](../operations/v1/README.md)。

恢复计划的输出格式见 [recovery-plan.schema.json](recovery-plan.schema.json)，保守策略见 [recovery-plan.md](recovery-plan.md)。这是服务器内部领域服务生成的报告，不是客户端请求、审批对象、恢复 API 或可执行命令。结构与摘要通过仍不能授予权限；首版 `executionEligible`、`activationEligible` 必须为 `false`。

source v30/v31/v32 实例捕获分别完整声明 31/32/33 个参与器。v32 新增恢复 generation 的 header/chunk 档案；其[隔离合同](recovery-isolation.md)、[档案 schema](generation-archive.schema.json)与[输出 schema](isolation-response.schema.json)只描述 SQL 隔离，不表示待启用登记、实时安装或激活。当前生产目标为 schema 32；恢复计划输出保留 target 31 只为历史报告和纯 fixture，不能推断旧库实际可恢复。MySQL 验证不能替代 Kingbase/DM 实库或九种迁移组合验收。此目录中的其他实体文件保留其独立 `schemaVersion`，不能将统一目录版本解释为所有模块同版本。

2026-10-17：当前目标 schema34，仅扩展既有工程输入的PDF原件容量，无新增参与器；source33/34均为35项。捕获/认证记录预算扩展为192MiB。恢复隔离执行仍限制单条16MiB，超限显式拒绝；不能将大PDF捕获成功视为完整恢复成功。
