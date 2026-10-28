# 配置归属维护

> 2026-10-11 单仓迁移：此维护流程随 Forward 服务迁入本仓，CLI 参数、归属文件和持久格式保留。源码在 `server/forward/`，交付工具在 `packaging/forward/`；合仓不自动切换部署归属，不自动迁移现场数据。下文已有验证描述保留原增量语境，当前构建见 [Forward 模块说明](README.md)。

`authority.json` 的 schemaVersion 为 1，记录模式、SCADA 归属 ID、节点、快照路径、代次及操作者/原因/操作系统用户/时间。记录与审计以 0600 原子写入；上限 1024 次变更和 1 MiB，达到上限拒绝变更、不删审计。摘要用于损坏检测，不是防本机管理员篡改的签名。

纳管运行的原始观测离线保留量属于部署资源配置，不改工程权威或 `authority.json`。现有完整纳管启动命令可追加 `--observation-max-records 2097152 --observation-max-bytes 2147483648` 作为5分钟目标的预算配置（该时长尚未完成验收）；未指定时仍为65536条/64MiB。只允许十进制数，分别取1..2097152和65536..2147483648；该配置不允许用于下文 `--authority-action`、本地管理或本地工程运行。它只改变未确认记录的持久保留预算，不改变待写内存或传输窗口。

参数和 SQLite 主库页防护上限会记录在启动日志中，字节参数按记录规范编码合计，不能当作数据库文件或总磁盘上限。WAL、SHM、页/索引开销和备份另需空间；即使采用相同参数，支持的离线时长仍须连同已有积压与恢复期间输入实测。调整后重开保留全部未确认数据，超新预算明确报告并阻止新的普通记录，不截断旧库；原捕获仍可按持久确认排空。显式设置预算而队列初始化失败时进程退出。详细定义见[原始观测保留预算](../../contracts/forward/transport-v2/recovery-observations.md#节点离线保留预算)。

部署管理员负责维护授权、停服窗口及 SCADA 登记的停用/变更。CLI 不授予 SCADA 账号权限，不自动撤销中心端节点，不因失联自动解绑；没有 force 或远程接管 API。每个命令均须使用运行服务的同一操作系统账户，持有数据目录锁。请先停用自动拉起策略并停止服务，再备份完整数据目录；不要仅复制运行中的 SQLite 文件。

## 首次与旧部署迁移

空目录首次启动登记所选模式。预置管理 token 不影响空部署。已有数据库/快照而无归属记录时，启动拒绝服务；须核对现有归属，使用新程序显式迁移。以下为运维示例，不由构建/测试执行：

```sh
# 原本地部署；明确认可恢复原有效工程。
sudo -u powercomm /opt/powercomm/current/bin/powercomm-launch \
  --authority-action migrate-local --data-dir /var/lib/powercomm \
  --authority-expected-generation 0 --authority-actor operator-id \
  --authority-reason '已核对原本地工程及停服备份'

# 原纳管部署；快照须有效且属于 node-1。
sudo -u powercomm /opt/powercomm/current/bin/powercomm-launch \
  --authority-action migrate-managed --data-dir /var/lib/powercomm \
  --managed-snapshot /var/lib/powercomm/applied.json \
  --managed-node-id node-1 --managed-authority-id scada-main \
  --authority-expected-generation 0 --authority-actor operator-id \
  --authority-reason '已核对 SCADA 登记、节点归属和原生效快照'
```

迁移只登记归属，不启动工程或连接设备。之后按原模式启动；纳管启动必须带相同 `--managed-authority-id`，该部署标识不替代 TLS 验证。快照须直接位于 `--data-dir` 且不是软链接；未指定数据目录时取快照所在目录。恢复须成套恢复归属、配置、事件数据并保留原路径和拥有者，不能只恢复数据库、删除归属文件或改为另一个数据目录来绕过检查。旧无快照中断部署或损坏归属须从可信完整备份恢复，不提供跳过校验的迁移。

## 停服接管与解绑

以 `--authority-action status --data-dir ...` 查看模式和 generation，再使用实际代次。正在运行或锁被占用、代次错误时不修改记录：

```sh
# 本地 generation=1 → SCADA 接管；快照文件必须不存在。
sudo -u powercomm /opt/powercomm/current/bin/powercomm-launch \
  --authority-action enroll --data-dir /var/lib/powercomm \
  --managed-snapshot /var/lib/powercomm/scada-applied.json \
  --managed-node-id node-1 --managed-authority-id scada-main \
  --authority-expected-generation 1 --authority-actor operator-id \
  --authority-reason '已批准节点交由 SCADA 管理'

# 纳管 generation=2 → 解除归属；准确复述当前 owner/node/snapshot。
sudo -u powercomm /opt/powercomm/current/bin/powercomm-launch \
  --authority-action release --data-dir /var/lib/powercomm \
  --managed-snapshot /var/lib/powercomm/scada-applied.json \
  --managed-node-id node-1 --managed-authority-id scada-main \
  --authority-expected-generation 2 --authority-actor operator-id \
  --authority-reason '已获部署管理员授权并停用对应 SCADA 登记'
```

接管不恢复旧纳管快照，首次应用仍经 SCADA 授权 Prepare/Activate。解绑后本地启动事务清除旧 active/previous/validated，并保留草稿与历史；须在 Web 重新校验和应用才连接设备。错误启动参数不会恢复旧本地工程。

每次切换使用 `events-authority-<generation>.db`；若目标库或 WAL/SHM 已存在则拒绝切换，保留其证据。旧队列文件原地保留供核查，不删除未确认事件、不跨归属上送。旧队列后续处理须另行授权，不能改名冒充新队列。备份必须包含所有事件库与归属日志。

本增量以真实子进程/回环 IEC104 验证跨重启、SIGKILL 锁恢复、显式迁移、错误归属、损坏记录和解绑重应用。systemd 脚本已适配，但这次未重跑真实 systemd、断电或现场运维迁移验收。
