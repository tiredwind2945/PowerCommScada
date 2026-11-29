# v5：安装确定业务、重新安装全量清空

日期：2026-11-25。普通入口 `install/bin/install.py`，固定 Linux 用户模式 combined。软件归档仍使用 manifest v2，不拆分业务内核。该入口不升级、迁移或兼容旧实例，替代 v4 的网页首次选择和空白重选。

2026-11-29 起，v5 是产品唯一的新安装方式。单文件安装器调用同一流程。`deploy.py update` 读取部署记录和安装回执，以现有服务方式替换程序，保留原业务、数据、账号、凭据和配置。

安装参数 `--package`、`--directory`、`--business forward|auxiliary|central`、`--port`、`--service user|process`。业务可以在交互安装终端选择；非交互必须明确传入。每次安装先提示全部删除，再正常停止指定目录所属服务、进程及数据库，删除整棵目录，初始化全新实例。旧库及凭据不作为新安装输入。启用 MySQL AppArmor 的主机在清理前核验精确数据目录授权；缺少时由 sudo 安装步骤仅追加 owner 目录规则并重载原 profile，不关闭限制、不更改共享数据库。包校验失败、系统目录授权失败、目录范围不安全、进程无法停止或端口仍被占用时拒绝清理，不影响其他实例或共享 MySQL。

`<root>/install/deployment.json` 字段沿用 v2 的 packageId/productVersion/prefix/configDir/dataDir/configRefs/services/sourceManifestSha256/installedAt，`schemaVersion:5`，`scenario` 是确定业务，`role:combined`、`mode:user`、`components:[Forward,Scada]`，新增整数 `entryPort`。三个目录固定 `<root>/install`、`<root>/config`、`<root>/data`。不得手改记录转换业务。

程序更新使用完整 manifest v2 包并沿用原安装组件。切换仅更新发布指针、部署记录的包身份和安装回执的包 ID。更新前运行的实例须通过原启动就绪检查，失败回到原包身份并启动原服务。原来停止的实例保持停止。中断更新保留私有 `pending-update.json`，由 `deploy.py update --prefix <程序目录>` 恢复原发布。部署记录仍为 v5。

原生创建参数必须包含 `--instance --business <已安装业务> --initialize-instance --initialize-only`；记录业务为固定值，版本 1，实例 ID 和安装回执全新生成。正常启动核对部署业务与 SQLite，拒绝 version0、旧控制 schema、其他业务或重选版本，不迁移。实例控制 SQLite、Forward 配置/队列 SQLite 和平台 MySQL 仍各有自己的仓储及事务边界。

采集转发不检查 MySQL 程序、驱动、连接、账号或目录；平台配置不包含 MySQL 策略，凭据文件为空。辅控和集控在安装器中运行专属 MySQL 准备器；日常启动只调用 `--verify-only` 验证已有绑定，缺失库不自动初始化。

2026-11-28：新装辅控还须默认准备并启用隔离 PDF 导入。完整包内固定 Python 依赖、OCR 模型及文件摘要；预检在删除旧目录之前，实际检查当前 Python 小版本/架构、bubblewrap、OCR 模型和解析脚本。失败不停止旧服务、不清理旧目录。安装时通过离线 wheel 创建实例私有环境并写入有效 `pdfImport.enabled=true` 及绝对路径，业务 ready 前必须完成；不能仅写开关后忽略缺少依赖。采集转发和集控不执行此准备。该要求不改变部署记录 schemaVersion 或工程数据格式。

用户服务的 PDF 自检必须从 systemd 用户管理器启动，不能以桌面应用进程的隔离权限替代。AppArmor 限制用户命名空间的宿主须准备 bubblewrap 的专用 `userns` 策略；宿主限制开关及其他策略保持，自定义同名配置阻断覆盖。启动解析子进程须关闭父服务继承的文件句柄，维持原 64 句柄预算。

GET `/api/v1/web/business` 返回只读 fixed 业务；正式 HTTP 不注册首次选择、重选、原选择操作查询或匿名重试写接口。启动失败只显示运行状态及故障。登录请求仅提交用户名和密码，业务不来自浏览器。

安装成功须同时满足入口业务 fixed、不可写/不可重选，SQLite `(business,version,phase)` 为 `(所选业务,1,running)`。进程存在、HTTP 监听、数据库准备完成均不能单独作为安装成功。安装不等于工程已发布、节点已有现场值或设备控制可用。

默认用户服务由专属目录摘要命名、Type=simple、KillMode=mixed、正常停止等待 180 秒；进程模式通过既有私有进程状态控制。用户服务开机未登录启动仍取决于主机 linger 配置。HTTPS、通用系统级、Windows 和备份恢复未由该契约声明完成。
