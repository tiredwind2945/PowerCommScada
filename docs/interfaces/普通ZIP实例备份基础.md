# 普通 ZIP 实例备份基础

对应 [普通 ZIP v1 契约](../../contracts/instance-backup/v1/README.md)。用户已明确不加密、不设备份密码。当前实现包括用户模式部署的真实双进程维护备份、主机文件与凭据捕获、独立候选库安装、待启用身份服务、部署存储切换及启用前回退。业务启用和共享页面仍未完成，不能作为完整实例恢复交付。

2026-11-20 按用户要求最小收口：保留现有业务运行和本机 CLI，未完成项全部暂缓，不继续实施完整恢复计划。操作和失败处理以[最小操作说明](普通ZIP备份恢复最小操作说明.md)为入口；不新增启用入口，不绕过待启用/未知结果保护。

## 原生记录导出与验证

`powercommscada-package-capture export-records` 接受原有数据库连接参数、`--source-deployment`、`--source-identity-domain` 和新的私有目录 `--output`。数据库密码仍从 `--password-env` 指定的环境变量读取；没有包密钥参数要求。旧 `export` / `verify` 保持原加密契约。

导出使用当前 MySQL 仓储的单连接只读 RR 快照、迁移校验、闭合表清单和保留清理互斥。每个生产参与器单独声明记录数、字节数、SHA-256 和分段；零记录参与器也必须声明。按 64 MiB 目标分段，单条超出目标时单独保存，单记录仍受 384 MiB 限制。原始 typed JSON 加 LF 保留原字节。

`verify-records --input <私有目录>` 要求与工具编译迁移版本一致，核验全部参与器、文件、摘要、逐记录类型和跨记录引用。引用校验复用生产目录投影器，不提升旧加密恢复接口的来源版本支持范围。此接口不授予恢复 SQL 或启用资格。

## 普通 ZIP 本机工具

`packaging/product/instance_backup.py export-database` 调用原生工具并生成标准 ZIP64。参数包括 `--capture-tool`、`--file`、`--business`、数据库连接参数、`--instance`、`--identity-domain` 和 `--producer-version`。`verify-database` 先固定上传文件私有副本，再完整核验 ZIP、释放到隔离临时目录，并调用原生记录校验器。

输出明确为 `coverage=database_snapshot`，`liveDataInstalled=false`、`activationEligible=false`。该快照不包含本机文件、队列和外部 pepper 等实际凭据，不得称为完整主机备份。数据库凭据和原始记录不写入命令行日志。工具是本机数据库操作者入口，不能直接作为 Web 授权接口使用。备份、恢复及维护 Python 模块已登记进入两个组件的安装文件和新包必需清单；旧包校验的最小文件契约不增加新要求。

ZIP 读取拒绝路径穿越、绝对路径、重复条目、链接和特殊文件、额外本地条目、目录与本地头不一致、未知格式、大小或摘要不符。当前读取格式要求无 ZIP 注释、无数据描述符；写入采用可寻址临时文件逐块压缩，普通 ZIP 工具可以解压。中央目录在交给 zipfile 分配元数据前先核验预算。校验和不证明来源可信。

## 本机存储原语

`instance_storage.snapshot_sqlite` 使用 SQLite backup API，保存已提交 WAL、按页检查超时和容量、执行 quick_check、同步文件，最后以不覆盖已有目标的方式公布副本。调用方仍需负责跨数据库与文件的一致维护边界。

`GenerationStore` 用排他文件锁、版本 CAS、临时文件同步和原子替换，将数据库绑定、数据目录、业务、身份和回退代次保存在同一份描述符中。新旧数据库与目录必须隔离，启用领取先持久化，再由未来的协调器执行；重启发现 activating 只允许核查原动作。启用前可回退，启用领取后不允许此原语自动回退或再次领取。

用户模式部署启动器已接入 `instance_generation`，根据同一描述符加载数据库、配置、凭据和目录。协调器在实际安装与读回后提供绑定摘要；配置文件变化、未完成初始化、切换中或启用结果未知时拒绝普通启动。待启用描述符只允许专用身份服务启动，不启动 Forward 或业务模块。

## 剩余闭环

用户模式 MySQL 部署已接通主机文件/凭据、真实双进程排空、本地独立维护工作进程、存储代次装载、待启用身份入口及原任务查询。systemd 多服务账号适配、外部审计归档、独立 SQLite 实例完整流程、所有模块非空安装、队列类型化安装与水位处理、维护 HTTP 授权审计、单独启用与节点核验、共享页面及浏览器到恢复启用验收仍未完成。当前源码不得标记为完整备份恢复功能交付。


## 独立 MySQL 候选库安装

导出器通过可选 `--storage-output` 在同一 RR 事务内生成 `powercommscada.mysql-storage` 类型化关系映像；普通 ZIP 工具默认附带该映像。当前编译的表清单封闭，表结构和列类型必须与目标迁移新建库精确一致。原生安装 `install-independent --input <records目录> --storage-input <映像目录> --installation-receipt <新私有回执路径>` 使用目标部署提供的连接和专用建库权限，随机创建新库，不接受覆盖库名。

安装先用生产 Codec 核验全部记录和引用闭包，在新库内参数绑定写入，再逐表核对记录数及规范化摘要、逐项核对外键，并重新捕获全部生产参与器核对原始摘要。账号密码哈希、二进制值、UTC 微秒时间和自增水位保留；会话、派生控制锁及源迁移日志不安装，目标迁移日志由程序创建并校验。包中不会有可执行 SQL。每个阶段写入独立回执，只有 candidate_verified 表示本次数据库安装及读回已完成。

普通 ZIP CLI 示例（数据库授权由目标部署提供，密码只通过环境传入）：

```sh
python3 /installation/share/powercomm/product/instance_backup.py install-database \
  --capture-tool /installation/bin/powercommscada-package-capture \
  --file /private/incoming.zip --staging-directory /private/maintenance \
  --business auxiliary --host 127.0.0.1 --port 3306 --database mysql \
  --username restore_provisioner --password-env POWERCOMMSCADA_RESTORE_DB_PASSWORD \
  --request-id restore-20261119-01

python3 /installation/share/powercomm/product/instance_backup.py query-installation \
  --staging-directory /private/maintenance --request-id restore-20261119-01
```

空白目标可传 `--business unconfigured`；已选不同业务拒绝。重复 requestId 禁止重新安装，只读查询原回执；中断后的 creating/migrating/installing/verifying/committing 状态须核对，不能当作成功。提交前失败回滚候选事务；提交后失败保留隔离库和失败回执，不触碰原库。可选 `--review-password-env` 由目标提供随机口令，创建只读业务表、仅可写会话和追加登录审计的独立身份服务账号。该授权不包含业务写入或启用资格。

## SQLite 安装与传输任务

`restore_local_forward_sqlite` 支持已登记的本机配置库 v2，在新目标文件中执行程序内置 DDL，再逐列绑定源记录。原库必须是固定副本；未知表、触发器、版本、旁路 WAL、缺失外键或超容量整体拒绝。全部表和 sqlite_sequence 读回一致后才公布候选文件，草稿和发布回执原样保存，不启动运行时。配置 Codec 完整核验以及其他队列类型仍需对应适配器。

`instance_tasks.TaskStore` 提供排他维护任务仓储、稳定 ID、版本 CAS、取消请求和中断核查；`UploadStore` 支持最多 1 MiB 二进制段、逐段与整包 SHA-256、幂等重试、崩溃后未确认尾部处理、空间与容量核验及引用检查后的明确清理。这些是部署侧实现组件，尚无 HTTP 暴露，不替代独立维护授权或真实写入者停止证明。


## 用户模式部署维护备份

`instance_maintenance.py` 由部署操作者独立运行，不依赖业务 HTTP。当前仅支持已选择业务的 Linux `user` 模式 MySQL 部署；`systemd` 模式明确拒绝，不能用用户模式停机回执代替跨服务账号停机。工具加载并验证部署记录和安装包，要求当前安装已包含 `drain-v1`。旧程序缺少能力回执时，在发出任何停止信号前拒绝。

本机操作者必须拥有部署和维护私有目录；这是当前 CLI 的独立维护授权边界，不是 Web IAM 授权。任务目录放在业务数据与配置目录之外，权限 0700。数据库账号须具备专用业务库的读取和 `LOCK TABLES` 权限；不会获取全局表锁或改动其他库。

```sh
python3 /installation/share/powercomm/product/instance_maintenance.py backup \
  --deployment /installation/deployment.json --directory /private/maintenance \
  --request-id backup-20261119-01 --identity-domain original-domain

python3 /installation/share/powercomm/product/instance_maintenance.py query \
  --directory /private/maintenance --request-id backup-20261119-01
```

先持久化任务，再获取部署排他权并建立启动门禁。协调器先停止 Forward 采集/输出，再停止 Scada HTTP 和后台写入；两个进程都必须返回绑定 PID/startTicks/随机 nonce 的持久排空回执并实际退出。原生捕获进程对目标库登记表和查询别名持 READ 表锁，在同一窗口固定主机文件与全部数据库记录。SQLite 使用 backup API；已证明停止且没有 WAL/SHM/journal 的源用 immutable 只读连接，避免读取本身创建旁路文件，有 WAL 时仍使用正常一致快照接口。

主机参与器登记 Forward 数据根、业务选择目录和审计持久队列，保存原文件及空目录、所有遗留队列和持久回执；未知 SCADA 持久目录、未知配置字段和未登记外部审计归档直接失败。凭据仅导出配置明确引用的密码 pepper 和本机 TLS 文件，数据库密码、引导口令、维护授权和临时 grant 不导出。源配置与地址保存为核对信息，不能直接覆盖目标配置。主机文件清单及载荷分段受总量、单段、数量和清单预算限制。

固定副本完成并落盘后才重启原业务；随后从固定副本生成和复核 ZIP，成功任务结果才提供 `coverage=host_instance` 文件名。查询使用原 requestId；重复提交同绑定返回原任务，不能重复停止业务。失败保留原任务；中断时普通启动被维护门禁阻止，不会自动重做捕获。

`reconcile` 仅在取得独立工作进程锁后，把进行中的任务标记为 interrupted，不执行原动作。仅备份任务、原部署绑定及已停止原进程的失败/中断场景，可显式调用 `resume-original --deployment ... --directory ... --request-id ... --expected-version ...` 重启原实例。重启意图先落盘，响应丢失只查询原回执；此动作不把失败备份改成成功，也不用于恢复后的回退。部分进程仍运行或原运行状态已变化时拒绝，须先核查原停止现场。

主机 `restore_host` 安装器只接受已经完整解包的输入，按固定角色在全新私有目录重建并逐文件读回核对。源绝对路径、环境变量名及数据库连接不会成为目标执行指令。输出 `host_files_verified` 且 `activationEligible=false`；SQLite 队列原始文件仍需对应类型化安装、运行代次和消费水位核验，不能据此启动消费者。

## 用户模式恢复到待启用状态

`instance_restore.py` 使用目标部署操作者的独立本机授权，维护目录必须位于业务数据、配置和代次目录之外。当前仅接受 MySQL `host_instance` 包、相同产品版本和原生工具已登记的同迁移版本；配置不同业务的目标拒绝，未配置目标还须在停止后的固定副本中确认没有工程修订。该工具不提供业务启用操作。

```sh
python3 /installation/share/powercomm/product/instance_restore.py preflight \
  --deployment /installation/deployment.json --directory /private/restore \
  --request-id restore-01 --file /private/incoming.zip

python3 /installation/share/powercomm/product/instance_restore.py restore \
  --deployment /installation/deployment.json --directory /private/restore \
  --request-id restore-01 --expected-version TASK_VERSION --preflight-sha256 PREFLIGHT_SHA256 \
  --identity-domain TARGET_IDENTITY_DOMAIN --provisioner-username TARGET_PROVISIONER \
  --provisioner-password-env POWERCOMM_TARGET_PROVISIONER_PASSWORD

python3 /installation/share/powercomm/product/instance_restore.py query \
  --deployment /installation/deployment.json --directory /private/restore --request-id restore-01
```

预检固定输入 ZIP，完整核验容器摘要、类型化记录和引用闭包、主机文件及账号 pepper 依赖，报告各模块数量/摘要、来源、展开量和目标配置版本。维护目录及代次目录检查容量余量。关系映像对目标实际表结构的最终核验在独立安装中执行；目标 MySQL 数据卷容量、建库/授权能力的提前探测仍待补齐，预检通过不保证安装必然成功。

提交绑定原任务版本、预检摘要、ZIP 摘要与目标配置/凭据/业务选择文件摘要；取得运行锁后、发送停止信号前重新核对，目标变化时拒绝，排空之后再次核验。进入维护后固定原库及主机回退副本，在独立库和私有新目录安装、逐项读回；目标提供数据库主机、端口、账号与监听地址，源配置不执行。新恢复文件及队列保留在隔离 `host/` 下，运行目录为空，身份服务只连接新库。

代次目录位于原数据目录同级的 `.<数据目录名>-generations`；`current.json` 原子绑定数据库、文件、业务、运行身份和回退代次。绑定同时保存配置、SecretRef 环境及配置引用 TLS 文件的启动摘要；原代 TLS 被外部修改时，回退也不能混用新凭据启动。待启用状态只启动 SCADA 的登录、退出、当前会话、健康和 `GET /api/v1/recovery/status`。原账号使用随包 pepper 登录，源会话不恢复，新会话和登录审计写入候选库；没有工程修改、权限管理、控制、发布、计算、告警消费或节点监听入口。状态明确 `dataRestored=true`、`localBusinessReady=false`、`nodesState=not_verified`，不能以身份服务就绪宣称业务运行。

响应丢失只查询原 requestId。`reconcile` 在独立进程锁下核对原任务与完整描述符，已完成切换但缺少任务回执时修复为 pending_activation；其他进行中任务标记 interrupted，不重做安装。`start-review --expected-version STORAGE_VERSION` 只在原进程已停止且描述符核验通过时启动待启用服务。`rollback --expected-version STORAGE_VERSION` 排空身份服务后整体切回旧代并重启原双进程；旧新库、目录及隔离副本均保留，不自动清理。

失败安装没有切换时，可以显式 `resume-original --expected-version STORAGE_VERSION`，在原任务、旧代绑定和停止证明一致时恢复原业务。若在初始化代次之前中断，版本使用 0，并重新核验预检时的目标摘要。初始化只完成一部分而缺失描述符时保持拒绝启动，须检查现场；不会猜测选择代次。恢复、回退和重启意图先落盘，重复请求返回原回执，不重复创建库或启动进程。启用后不提供此自动回退路径。
