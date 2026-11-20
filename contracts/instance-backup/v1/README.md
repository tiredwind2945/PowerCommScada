# 普通 ZIP 实例备份 v1

用户决定：三业务共用、仅当前主机及专用数据库、允许维护停顿、普通 ZIP，无备份密码或解密密钥。恢复必须先进入独立存储，核验后待启用，单独授权启用。旧加密 package/v2 和 forward configuration ZIP 不改变语义。

2026-11-20 最小收口：上文单独启用及下文完整状态链是目标契约，当前 CLI 只交付维护备份、待启用恢复核查及启用前回退，不提供业务启用。未完成模块暂缓，不改变线格式、版本或当前授权/启动保护。参见[最小操作说明](../../../docs/interfaces/普通ZIP备份恢复最小操作说明.md)。

## 容器与边界

格式标识 `powercommscada.instance-backup`，`version=1`。标准 ZIP/ZIP64，允许 stored/deflate，禁止加密、链接、设备文件、重复条目、绝对路径、反斜线、`.`/`..` 路径段和未声明条目。文件名使用规范 ASCII 相对路径，用户原文件名保存在类型化记录内。必须先完整验证再向安装器释放内容；SHA-256/CRC 仅证明字节完整性，不证明来源或授权。

`manifest.json` 声明 business（forward/auxiliary/central）、database（mysql/sqlite）、sourceSchemaVersion、producerVersion、sourceInstanceId、snapshotTimeUtc、coverage、entries。`coverage` 明确区分 `database_snapshot` 和 `host_instance`；只有维护协调器证明数据库与全部声明目录来自同一停止边界，且必需凭据完整时，才能形成 host_instance。数据库导出或任意文件打包不能提升此标记。

每个 entry 声明 path、size、sha256、kind（records/resource/credential/metadata/sqlite）。size 是非负十进制字符串。根清单不递归包含自身摘要；`restore-info.json`、`records/catalog.json` 及所有数据文件均在 entries 中。展开总量默认 10 GiB、最多 10000 文件、单文件 1 GiB、清单 1 MiB、类型化单记录 384 MiB；任何超过预算的包整体失败。长数据按文件切段，文件权限 0600，私有暂存目录 0700。

## 类型化数据库记录

原生导出器在 MySQL 同一 RR 快照中使用当前生产参与器和闭合表清单。records/catalog.json 是 `powercommscada.instance-records` v1，声明 sourceSchemaVersion、participants（每项 id/schemaVersion/recordCount/bytes/sha256/segments）、snapshot（projects/identitySnapshot/watermarks/tableCounts/externalSecretRefs 等原始元数据）。

每个分段是一个或多个 `原始 typed JSON + LF`，摘要覆盖原始字节，不经过解析后重新编码。记录只能由对应生产 Codec 校验。参与器即使零记录也必须列出，使用空摘要和空分段列表。不得把现有恢复 Codec 的转换结果冒充原始状态。校验记录目录不授予 SQL 安装或业务启用资格。

普通记录目录复用生产投影器核验跨记录引用，最多 100000 实体、200000 不同引用、10000 流，元数据计费预算 256 MiB；该预算不是 RSS 测量。旧加密恢复规划默认 64 MiB 保持。大历史按原有聚合/流语义处理，不创建每样本规划项；超过任一边界整体拒绝。

## 恢复状态

完整任务的目标阶段为 uploaded → validating → preflight_ready → maintenance → installing → verifying → pending_activation → activating → ready / waiting_nodes。未知结果只查询原任务；不存在从 failed 自动重发的路径。原登录会话不恢复，历史控制与发布任务不得重放，待启用期间不得采集或输出。目标部署连接、地址、路径不能从包中覆盖。

实现状态以 docs/verification 中的验证记录为准；容器、记录导出与存储原语不代表维护进程、全部安装器或页面闭环已经完成。

## MySQL 独立安装扩展

数据库快照可附带 `files/mysql-storage/catalog.json` 及按表分段的类型化关系记录。该扩展与 `records/` 的生产 Codec 记录在同一个只读一致事务中捕获。列类型、主键、外键及迁移版本必须与目标程序新建库一致；字符串、十进制数、UTC 日期和二进制十六进制按目标列类型绑定，不接收 SQL、DDL 或脚本。

安装工具自行生成新的数据库名称，拒绝覆盖已有库。导入前检查生产 Codec 和引用闭包；导入后重新捕获全部生产参与器，并逐表核对数量、规范化记录摘要及外键。会话、派生控制锁和迁移日志不安装。提交前失败回滚新库事务；提交后失败保留隔离候选和回执供核对，不能转为启用。成功仅表示独立候选数据库已核验，不表示业务已恢复或可以启用。主机一致性、文件、凭据、执行隔离及维护切换仍由协调器单独证明。

## 持久任务与分段传输

部署侧任务仓储使用客户端预先生成的稳定 requestId 作为任务 ID，相同 ID 和绑定的重试返回原回执；同 ID 不同摘要或目标版本拒绝。每次阶段变化使用版本 CAS，在执行动作前同步落盘意图。重启将执行中的任务标记 interrupted 并保存原阶段，必须查询数据库安装回执或存储描述符后核对，禁止把中断自动解释为可重试。

上传按原始二进制、最大 1 MiB/段传输；每段携带 offset 和 SHA-256。服务端先写并 fsync 数据，再同步写 offset 回执；重复段必须逐字节相同。崩溃后只丢弃未确认尾部，完整上传再核对整包大小和 SHA-256。最多四份上传且总预留量不得超过包预算；被任务引用的上传不能清理。这里的本地仓储不是 HTTP 或权限实现，调用方每次操作须提供当前维护授权，不能将常量授权回调接入外部请求。

## SQLite 独立候选安装

当前登记本机配置库 v2 的六张业务表及 sqlite_sequence。安装先比较全部 schema 对象，再按目标内置 DDL 建立新库，读取并绑定有类型的列值，不执行来源库的 SQL。核对全部记录、外键、完整性和序号后发布新文件；源库不变，拒绝现存目标、来源 WAL/日志旁路、未知表/触发器和非 v2 版本。队列等其他 SQLite 存储必须各自登记，不能用配置库安装器代替。

MySQL 安装另有部署私有的 installation-requestId.json 回执，建库前记录随机候选库名及输入/目标摘要。相同回执禁止再次安装；阶段仅表示原任务最后确认位置，creating/migrating/installing/verifying/committing 均不等于完成。candidate_verified 仍不授予启动或切换资格。失败的候选库保持隔离，交由维护任务核对后清理；源库不变。

## 主机持久文件与凭据目录

### 本机排空协议

部署为每个组件提供私有 `POWERCOMM_MAINTENANCE_DIRECTORY`，新进程写 `capability.json`，绑定组件、PID、Linux startTicks 和 `drain-v1`。协调器核对进程身份后写 180 秒内有效的 `request.json`（schemaVersion、PID、startTicks、随机 256 位 nonce、expiresUtc），再发送 SIGUSR1。进程只在主线程接受匹配请求，完成运行停止及持久写入排空后同步写 `receipt.json`（上述身份、nonce、drained、completedUtc）。协调器同时要求成功回执和原进程退出；普通 SIGTERM、强制退出、旧回执或仅端口关闭都不能建立维护边界。单独本机进程证明不覆盖外部数据库写入者。

能力回执同时携带 `startupBinding`：部署启动器对配置、SecretRef 环境文件及 TLS 文件按固定顺序分段哈希，经 `POWERCOMM_MAINTENANCE_BINDING` 传入。启动前后核对摘要不变，停机前、固定副本期间及释放维护门禁前重新核对。凭据或配置在进程启动后变化时拒绝维护备份，避免把当前进程未使用的新 pepper 当成原账号的恢复依赖。摘要只存私有回执，不包含凭据值，不替代操作者授权。

原生 `export-records --host-boundary` 在部署停止证明之后，使用同一数据库连接对登记业务表及查询别名取得 READ 表锁，发出 `database_locked` 标记后等候标准输入唯一 `host-fixed` 行。协调器在此窗口固定主机文件；随后原生完成全部记录捕获再释放表锁。超时、管道关闭或输入不匹配失败，连接关闭释放锁。它只锁目标专用库登记表，不使用全局 FLUSH TABLES WITH READ LOCK。捕获失败不得将固定文件提升为完整包。

`files/host/catalog.json` 使用独立 `powercommscada.host-files` v1 清单，按固定参与器记录目录、文件、空目录、排除项、大小和 SHA-256。实际载荷采用编号文件名；原相对路径仅用于受限新目录内重建，不能指定目标绝对路径。当前登记 Forward 数据根、业务选择目录、审计持久队列；未知 SCADA 数据目录和未知部署配置字段拒绝完整捕获。配置与源地址作为核对信息保存，目标安装连接、监听地址和服务账号不由包覆盖。外部审计归档尚未登记安装器时拒绝，不能静默漏存。

SQLite 文件使用 backup API 建立固定副本，关联 WAL/SHM 在排除清单列明并由副本覆盖；孤立旁路文件、符号链接、特殊文件、文件集合或内容在捕获期间变化均失败。运行锁与业务授权临时 grant 明确列为不恢复项。数据库与主机文件必须在同一维护排他期捕获；文件捕获本身不授予 host_instance 完整性标记。

`credentials/host/` 仅保存部署配置明确引用的密码 pepper 与本机 TLS 文件，不保存目标数据库密码、引导口令、登录会话或维护授权。稳定 pepperRef 映射保留，源环境变量名不成为目标执行指令。缺少引用或凭据内容为空即失败。恢复写入独立私有目录，按摘要全量读回；SQLite 队列仍须通过对应类型化安装器及节点水位核验，文件字节恢复不授予运行资格。

## 待启用身份服务与部署代次

部署生成的 SCADA 配置可带 `recoveryReview: {generationId, requestId}`，两个值均为本机维护生成的稳定 ID。该模式只装配现有账号登录、会话查询、退出及 `GET /api/v1/recovery/status`；不装配工程修改、身份管理、发布、控制、告警、计算、历史消费、清理或 Forward TLS。默认账号引导必须关闭。未授权请求不得查询恢复任务；状态查询复用当前会话校验，不授予维护提交、切换或启用权。

健康响应明确 `runtimeMode=recovery_review`、`businessState=pending_activation`、`activationEligible=false`，只表示待启用身份服务就绪。恢复状态不宣称本机业务或远端节点已经运行。源包的会话不安装；新登录使用原账号哈希及随包的 pepper，新的会话和登录审计写入独立候选库。

独立安装可显式要求新建仅供待启用身份服务的数据库账号：只能读取候选库，以及写入该库的会话和追加身份审计，不持有业务写入、DDL、授权或其他库权限。保留原审计事务的锁定读取，因此另授予仅限候选库的 LOCK TABLES；业务表和旧审计仍无 UPDATE/DELETE 权限。数据库授权按目标 partial_revokes 配置处理下划线转义，防止数据库名成为扩大范围的通配模式。其随机口令由目标维护进程生成，通过环境引用传递，源包不能提供目标数据库授权。

部署控制目录下的代次描述符以一次原子替换同时选取数据库、配置、凭据、文件和身份；配置摘要不匹配、切换中断或启用结果未知均拒绝普通启动。`pending_activation` 只启动 SCADA 待启用身份服务，Forward 保持停止。启用前可在排空该身份服务后原子切回完整旧代；新代及旧代均不删除。当前实现不因候选库或文件核验通过自动进入业务启用。

本机恢复任务使用稳定 requestId，提交同时绑定任务版本、预检规范化摘要、固定 ZIP 摘要和目标部署/配置/凭据/业务选择版本。`preflight_complete` 不等同于数据已安装。待启用结果包含 generationId、storageVersion、dataRestored、activationEligible、localBusinessReady、nodesState。数据库全量读回成功和主机文件核验成功之后才允许切换；数据已切换但监听尚未启动时仍表示 pending_activation，不伪报没有副作用。

重启核查只在独立维护工作锁下执行，先核对当前描述符与原 requestId、目标部署和配置摘要，再修复落后的任务回执；不得重复安装。显式恢复待启用服务或恢复原服务，必须确认所有原进程已经停止，先持久化启动意图，重复请求返回原回执。回退只允许 pending_activation，切换回完整旧代后保留新代，不合并文件或数据库。初始化中断而缺少完整描述符时拒绝猜测启动。
