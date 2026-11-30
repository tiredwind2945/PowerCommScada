# 安装时确定业务的全新安装

2026-11-25 起，普通安装入口为仓库或完整解包目录内的 `install/bin/install.py`。单文件 `.pyz` 交付调用同一安装流程。安装时明确采集转发、辅控或集控；日常登录仅验证账号，不选择或切换业务。

**每次执行安装器都会先提示，然后清空 `--directory` 指定的整个实例目录，包括旧程序、工程、SQLite、专属 MySQL、账号、凭据和失败状态。没有保留、备份、迁移、升级或兼容旧工程的选项。** 停止旧进程只为安全删除文件；不读取旧工程并转换成新工程。需要另一种业务时重新安装，得到新的实例 ID、数据库和凭据。

## 使用

Linux，Python 3.10+；辅控和集控需本机已经安装 `mysqld` 和 `mysql`，完整包携带匹配的 Qt/数据库驱动及迁移器。辅控和集控自动创建本实例专属数据库，不要求提供共享 MySQL 管理员文件。默认用户服务需要可用的 `systemctl --user`。如果系统启用了 MySQL AppArmor 限制，安装器在删除旧实例之前检查所选数据库目录的权限；缺少授权时通过 sudo 请求系统安装权限，只追加该私有目录的 owner 规则并重载原限制，不关闭 AppArmor，不修改共享数据库。非交互授权失败会在清理前停止。

```sh
python3 install/bin/install.py \
  --package /absolute/path/powercommscada.tar.gz \
  --directory /home/your-user/powercommscada-instance \
  --business auxiliary \
  --port 18080
```

`--business`：`forward` 采集转发、`auxiliary` 辅控、`central` 集控。交互终端省略时会在安装器中选择；非交互执行必须明确提供。`--directory` 默认当前用户主目录下 `powercommscada-instance`，`--port` 默认 18080。实例目录必须独立，不能包含源码、交付包或用户主目录，禁止符号链接路径；挂载的外部数据目录不自动删除。

单文件交付已经内置包：

```sh
python3 powercommscada-installer.pyz --business forward \
  --directory /home/your-user/powercommscada-instance --port 18080
```

默认创建并启用实例专属 systemd 用户服务。用户登录后自动启动；如要求未登录也启动，部署主机应已配置该用户的 linger。`--service process` 用于隔离验证和临时前台外独立运行，不登记自动启动服务。

安装器先验证完整包及基本依赖，再提示清空目标目录，正常停止该目录的服务/进程和专属 MySQL，然后删除整棵目录。采集转发初始化 SQLite，不准备或探测 MySQL；辅控和集控初始化独立 MySQL、随机账号/pepper、表结构及本机节点信任。共享 MySQL 及其他实例不参与清理。

2026-11-28：辅控安装默认启用 PDF 导入与 OCR。完整包携带固定版本的离线 Python wheels 和 OCR 模型，安装器在清理旧实例之前准备并自检私有环境；安装及运行不连接包索引、不下载模型。宿主须有与包内依赖清单匹配的小版本 Python（含 venv）和 bubblewrap，支持非特权用户命名空间；缺少依赖或隔离解析自检失败会保留旧实例并报错，不以关闭 PDF 能力作为安装成功。采集转发、集控不自动准备或启用该环境。

辅控私有环境位于 `config/scada/pdf-runtime-<依赖摘要>/`，`server.json` 的 `pdfImport` 自动引用本实例环境和包内解析脚本。普通启动只使用已有环境；不会静默联网修复或更改工程。旧实例启用 PDF 可使用同包 `pdf_runtime.configure` 管理流程，不必重装或清库。

Ubuntu 启用 AppArmor 非特权用户命名空间限制时，安装器通过管理员权限配置 `/etc/apparmor.d/powercomm-pdf-bwrap`，仅为 `/usr/bin/bwrap` 声明 `userns`，保留宿主限制开关和其他应用策略。自定义同名策略不覆盖。默认用户服务还会在 systemd 用户管理器的实际启动环境中再次解析自检，避免桌面应用特有权限掩盖部署问题；此预检也在清理旧实例之前。

业务 HTTP、认证服务和实例持久状态匹配并就绪后才返回 `phase: ready`、新实例 ID 与登录网址。工程保持空白，设备连接需随后显式配置和发布。初始化失败返回失败并保留本次阶段记录便于检查；再次执行安装器将连这些失败记录一起全新删除。数据库故障不会自动退回空白实例，普通启动缺少已初始化数据库时拒绝重建。

## 运行维护

`installation.json` 记录安装业务、服务方式和阶段。`install/deployment.json` 为 v5 固定业务记录；程序、配置和数据分别位于 `install/`、`config/`、`data/`。用户服务名为 `powercommscada-<实例目录摘要>.service`。

程序原地更新使用现有运维入口。已有实例继续使用原业务、服务方式、工程、数据库、账号、凭据和配置。

```sh
python3 /absolute/instance/install/current/share/powercomm/product/deploy.py update \
  --prefix /absolute/instance/install \
  --package /absolute/path/powercommscada.tar.gz
```

`--prefix` 指包含 `deployment.json` 的程序目录。第一次引入此命令时可使用新版源码中的 `packaging/product/deploy.py`。更新先暂存完整包中的原安装组件，随后切换程序版本。原来运行的服务按原方式重启，启动失败时自动切回原版本并尝试恢复服务。原来停止的服务保持停止。若更新被中断或回退未完成，执行同一个 `update` 命令并省略 `--package` 恢复原版本。业务存储的迁移和实例恢复各走自己的维护流程。

临时进程模式可使用包内控制器：

```sh
python3 /absolute/instance/install/current/share/powercomm/product/runtime.py status \
  --deployment /absolute/instance/install/deployment.json
python3 /absolute/instance/install/current/share/powercomm/product/runtime.py stop \
  --deployment /absolute/instance/install/deployment.json
python3 /absolute/instance/install/current/share/powercomm/product/runtime.py start \
  --deployment /absolute/instance/install/deployment.json
```

用户服务模式使用 `systemctl --user status|stop|restart <服务名>`；不要同时用进程控制器再启动一份。日志从 `journalctl --user -u <服务名>` 查看。

当前完整实例新安装实现范围为本机 Linux combined，回环 HTTP；远程首次部署、系统级服务、Windows、HTTPS 安装编排及 v5 一致备份恢复须单独接通和验收。本机候选测试不构成现场控制或长稳证明。

### 程序归档

在源码仓库根目录运行，将示例中的 `package-id` 换成原安装记录里的包号。归档工具根据原清单导出程序、运行库和随包资源。工程数据、配置及凭据按实例备份流程维护。

```sh
python3 packaging/product/archive_installed_release.py \
  --release-dir /absolute/instance/install/releases/package-id \
  --output /absolute/path/live-program.tar.gz
python3 packaging/product/deploy.py verify --package /absolute/path/live-program.tar.gz
sha256sum /absolute/path/live-program.tar.gz
```

恢复所归档的程序版本使用上面的 `deploy.py update`。
