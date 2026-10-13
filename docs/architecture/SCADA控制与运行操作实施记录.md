# SCADA 控制与运行操作实施记录

日期：2026-10-13。依据需求 §7.5、附录 A/C5.4 与渐进实施 P6。Forward 已迁入本仓，服务与执行适配均在 `server/forward` 实施；SCADA 和 Forward 保持两个进程，Framework 继续外部版本化链接。本增量不关闭完整 P6/M2，也不改变模块成熟度声明。

## 已实施的纵向切片

- 工程工作区增加控制策略，按修订保存至多 64 个稳定操作目标，含唯一节点/逻辑点/来源绑定、动作、精确类型化参数范围和审批策略。目标保存使用目标/修订双 CAS、稳定操作 ID 和同事务审计；只有正式工程发布后才能进入运行目录。
- 运行工作区增加控制与操作页，展示已发布目标、当前值/质量、模拟标记及服务端动作能力。确认冻结完整目标、参数、版本、来源代次、命令 ID 和期限。显示点查询不提供控制授权；预览不执行动作。
- 中心控制默认关闭，开启仍只允许显式协商的隔离模拟执行器。人机会话的读取、请求、审批和取消各自鉴权；同一角色绑定同时满足动作、工作区和数据范围。当前只使用可信工程/逻辑点范围，不从设备显示引用推导祖先授权。
- 双人审批要求不同身份，绑定完整不可变请求摘要。保存审批、派发意图及状态和审计原子提交，发送前重新读取双方会话、账号和授权版本。禁止通过请求体声明批准或主体。
- 命令按工程/主体/幂等键及稳定 commandId 持久查证；同 ID 不同内容拒绝。同一节点/来源绑定的派发中、已发送或未知命令阻止新的派发。未知结果不自动重发或解锁，已开始派发的命令不能宣称撤回。
- Forward 经认证 TLS 接收版本化命令，校验当前工程、节点实例/TLS 代次、来源绑定/代次、类型/范围、审批、期限和至多 2 秒授权。有界工作池中执行独立 SQLite 模拟事务，执行前和提交前各经独立挑战请求中心重新核验双方当前会话/授权与运行条件，并再次确认连接/配置/授权期限；不延长原两秒授权。没有网络连接时不执行缓存授权。
- 模拟器只修改自己的模拟状态，不调用协议命令或普通 Publish，不改实时采集点。结果明确 `simulation:true`，至多记录 `protocol_completed`，不产生 `feedback_verified`。SQLite 写失败回滚绝不报告完成，提交不确定保持未知。

## 容量、恢复与运行条件

中心 HTTP 最多 16 在途任务、2 个工作线程；目标集合最大 128 KiB，命令请求最大 32 KiB。每工程最多 16 个未过期待发送/执行中命令，查询至多 50 条。当前输入须在线、当前修订/代次匹配，品质为 Good/Fresh、非 test/替代值，接收时标距当前不超过 30 秒；这是保守保护值，不构成容量或现场时效验收。

Forward 模拟任务最多 16 个排队/执行中、1 个执行线程。专用 SQLite 初始 schema `user_version=1`，只接受 0→1 或 1，其他版本拒绝；最多 100000 条命令，文件超过 64 MiB 拒绝新执行，不合并或覆盖命令记录。备份恢复只在停止模拟执行器且 SQLite 已关闭后复制完整文件；专项测试验证复制恢复后的幂等及故障回滚。

升级需先经受控迁移安装 MySQL v30；命令启动核对失败拒绝服务启动。配置默认 `control.enabled=false`。隔离验收需要同时开启中心身份/Forward 入站和 `control.enabled=true`，且本仓 Forward 使用显式 `--control-simulation-journal <path>`。该选项只适用于纳管模式，不会开放现场设备写入。两个产品 profile 均保留可独立部署能力；FORWARD 不链接 SCADA 控制/身份/业务持久化目标。

SCADA 启动在工作线程核对命令：派发中/已发送转结果未知，未发送且过期转过期；不派发恢复记录。MySQL v30、KingbaseES/DM v30 输入、Repository 和目标/命令历史/保存回执三种工程包记录同步。普通导入禁用目标、清节点；克隆重写稳定引用；完整备份命令强制归档，原审批不恢复执行资格。记录参与器不等于完整工程包/备份任务已经完成。

## 验证与边界

实际构建环境：Ubuntu 24.04 x86_64、GCC、Qt 6.10.0、CMake/Ninja。SCADA 与 FORWARD 两种 preset 均完成实际配置/构建。9 项精选 CTest 全部通过，包含领域、HTTP、授权挑战队列、包、模拟 SQLite，以及配置、授权、模块装配和 Forward 原有运行回归；独立 FORWARD 模拟持久化测试另行通过。16 项前端控制模型/渲染测试全部通过，涵盖精确 int64/decimal、受理未知原 ID 查证、会话字段过滤、能力/版本范围和预览禁用。

临时真实 MySQL 8.0.46 回归覆盖新 v30 首次/重复迁移、双 CAS/幂等、节点/点/绑定引用、审计失败回滚、同绑定互斥和重启未知；详见[控制仓储与工程包验证记录](SCADA控制仓储与工程包验证记录.md)。数据库夹具直接安装已发布基线的证据不替代生产发布验收。

最终授权挑战增量再次完成整链复验。真实 Chrome、临时 MySQL、独立 SCADA/Forward 和回环 IEC104 数据模拟器完成正式工程页保存/发布、运行页模拟申请、第二实际用户审批、发起者自审批拒绝、发送前取消、持久命令查证和输入值不被命令修改；最终原始浏览器证据位于 `/tmp/powercommscada-control-browser/evidence.json`，截图同目录；接口及浏览器证据见[控制与运行操作](../interfaces/控制与运行操作.md)。原最小闭环的采集/历史、配置替换、断线与双方重启继续通过。随机测试密码仅驻留临时环境，证据不包含凭据或授权令牌。

提交前将基线与本切片的暂存源码导出到独立目录再次验证：SCADA/Forward 构建、9 项精选 CTest、16 项前端测试、5 项真实 MySQL 仓储测试、FORWARD 依赖裁剪检查及完整双身份浏览器闭环全部通过。该快照不依赖其他未提交模块；原始浏览器证据位于 `/tmp/powercommscada-control-commit-browser/evidence.json`。提交检查同时补齐审计与 v1/v2 身份工程包权限枚举中的 `control.read`、`control.edit`，JSON 结构和枚举重复项检查通过。

复现命令：

```bash
QT_ROOT=/home/epacs/Qt/6.10.0/gcc_64 cmake --preset linux-scada
cmake --build --preset linux-scada --parallel 3
ctest --preset linux-scada --output-on-failure -R 'unit_control|control_simulation|unit_appconfig|unit_authorization$|unit_module_registry|powercommforwarder_runtime_tests'
python3 tests/tools/run_control_mysql.py --build-dir .build/linux-scada
python3 tests/tools/run_control_loop.py --build-dir .build/linux-scada --browser /usr/bin/google-chrome
QT_ROOT=/home/epacs/Qt/6.10.0/gcc_64 cmake --preset linux-forward
cmake --build --preset linux-forward --parallel 3
ctest --preset linux-forward --output-on-failure -R control_simulation
```

尚未交付/验收：现场 IEC104/IEC61850/Modbus 命令门面及选择后执行、上级系统主体的协议信任/请求关联控制入口、项目专用互锁条件、二次认证策略、独立反馈点验证、未知结果的授权人工核查/解锁、完整备份执行任务、国产库实测和容量/长稳。协议目标显式返回不支持；模拟成功不声明现场或生产控制能力。

首片目标引用限定为既有 IEC104 输入点的唯一采集来源绑定。`targetBindingId` 在本切片用于版本、来源代次与质量资格核验，不作为设备命令地址；现场控制需要另行冻结类型化命令绑定并接入外部 Framework 的版本化设备命令门面。
