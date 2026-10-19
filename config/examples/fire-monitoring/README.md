# 消防 IEC104 只读监视参考

本轮用户确认：消防只监视，不操作，采集复用 IEC104，点表参考仓库已有站点资料。正式设备页面按明确角色与逻辑点绑定显示通信、火警、监管、反馈等；不会按设备名称自动补配未提供状态。

`huaian-reference.json` 从外部 Framework 测试资料 `tests/data/stations/怀安变/怀安变.xlsx` 的“遥信”表第120～236行只读提取117条消防记录，保留原名称、RTU编号、Excel行号与文件SHA256。原件不修改。没有遥控/遥调输出。

原表仅有 RTU/名称两列。JSON 中的角色是本次逐行核对的测试映射，IOA=10000+RTU、TypeID=30、CA=1、布尔极性、SIM-L1回路及模拟防火区域都是隔离模拟参数，不能直接作为现场生效点表。主机仅提供通信，不补造主机总火警；声光遥信测试为反馈，气体监管测试为监管，不转成火警。

隔离环境使用原生 MySQL 8、正式 SCADA、独立 Forward 与实际 IEC104 TCP 模拟器，全部仅监听回环地址。先构建 `powercommscada-server`、`powercomm-forwarderd`、`powercommscada-migrate-mysql`、`powercommscada_auxiliary_demo_simulator`。

```bash
python3 tests/tools/run_auxiliary_demo.py start --scenario-profile fire-monitoring --state-dir runtime/fire-monitoring-local --http-port 18219
node tests/tools/fire-monitoring/verify.mjs runtime/fire-monitoring-local
python3 tests/tools/run_auxiliary_demo.py stop --scenario-profile fire-monitoring --state-dir runtime/fire-monitoring-local
```

每次首次验证使用一个新的私有 state-dir。脚本拒绝覆盖其他情景及未完成的组态；只有已核对的相同已发布修订允许重启。账号、证书和数据库密码仅保存在私有 runtime，勿提交。控制配置为 disabled，Forward 不启用模拟/协议控制日志，不建立控制目标。所有业务写入通过正式授权工程API、双CAS和显式发布，SQL仅用于私有数据库初始化/迁移。

测试覆盖角色状态、明确告警极性、原始SOE、坏品质、设备连接中断与重连；事件查询复用正式客户端的当前授权与目录前后复核。它不验证现场接口、RTU到IOA换算、实际0/1语义或消防物理动作。
