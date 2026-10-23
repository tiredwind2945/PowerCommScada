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

以下为当前统一构建命令；Windows 实际复验仍需另行登记，旧本机实库结果保持原环境语境。

本机 MySQL Server 8.0.46 安装包含头文件和 `libmysql`，但 Qt 6.10.3 官方套件没有预装 QMYSQL。可在工作区构建 Release 插件：

```powershell
./packaging/build-qmysql-plugin.ps1 `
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
