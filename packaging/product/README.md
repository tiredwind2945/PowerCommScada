# 统一产品的 Linux 软件包与场景部署

2026-11-25：普通安装流程已改为 [install/bin 安装器](../../install/bin/install.py)，安装时固定业务并完成数据库初始化；每次重新安装提示并全量清空指定实例目录，不兼容或迁移旧数据。使用方法以[安装说明](ONE-CLICK.md)、[部署 v5](../../contracts/deployment/v5/README.md)为准，下文旧 v2/v3 部署及首次登录选择说明仅保留底层工具语境。

当前策略见 [ADR-0009](../../docs/architecture/ADR-0009-统一管理入口与纳管采集部署.md)。一个版本、完整两进程构建、一个包含两组件的归档，正式 Web 仅嵌入平台服务。Forward 不交付本地管理页面，三个场景均使用平台工程与发布。

全新空白 combined 评审实例提供单文件一键部署入口及只读预检，前提、命令、证书与失败处理见[一键部署说明](ONE-CLICK.md)。该入口目前仅支持指定前提下的原生 Linux/systemd；目标麒麟旧系统的离线容器路径仍在[规划](../../docs/plans/目标麒麟离线容器部署方案-2026-11-02.md)，不能以当前原生入口宣称已支持。

## 构建与校验

```sh
export QT_ROOT=/path/to/Qt/6.10/gcc_64
cmake --preset linux -DCMAKE_BUILD_TYPE=Release
cmake --build --preset linux --parallel 2
ctest --preset linux --output-on-failure
python3 packaging/product/build_linux_package.py --build-dir .build/linux \
  --output-dir .build/delivery-artifacts --development-evidence
python3 packaging/product/deploy.py verify --package /absolute/path/to/package.tar.gz
```

构建需要 Qt HttpServer/OpenSSL Crypto 等完整依赖，并找到 ABI 匹配的 QMYSQL 插件；可通过既有 `POWERCOMMSCADA_QT_SQL_PLUGIN_PATH` 配置插件父目录。节点仅安装 Forward 时不需要 SCADA 业务数据库、QMYSQL 或 SCADA 业务可执行文件。目标服务不需要 Node.js；部署工具使用 Python 3.10+、OpenSSL CLI 与 Linux 运行依赖检查工具。

2026-10-24 开发包的 Framework App 为0.10，当前匹配矩阵为 `scada-0.1-forward-0.1-app-0.10-external-input1-model6`；实际严格结构检查为 `status=verified`，开发交付仍显式使用上例选项。早期App0.8与矩阵0.7不匹配属于当次环境。`--development-evidence` 仍先执行严格版本/模型/契约摘要检查：严格成功时保留 `status=verified` 与 `releaseCompatibilityVerified=true`；仅在可报告的矩阵/版本/摘要差异时回退，记录实际结构输入、摘要及原因，标记 `status=development-evidence`、`releaseCompatibilityVerified=false`。只要传入此开发选项，`releaseEligible` 始终为 false；模型/协议声明或本仓共享包路径/peer关系等基础错误仍拒绝。不加该选项时默认严格兼容检查，该选项与 `--release` 互斥。精确 Framework Git 修订是正式 `--release` 的额外门禁，不与默认结构兼容检查混同。

正式 `--release` 继续要求完整已提交、干净且稳定的产品与 Framework 源码、精确 Framework 锁、Release 构建、已评审发布基线以及实际兼容/依赖验证，并重新构建 Web 资源。只有显式 `--release` 完成这些检查且使用 Release 配置后，才可能生成 `releaseEligible=true`；普通打包始终为 false。`development-migration` / `development-candidate` 不等于正式发布。签名与可信分发属于部署环境，SHA-256 检查不独立证明发布者身份。

104批处理候选默认保留旧路径。隔离运行时可向产品运行器显式传入
`POWERCOMM_IEC104_BATCH_INPUT=1`、`POWERCOMM_IEC104_BATCH_OUTPUT=1`；运行器只接受0/1，
并只透传这两个专用开关，不继承其他任意环境变量。systemd模式须在对应服务环境中设置。
回退同一包的旧路径时设为0并按原配置重启；无需修改工程、数据库或协议参数。
候选依赖锁可额外固定`frameworkWorkingDiffSha256`，构建器核对基础提交及补丁摘要，
避免将未提交的新接口误记为旧SDK。短测候选与未完成长稳必须在交付说明中明确区分。

当前评审阶段暂不按时间使登录会话失效。正式 `--release` 暂时被阻止，须先确定并实现正式版本的登录会话策略，再审查和移除此门禁；开发包不受该门禁影响。

完整归档使用 [manifest v2](../../contracts/deployment/v2/README.md)，含产品版本、实际构建配置、两个组件、按组件必需文件、逐文件归属/摘要及 provenance。安装后的选定清单仅含所选组件和实际文件，保留完整来源清单摘要；共享运行库按归属并集保留。v2 软件包不能交给旧 `packaging/legacy/forward-v1/deploy.py` 当作 v1 Forward 包。

## 只读计划与新安装

`plan` 返回目录、组件依赖与准确服务名/动作，不创建目录、账号或服务，不启动进程、不修改业务数据库。可加 `--package PATH` 只读核对文件摘要并显示选定文件/库统计，不执行包内探针。`verify` 单独验证软件归档。以下目录均须替换为本机新的绝对路径，安装目录、配置目录和数据目录须互相分离。

```sh
python3 packaging/product/deploy.py plan --scenario forward \
  --prefix /absolute/new-install --config-dir /absolute/new-config --data-dir /absolute/new-data
python3 packaging/product/deploy.py install --package /absolute/path/to/package.tar.gz \
  --scenario forward --prefix /absolute/new-install \
  --config-dir /absolute/new-config --data-dir /absolute/new-data
```

| 场景 | 角色 | 安装与运行 |
| --- | --- | --- |
| `forward` / `auxiliary` / `central` | `combined`（默认） | Scada + 纳管 Forward 两进程 |
| `forward` / `auxiliary` / `central` | `center` | Scada，外部 Forward 由原登记流程接入 |
| `forward` / `auxiliary` / `central` | `node` | 纳管 Forward，本地正式配置写入关闭 |

例如辅控中心使用 `--scenario auxiliary --role center`；集控节点使用 `--scenario central --role node`。场景不会产生第二套辅控/集控业务内核，也不证明集控容量或多节点发布已验证。不得用修改安装记录的方式转换已有场景或配置归属。

安装只接受新目录，生成 `<prefix>/deployment.json`、选定安装树和树外的组件配置/数据目录，不覆盖现有部署。`deployment.json` 仅含场景、角色、包身份、服务名和配置路径；机密正文留在受保护文件。用户态记录及运行状态受私有权限保护；systemd 模式仅路径记录可供相关服务账号读取，组件配置与机密仍限制读取。完整字段见 [部署 v2](../../contracts/deployment/v2/统一管理部署.md)。

## 显式启动、停止与状态

三业务备份恢复已按最小范围冻结：Linux 用户模式 MySQL 可做维护备份；恢复工具只到待启用身份核查及启用前回退，**不提供恢复副本的业务启用**，不等于完整实例恢复交付。操作前阅读[最小操作说明](../../docs/interfaces/普通ZIP备份恢复最小操作说明.md)。systemd 维护、恢复网页和节点/队列对账暂缓，不影响下述原有普通启停入口；不得手改恢复代次绕过启动保护。

```sh
python3 packaging/product/deploy.py start --prefix /absolute/new-install
python3 packaging/product/deploy.py status --prefix /absolute/new-install
python3 packaging/product/deploy.py stop --prefix /absolute/new-install
```

转发默认同机安装平台与纳管 Forward，用户使用平台账号登录。部署阶段准备好数据库后，页面进入共享快捷配置；不再生成本地管理令牌或提供第二个 Web。旧 layout 1 包仅可核验，不接受新安装；旧 standalone 安装记录不自动迁移。

含 Scada 的角色生成现有 AppConfig 与 `scada/secrets.env` 引用模板，安装不准备业务数据库、schema或管理员。部署者须单独完成授权的数据库/迁移/身份初始化、填写受保护机密与精确 Origin；缺少必要配置时启动拒绝。控制四开关默认关闭。combined 仅开启回环纳管入口，业务固定为所选场景；远程 center/node 仍须显式配置信任与节点范围。场景安装不授予控制权限。

### SCADA 首次准备

以下步骤由部署管理员在明确授权的新空目标执行，部署器不代为调用：

1. 准备本机 MySQL、空库 `powercommscada` 和专用账号 `powercommscada_app`，按既有迁移/业务权限要求授权；确认数据库备份与恢复条件。不要将现有业务库当作新空目标。
2. 在树外 `scada/secrets.env` 中填写 `POWERCOMMSCADA_MYSQL_PASSWORD` 与长期固定的 `POWERCOMMSCADA_IDENTITY_PEPPER_V1`，保持文件仅组件账号可读写。pepper 不随每次启动重新生成，已有身份不得通过任意更换 pepper“重置”。默认管理员为 `admin / admin123`；如需自定义初始口令，可设置 SecretRef 并提供符合口令策略的值。
3. 确认实际端口、账号及受保护密码环境后，显式调用包内迁移器。当前 CLI **只接受 `--port` 与 `--backup-confirmed`**；目标固定为 `127.0.0.1`、上述库和账号，密码只读环境变量 `POWERCOMMSCADA_MYSQL_PASSWORD`，不支持用此 CLI 选择远程主机或自定义库/账号。

```sh
# 先通过受保护的操作环境提供 POWERCOMMSCADA_MYSQL_PASSWORD，不在命令中写密码。
POWERCOMM_RELEASE=/absolute/new-install/current
LD_LIBRARY_PATH="$POWERCOMM_RELEASE/lib" QT_PLUGIN_PATH="$POWERCOMM_RELEASE/plugins" \
  "$POWERCOMM_RELEASE/bin/powercommscada-migrate-mysql" --port 3306 --backup-confirmed
```

`--backup-confirmed` 表示操作者已核验备份条件，不由安装器自动确认。该命令不是现有部署升级/回滚流程；其他数据库定位需要现有受控迁移途径，不能假定本工具支持任意目标。

4. 核对 `scada/server.json` 的实际数据库配置、受保护 SecretRef 和精确 `allowedOrigins`。新安装默认启用管理员引导；新库无管理员时创建 `admin / admin123`，登录无需首次改密。既有 `admin` 不覆盖；数据库密码和稳定 pepper 仍须配置。已有账号的恢复使用身份维护流程。

combined 新安装生成仅供本机互信的两张专用证书和私钥，私钥权限 0600，证书有效期 365 天；节点以指纹和机器身份登记到默认待激活工程 `default-project`，`allowFirstActivation=true` 允许等待首次发布，尚未采集或转发。部署维护须在到期前轮换证书。center/node 初始 `allowFirstActivation=false`，远程 TLS、节点身份与范围仍由部署者显式核验。进程就绪不等于工程实际生效。

`status` 分开报告 `processRunning`、`processReady` 与业务状态。尚无已应用配置的纳管节点显示 `pending-first-activation`；其他运行进程显示 `not-assessed`，表示部署器未获得完整业务链路证据，不能据此认定采集、转发、实时或历史正常。实际链路沿既有业务API与专项检查验证。用户态控制核对 PID 与启动标记，按安装记录选择组件；启动中后续组件失败会停止本次已启动组件。SCADA 停止不应自动停止独立 Forward 已运行链路。

### Linux 专用 MySQL 内存回收

采集转发不记录实时、事件或计算历史，工程、点表、权限和审计仍使用数据库。不能仅凭 mysqld 的常驻内存判断数据量；应同时读取 Performance Schema 当前分配和操作系统匿名内存。大工程 JSON 的临时分配可能已经释放给 glibc，但仍被多个内存区保留。

包内 `templates/powercomm-mysql-memory.conf.example` 是 glibc Linux 的可选数据库服务 drop-in：限制 4 个 arena，并固定 256KiB 的 mmap/trim 阈值，使大块临时分配更及时归还系统。它不设置数据库容量上限，不关闭 Performance Schema 或修改 InnoDB 缓存，也不改变数据库持久性。安装器不自动修改现有 MySQL 服务；部署管理员核对专用实例后，通过受控数据库重启应用。共享数据库须按其实际工作负载单独验证。

glibc 方案只能限制部分保留；真实大工程 JSON 必须另验回收和延迟。`templates/powercomm-mysql-jemalloc.conf.example` 提供 Linux amd64 的可选方案：部署管理员先安装、核验发行版 `libjemalloc2`，确认 root 所有且不可由普通账号写入的绝对库路径，再只给专用 MySQL 配置 `LD_PRELOAD` 与 1 秒 dirty/muzzy decay、8 arena、后台回收。不要同时启用两个分配器模板；安装器不会自动安装库或修改数据库服务。其他架构须调整为经核验的本机库路径。

`tests/acceptance/run_mysql_allocator_memory.py --output /absolute/evidence.json` 使用独立临时 MySQL、合成万点 JSON 和 TLS 客户端对比默认与受限分配策略，不操作实际业务库；`--jemalloc /absolute/verified/libjemalloc.so.2` 额外验证已安装的替代分配器。后台计算、派生输出、节点信任和计算历史维护只复用各自固定工作线程的连接，每轮仍重新读取配置、授权并推进安全水位；查询失败丢弃连接，下一轮重建，停止时在拥有连接的线程封口、释放。

## 首轮边界

默认 `--mode user`，可使用具有相应权限的私有用户目录或临时测试目录。systemd 模式保留 `ProtectHome` / `PrivateTmp` 隔离，因此安装、配置和数据目录均禁止位于 `/home`、`/root`、`/tmp`、`/var/tmp` 或 `/run/user` 下；不通过放松单元隔离绕过路径限制。`--mode systemd` 的安装需要显式 `--provision-system` 才能创建/复用服务账号与注册单元，安装不启动服务；实际主机注册、账号权限、启停与重启本轮仍单列待验证，不因单元文件生成而宣称通过。Windows 仅同步统一预设和角色规则，构建/运行库/安装与服务管理实际待验证。

当前不提供升级、回滚、自动数据库准备、远程证书签发、自动续期、场景转换、旧配置归属接管或自动工程激活。已有 Forward 的归属维护沿[原流程](../../docs/forward/configuration-authority.md)，新部署入口不自动迁移它。实际结果、失败及未覆盖范围见[验证记录](../../docs/verification/统一构建与场景部署验证记录-2026-10-23.md)。

## 辅控开发包联合验收

`tests/tools/run_unified_deployment.py` 在全新私有目录验收同一个归档的四角色安装，以及范围/租约、模板、双节点计算、离线观测恢复、两种历史来源、三种协议控制和消防/专业只读监视。每组使用独立临时MySQL和回环模拟装置，服务走安装树launcher，迁移及捕获走包内工具；构建目录仅提供测试fixture和模拟器。安装包的默认控制配置不变，隔离控制场景才显式开启。

```sh
python3 tests/tools/run_unified_deployment.py --package /absolute/path/to/package.tar.gz \
  --build-dir .build/linux --browser /usr/bin/google-chrome \
  --output-dir /absolute/new-protected-evidence-directory
```

执行环境需要原生MySQL8、Chrome、OpenSSL、Node/Playwright和带`cryptography`、`jsonschema`的Python；它不使用现有业务库。可通过`POWERCOMMSCADA_ACCEPTANCE_PYTHON`为CMake工具回归指定对应解释器。`--skip-browser`只生成明确未完成的安装部分报告，不作为联合通过。完整验收必须全部必需场景及进程/数据/秘密清理通过；结果、程序摘要、各轮失败和复验分别留存。

`--cases`接受逗号分隔的场景名，供失败定位后的独立复验；每轮仍重新执行四角色安装。部分选择仅在所选场景、清理及输入稳定检查通过时退出0，报告的整体`passed/complete`仍为false。跨轮汇总必须逐场景绑定同一归档与manifest、各轮工具指纹及实际通过证据，后续通过才能关闭前轮对应失败；不能把部分报告的退出0当作全部通过。

原Completed任务的中心重建与模板跨工程复用使用两个独立附验入口，同样要求实际安装程序和清理成功。`run_unified_deployment.py`的14个主场景通过不能代替这两项附验；本轮最终清单必须同时绑定三份同包结果。基线JSON包含实际归档路径、`sha256`、`manifestSha256`及`releaseEligible=false`；输出目录必须全新，未知结果仅查询原号，不自动重发。

```sh
python3 tests/tools/run_completed_after_commit_installed.py \
  --baseline /absolute/path/to/candidate-baseline.json --build-dir .build/linux \
  --output-dir /absolute/new-completed-evidence
python3 tests/tools/template-cross-project/run.py --package /absolute/path/to/package.tar.gz \
  --build-dir .build/linux --output-dir /absolute/new-template-reuse-evidence
```

全实例备份捕获可单独使用`run_package_snapshot_mysql.py --capture-only`，该入口验证当前schema45、55参与器、SELECT-only捕获及独立认证，不运行或授予全实例恢复/激活。现有完整恢复事务的独立版本门禁仍保持；安装和包认证成功均不能替代恢复资格。具体范围与实际结果见[辅控安装包联合验收记录](../../docs/verification/辅控开发安装包联合验收-2026-10-24.md)。


2026-11-15：平台进程就绪按同版本服务身份及 `module-lifecycle`、`transport`、启用时的 `forward-ingress` 必需检查确认。业务健康仍可为 degraded：保留的事故、离线来源或待恢复业务不能阻止纳管 Forward 和诊断页面启动；必需检查缺失/异常或整体 failed 仍拒绝就绪。`processReady` 不代表全部业务健康，原健康报告和 `businessState=not-assessed` 保持，不重置未封口历史或自动关闭根因。

2026-11-15：未选业务时平台不开放业务 TLS。显式 `allowFirstActivation=true` 且没有已应用快照的节点完成本机资源和凭据检查后即可报告进程就绪，等待用户选择业务及授权发布；`pending-first-activation` 保持，不能将该状态视为已接入中心或已运行工程。已有快照的恢复失败、缺少首次许可或无效凭据仍不就绪。
