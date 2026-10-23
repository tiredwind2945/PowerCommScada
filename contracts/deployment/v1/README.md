# 场景部署配置与状态 v1

部署场景为 `forward`、`auxiliary`、`central`。角色组合固定：`forward/standalone` 仅 Forward；辅控或集控 `combined` 同机两组件、`center` 仅 Scada、`node` 仅纳管 Forward。未给角色时转发默认 standalone，辅控/集控默认 combined。场景选择不创建工程、授权或机器信任，也不改变既有 Forward 配置归属。

| 文件契约 | 用途 |
| --- | --- |
| [plan.schema.json](plan.schema.json) | `plan` 返回目录、操作、组件依赖要求及明确服务动作；`startsServices=false`、`modifiesDatabase=false`、`upgradeSupported=false` |
| [deployment.schema.json](deployment.schema.json) | 私有安装权威记录：场景、角色、组件、包身份、模式、安装/配置/数据目录、配置路径、服务名、安装时间与可选来源清单摘要 |
| [forward-runtime.schema.json](forward-runtime.schema.json) | Forward 启动适配：standalone 的监听/令牌文件引用，或 managed 的节点/归属/机器身份与 TLS 文件引用 |
| [runtime-state.schema.json](runtime-state.schema.json) | 私有用户态进程记录：PID、进程开始标记、包身份和进程就绪状态；不是工程或设备运行状态 |

`configRefs` 只允许 `forward`、`scada`、`scadaSecrets` 路径；记录不得含口令、令牌、证书私钥正文或环境变量秘密值。只包含已选组件适用的引用。SCADA 正式启动仍读取既有 AppConfig 与受保护机密来源；部署器不创建业务数据库、不执行迁移或初始化账号。

独立 Forward 只使用本地 SQLite 与管理鉴权。安装生成的纳管 Forward 配置默认 `allowFirstActivation=false`，TLS 凭据由部署者准备；缺少已应用快照时，仅由部署者明确核验后改为 true 才允许首次受控连接，`start` 不自动开启该选项。新节点缺少信任、准入或工程时须等待原中心流程，不能以“部署成功”报告工程已应用。combined 与 node 必须使用 managed 配置，forward/standalone 必须使用 standalone 配置，读取者继续检查跨文件场景一致性。

Linux 用户态进程操作核对 PID 及启动标记，不把复用 PID 当作所安装进程。`ready` 只描述进程就绪；设备通信、数据库可写、纳管、发布实际版本和业务健康由各服务原接口判断。状态输出须区分进程存在、进程就绪和 `pending-first-activation` / `not-assessed` / `stopped` 等业务状态。

首轮只支持新安装，不提供升级、回滚、自动数据库准备、场景转换或纳管接管。`mode=systemd` 的文件规则保留；其安装/配置/数据路径不能位于 `/home`、`/root`、`/tmp`、`/var/tmp` 或 `/run/user` 下，以免与单元的 ProtectHome / PrivateTmp 冲突。用户态临时测试路径不受此附加限制。实际服务注册与运行另行验收。Windows 实际安装与启动同样待验证。

`plan.requirements` 仅列已选组件的运行前置要求；`serviceActions` 列出组件、准确服务名、安装引用或注册单元动作，逐项 `startsService=false`。提供 `plan --package PATH` 时只读检查清单和摘要，并增加包身份、来源摘要、选定文件数/字节数与库清单；该路径不执行包内探针，不把运行要求写成实机验证结果。
