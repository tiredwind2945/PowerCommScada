# MySQL adapter

当前已实现：

- MySQL 8 方言的绑定参数占位符和白名单标识符引用；
- QMYSQL 插件可用性检查；
- 只读连接探针，读取服务器版本、字符集、排序规则和事务隔离级别；
- 从 Qt 驱动报告预处理、事务、批量和 LOB 能力；其余能力保持 false，等待真实语义测试提升。
- 迁移计划与执行骨架：连续版本/摘要校验、数据库命名锁、升级前备份门禁、版本表和逐步审计；MySQL DDL 不伪装成可事务回滚。
- Project 元数据 Repository：稳定 ID、UTF-8 名称、UTC 时间、重复冲突和 `rowVersion` 乐观并发。
- Identity 用户/密码凭据 Repository：用户名 NFKC/大小写折叠唯一、用户与摘要同事务创建、UTC 时间、冲突回滚和按规范化用户名读取。仓储不执行密码校验，也不保存 pepper 值。
- Authorization Repository：角色与程序权限字典校验、主体角色范围绑定、绑定与用户 `authzVersion` 同事务递增，以及单查询一致授权快照。系统主体只保留模型和表字段，专用仓储未交付前拒绝创建。
- Session Repository：只接收令牌 SHA-256 摘要，保存空闲/绝对期限和签发时 `authzVersion`，以 `rowVersion` 保护活动续期，并支持幂等单会话撤销和按用户批量撤销。会话不参与工程包或完整备份恢复。

## 追加写入与历史清理的并发约定

原始观测与历史样本仓储首次追加前，在所属线程的自动提交连接上探测实例保护行。只在缺行时幂等插入。随后每个写事务都重新锁定保护行，校验记录内容及行版本。事务内若发现缺行或损坏，回滚并拒绝确认。

| 操作 | 保护行锁 | 后续约束 |
| --- | --- | --- |
| 已建流的原始观测追加 | 共享 | 校验保留基线，再独占流头，按原始字节比对重放前缀 |
| 从序号 1 开始的观测批次 | 排他 | 首次建流与首次批次重放均直接申请排他锁 |
| 物理与计算历史追加 | 共享 | 保留边界在事务内稳定。不可变样本由主键防重，写入竞争或死锁经成功回滚后最多重试一次，重新检查边界及完整样本 |
| 计算历史屏障、准入、退役、普通水位推进 | 共享 | 独占生产者行后核对运行代次，按序更新 |
| 计算历史首次声明、代次切换、故障和停止封存 | 排他 | 保留对清理保护范围和生产者生命周期的独占控制 |
| 保留策略调整、清理 | 排他 | 等待正在追加的事务结束 |

保护行锁一直持有到提交或回滚，单个事务不得从共享锁升为排他锁。提交结果未知时关闭原连接，通过新连接核查原操作。

计算历史线程只在内存队列和持久队列均为空、没有待对账写入、没有本地故障且未停止时尝试合并水位事务。准入下限由所属线程先行设置，随后到达的样本必须大于或等于该时间。事务内重新核验运行代次、状态、队列条数、字节数、退役序号和实际待处理行。发现积压则回滚并走原有排空流程。确认空闲后，在同一事务中校验回执、删除早于下限的回执并同步更新 `minimumAcceptedAt` 与 `protectedFrom`。诊断字段 `idleAdvanceMicros` 记录该调用耗时。

若历史样本重试后再次遇到 MySQL 1062，仓储仍返回可重试错误，上层保留原批次。只有读到同一主键下不同的样本字节时，才返回永久冲突 `HISTORY_SAMPLE_CONFLICT`。历史写入和计算历史元数据查询将空闲会话超时 4031 与连接中断 2006、2013、2055 同样处理，重新连接后可重试。

设置 `QT_LOGGING_RULES=powercommscada.recovery.inboxTiming.debug=true` 可观察 `guard_wait_us`、`guard_hold_us` 和观测流的 `stream_wait_us`、`stream_hold_us`。等待时间包含客户端到 MySQL 的往返及查询执行时间。持锁时间从锁定查询返回计至事务结束，多个阶段可能重叠。使用 `tests/acceptance/run_recovery_observations_mysql.py` 的完整模式，在专用临时库中检查并发追加、同键重放、清理互斥和保护行损坏。

## 构建与实库探针

以下为当前统一构建命令；Windows 实际复验仍需另行登记，旧本机实库结果保持原环境语境。

本机 MySQL Server 8.0.46 安装包含头文件和 `libmysql`，但 Qt 6.10.3 官方套件没有预装 QMYSQL。可在工作区构建 Release 插件：

```powershell
./tools/dev/build-qmysql-plugin.ps1 `
  -QtRoot 'C:\Qt\6.10.3\msvc2022_64' `
  -MySqlRoot 'C:\Program Files\MySQL\MySQL Server 8.0'

$env:POWERCOMMSCADA_QT_SQL_PLUGIN_PATH = "$PWD\.build\qsqlmysql-install\plugins"
$env:MYSQL_ROOT = 'C:\Program Files\MySQL\MySQL Server 8.0'
cmake --preset windows
cmake --build --preset windows-release
```

实库探针只从环境变量读取测试账号，不把口令写入仓库、CMake cache 或命令行：

```powershell
Copy-Item config/mysql-test.example.ps1 config/local/mysql-test.ps1
# 仅在被 .gitignore 排除的本地副本中填写测试库、最小权限账号和口令。
. ./config/local/mysql-test.ps1
ctest --test-dir .build/windows -C Release `
  -R powercommscada_integration_mysql_probe --output-on-failure
```

默认只读探测。只有把本地配置中的 `POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION` 明确改成 `1`，测试才会在专用空库创建迁移版本/审计表并验证命名锁；严禁对生产库启用。

未设置账号时测试明确跳过；测试账号允许显式空密码。本机专用 MySQL 8.0.46 测试库已通过逻辑版本 1/2/3/4 首次与重复迁移、Project/Identity/Authorization/Session Repository 语义测试，包括同一绑定动作与范围不得跨绑定拼接、会话摘要查询/并发续期/撤销，以及真实 PBKDF2+pepper 校验到唯一工作区会话落库的内部认证编排；迁移故障、HTTP 认证和容量仍未验证，因此不构成完整 MySQL 支持声明。
