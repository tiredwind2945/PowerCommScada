# MySQL adapter

当前已实现：

- MySQL 8 方言的绑定参数占位符和白名单标识符引用；
- QMYSQL 插件可用性检查；
- 只读连接探针，读取服务器版本、字符集、排序规则和事务隔离级别；
- 从 Qt 驱动报告预处理、事务、批量和 LOB 能力；其余能力保持 false，等待真实语义测试提升。
- 迁移计划与执行骨架：连续版本/摘要校验、数据库命名锁、升级前备份门禁、版本表和逐步审计；MySQL DDL 不伪装成可事务回滚。
- Project 元数据 Repository：稳定 ID、UTF-8 名称、UTC 时间、重复冲突和 `rowVersion` 乐观并发。

本机 MySQL Server 8.0.46 安装包含头文件和 `libmysql`，但 Qt 6.10.3 官方套件没有预装 QMYSQL。可在工作区构建 Release 插件：

```powershell
./packaging/build-qmysql-plugin.ps1 `
  -QtRoot 'C:\Qt\6.10.3\msvc2022_64' `
  -MySqlRoot 'C:\Program Files\MySQL\MySQL Server 8.0'

$env:POWERCOMMSCADA_QT_SQL_PLUGIN_PATH = "$PWD\.build\qsqlmysql-install\plugins"
$env:MYSQL_ROOT = 'C:\Program Files\MySQL\MySQL Server 8.0'
cmake --preset windows-msvc-qt6
cmake --build --preset windows-msvc-qt6-release
```

实库探针只从环境变量读取测试账号，不把口令写入仓库、CMake cache 或命令行：

```powershell
Copy-Item config/mysql-test.example.ps1 config/local/mysql-test.ps1
# 仅在被 .gitignore 排除的本地副本中填写测试库、最小权限账号和口令。
. ./config/local/mysql-test.ps1
ctest --test-dir .build/windows-msvc-qt6 -C Release `
  -R powercommscada_integration_mysql_probe --output-on-failure
```

默认只读探测。只有把本地配置中的 `POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION` 明确改成 `1`，测试才会在专用空库创建迁移版本/审计表并验证命名锁；严禁对生产库启用。

未设置账号时测试明确跳过。本机专用 MySQL 8.0.46 测试库已通过逻辑版本 1 迁移和 Project Repository 语义测试；其他 Repository、迁移故障与容量仍未验证，因此不构成完整 MySQL 支持声明。
