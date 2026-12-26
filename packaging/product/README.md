# 统一产品的 Linux 软件包与场景部署

2026-11-25：普通安装流程已改为 [install/bin 安装器](../../install/bin/install.py)，安装时固定业务并完成数据库初始化；每次重新安装提示并全量清空指定实例目录，不兼容或迁移旧数据。使用方法以[安装说明](ONE-CLICK.md)、[部署 v5](../../contracts/deployment/v5/README.md)为准，下文旧 v2/v3 部署及首次登录选择说明仅保留底层工具语境。

当前策略见 [ADR-0009](../../docs/architecture/ADR-0009-统一管理入口与纳管采集部署.md)。一个版本、完整两进程构建、一个包含两组件的归档，正式 Web 仅嵌入平台服务。Forward 不交付本地管理页面，三个场景均使用平台工程与发布。

全新空白 combined 评审实例提供单文件一键部署入口及只读预检，前提、命令、证书与失败处理见[一键部署说明](ONE-CLICK.md)。普通入口支持说明中的原生 Linux 环境。目标麒麟旧系统的离线容器路径仍待实际验证。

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

构建需要 Qt 6.10+、Boost 1.83+ 开发头文件、OpenSSL 3.x SSL 和 Crypto，以及 ABI 匹配的 QMYSQL 插件。Boost 来自构建环境，非标准目录可用 `Boost_ROOT` 指定。两种服务的安装组件都包含 `share/powercomm/product/web-transport.txt`，用于核对编译时依赖版本。可通过 `POWERCOMMSCADA_QT_SQL_PLUGIN_PATH` 配置插件父目录。目标服务使用包内 Web 资源，安装工具需要 Python 3.10+、OpenSSL CLI 与 Linux 运行依赖。

需要重建指定版本时，按原包的来源清单固定产品与 Framework 修订、工具链和依赖，并使用独立构建目录。构建器支持设置 `SOURCE_DATE_EPOCH`（Unix 秒）以固定包号时间、清单时间和归档元数据。恢复已部署的原有程序字节时，使用先前导出的程序包。 [程序归档](ONE-CLICK.md#程序归档)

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

## 安装与维护

新实例统一使用完整包内的 `install/bin/install.py` 或同一安装器的单文件交付。安装时确定采集转发、辅控或集控。采集转发使用本机 SQLite，辅控和集控使用实例专属 MySQL。默认注册同机用户服务，隔离环境可用进程模式启动同一类实例。 [安装操作](ONE-CLICK.md) · [部署 v5](../../contracts/deployment/v5/README.md)

`deploy.py` 用于核验软件归档，以及按原记录启停、查询和原地更新既有部署。历史中心、节点和同机记录继续按原配置和角色读取。更新入口只切换程序版本，原来运行的服务启动失败时回退。既有旧版实例的恢复代次绑定须完成单独的恢复维护后再更新。

```sh
python3 packaging/product/deploy.py verify --package /absolute/path/to/package.tar.gz
python3 packaging/product/deploy.py update --prefix /absolute/instance/install --package /absolute/path/to/package.tar.gz
python3 packaging/product/runtime.py status --deployment /absolute/instance/install/deployment.json
```

用户服务模式采用对应实例的 systemd 用户服务管理。完整实例备份和待启用恢复的适用范围见 [最小操作说明](../../docs/interfaces/普通ZIP备份恢复最小操作说明.md)。

### Linux 专用 MySQL 内存回收

采集转发不记录实时、事件或计算历史，工程、点表、权限和审计仍使用数据库。不能仅凭 mysqld 的常驻内存判断数据量；应同时读取 Performance Schema 当前分配和操作系统匿名内存。大工程 JSON 的临时分配可能已经释放给 glibc，但仍被多个内存区保留。

包内 `templates/powercomm-mysql-memory.conf.example` 是 glibc Linux 的可选数据库服务 drop-in：限制 4 个 arena，并固定 256KiB 的 mmap/trim 阈值，使大块临时分配更及时归还系统。它不设置数据库容量上限，不关闭 Performance Schema 或修改 InnoDB 缓存，也不改变数据库持久性。安装器不自动修改现有 MySQL 服务；部署管理员核对专用实例后，通过受控数据库重启应用。共享数据库须按其实际工作负载单独验证。

glibc 方案只能限制部分保留；真实大工程 JSON 必须另验回收和延迟。`templates/powercomm-mysql-jemalloc.conf.example` 提供 Linux amd64 的可选方案：部署管理员先安装、核验发行版 `libjemalloc2`，确认 root 所有且不可由普通账号写入的绝对库路径，再只给专用 MySQL 配置 `LD_PRELOAD` 与 1 秒 dirty/muzzy decay、8 arena、后台回收。不要同时启用两个分配器模板；安装器不会自动安装库或修改数据库服务。其他架构须调整为经核验的本机库路径。

`tests/acceptance/run_mysql_allocator_memory.py --output /absolute/evidence.json` 使用独立临时 MySQL、合成万点 JSON 和 TLS 客户端对比默认与受限分配策略，不操作实际业务库；`--jemalloc /absolute/verified/libjemalloc.so.2` 额外验证已安装的替代分配器。后台计算、派生输出、节点信任和计算历史维护只复用各自固定工作线程的连接，每轮仍重新读取配置、授权并推进安全水位；查询失败丢弃连接，下一轮重建，停止时在拥有连接的线程封口、释放。

## 首轮边界

默认 `--mode user`，可使用具有相应权限的私有用户目录或临时测试目录。systemd 模式保留 `ProtectHome` / `PrivateTmp` 隔离，因此安装、配置和数据目录均禁止位于 `/home`、`/root`、`/tmp`、`/var/tmp` 或 `/run/user` 下；不通过放松单元隔离绕过路径限制。`--mode systemd` 的安装需要显式 `--provision-system` 才能创建/复用服务账号与注册单元，安装不启动服务；实际主机注册、账号权限、启停与重启本轮仍单列待验证，不因单元文件生成而宣称通过。Windows 仅同步统一预设和角色规则，构建/运行库/安装与服务管理实际待验证。

程序更新的适用范围见[运行维护](ONE-CLICK.md#运行维护)。已有 Forward 的归属维护沿[原流程](../../docs/forward/configuration-authority.md)。历史部署的验证边界见[验证记录](../../docs/verification/统一构建与场景部署验证记录-2026-10-23.md)。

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
