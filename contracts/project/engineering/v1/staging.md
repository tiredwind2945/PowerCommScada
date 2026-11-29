# 集控候选暂存与差异分页 v1

候选不是草稿或生效配置，generationEligible恒false。仅当前拥有同条完整工程组态授权的检查任务创建者可以暂存该检查结果。仅接受iec104-input-v1检查完成、零问题且各文件complete的任务；当前资料/草稿双版本和摘要必须匹配。

- POST `/api/v1/engineering/staging/start?projectId=…`：schemaVersion:"1", projectId, inspectionId, taskId。稳定taskId同主体/检查幂等。
- GET `/api/v1/engineering/staging?projectId=…&taskId=…`：读取原任务。
- POST `/api/v1/engineering/staging/step|cancel|purge?projectId=…`：schemaVersion:"1", projectId, taskId, expectedTaskRowVersion。一步最多500个候选/现有点，候选写入与任务CAS/审计同事务。cancel终止推进；purge分批删除至多500行，保留任务凭证，状态purging期间不提供差异页，最终purged。原件/草稿不删除。
- GET `/api/v1/engineering/staging/page?projectId=…&taskId=…&expectedTaskRowVersion=…`：可选afterRow（正整数）、limit（1～100，默认50）、status（added/modified/unchanged/conflict/source_removed）、text（最多128字符，对点ID/点名字面包含）。返回task、rows、total（过滤后）、nextAfterRow或null。必须处于completed/cancelled，且当前输入基线未变化。逐页同一快照、版本及当前授权核验。

外层schemaVersion:"1"，任务/候选持久schemaVersion:1。任务包含工程、修订、主体、原检查ID、双版本、输入摘要、任务行版本、状态、文件/源行断点、现有点扫描游标、候选总数/状态计数与时间。每条候选保留稳定pointId、源编码、原文件/工作表/行、输入参数、设备/站点归属候选和当前点对照。点身份沿用生成来源映射；新点使用与组态相同的project+channel+sourceKey哈希算法，不使用文件行号或IOA充当身份。

差异基于本次冻结草稿。字段相同为unchanged；有可靠生成基线且只有来源变化为modified；人工变化保留并标记MANUAL_PRESERVED；双方变化、未托管对象碰撞、旧点被人工移除或通道/状态含义需要复核为conflict。原生成点本次未出现为source_removed，其他既有点保留unchanged。设备归属为候选，输出映射/全局既有绑定冲突及发布校验仍未授权。

每工程最多4个保留数据的任务、32个任务凭证；每任务最多200000行（10万候选+10万现有点），每行16KiB、任务16KiB。每次只解析一个原文件、收集最多500行；不依赖2000点整体快照。原件8MiB/单份2MiB及扫描预算保持。资料变化阻断推进/差异页；cancel/purge不依赖旧资料仍可读取。未知写回执先GET原号，不自动重发或换新ID。

数据库迁移49新增任务和候选表，FullBackup两个参与器保存证据；普通工程包/克隆不复制旧主体任务。恢复不自动推进、生成或激活。SQL实现只在Repository；MySQL 提供迁移，实测以验证记录为准。
