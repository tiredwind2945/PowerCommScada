# Forward 事件原始输入持久交接（2026-09-26）

## 当前实现

Forwarder 的 SQLite 事件队列经认证 TLS 发送 EventBatch；SCADA `ForwardTlsSession` 按会话范围、声明能力、当前修订和大小验收，`ForwardIngress` 限制每会话一批、全局最多 16 个待持久任务。数据库工作在工作池，网络线程不执行 SQL。

生产 `Application` 根据每条事件的 `effectiveConfigRevision` 查询该节点已发布历史点表，并校验点 ID、绑定、通道和类型。只接受当前实现能产生的 pointTransition；设备/通信事件仍未接入。历史修订读取是显式只读选项，默认当前值读取仍要求当前 activeRevision。

MySQL `MySqlEventInboxRepository` 把 `event_inputs` 与 `event_input_streams` 作为同一事务：保存原事件、稳定 ID 去重与连续水位，重复事件须匹配内容，不允许单靠旧序号跳过核对。批次中后续事件冲突回滚前面的插入；提交结果未知时不回执，重连后重试同一稳定批次。输入及检查点提交成功才发 `locallyPersisted`；Forwarder 校验当前认证实例、会话代次、流和精确已发送水位，再提交本地清理。`received` 不能清理。

原始 sourceTime、receivedTime、品质、原有效修订、原生标识与 origin 均保留。这里不订阅或执行告警、通知、控制等业务消费者，不宣称 `targetCommitted`；不能按发送端自报 origin 触发动作。点值流仍是 received + 重连全快照，事件缺口拒绝并保留发送队列，尚无运维授权跳过缺口入口。

迁移 v17 增加流和事件输入表，提供 MySQL/Kingbase/达梦 SQL。MySQL 8.0.46 已实测；其他两库仍仅迁移输入，不能宣称实库支持已验收。`event.inputs` 完整备份参与器按页保留稳定身份并校验线格式；工程导入和克隆丢弃运行输入，完整恢复须按序经仓储重建去重水位，不能单独恢复领先检查点。完整业务包任务本身仍遵循项目既有交付边界。

## 实测

- 临时真实 MySQL 8：迁移及重复迁移、事件首次提交、重复提交、内容冲突、序号缺口、批次事务回滚、关闭连接后读取、备份记录往返及克隆隔离。
- `powercommscada_integration_forward_event_delivery`：实际 IEC104 源 → 独立 Forwarder → SCADA TLS 入站 → MySQL。200 个 TI=30 点、3 轮共 600 条 SOE；提交后注入回执丢失、注入持久化失败、Forward SIGKILL/恢复、入站停止/重开，不增加重复事件。核对 CP56 毫秒与原有效修订。
- `minimal_loop.cjs` 的 events 模式：使用实际生产 SCADA 进程与 Chrome 页面做首次发布、失败回退、二次发布及双方进程重启；原始 SOE 写入 MySQL，发送队列在持久确认后排空，源时标 345 ms 保持不变。恢复/回退沿用已有二次发布增量，未替换其测试。
- 联调修复 Framework/app 在站端时区候选比较中截断毫秒的问题；新增 1/345/999 ms 与夏令时重复时段回归，App 两套测试通过。

复现（需已安装 MySQL 8、Qt QMYSQL、Chrome，且先构建最新 Forwarder）：

```sh
cmake -S . -B .build/linux-framework-validation \
  -DPOWERCOMMFORWARDER_TEST_EXECUTABLE=../powercommforwarder/.build/linux-ci/src/powercomm-forwarderd
cmake --build .build/linux-framework-validation
python3 tests/tools/run_minimal_loop.py --build-dir .build/linux-framework-validation --events --browser /usr/bin/google-chrome
```

构建目录应已有 Qt6/Framework 配置。脚本只创建和关闭临时独立 MySQL 数据目录，不使用运行中的业务数据库。首次环境缺少 Playwright 浏览器缓存时显式指定本机 Chrome，不联网安装依赖。

systemd 部署、包摘要与总体验收记录由 Forwarder 的 `docs/acceptance/managed-systemd.md` 管理。以上是单节点原始输入持久交接，不能关闭完整告警/历史消费恢复、真实工业设备或 7×24 稳定性门槛。

## 提交范围

本次事件提交包含仓储、迁移、TLS 入站、备份记录编解码及独立事件测试。上述浏览器联调还使用工作区中另一任务的首次/二次发布与最小闭环脚本；这些混合文件保留在工作区，不纳入此次事件提交。独立事件测试要求专用空库名以 `powercommscada_events_` 开头，并设置 `POWERCOMMSCADA_TEST_MYSQL_DATABASE`、`POWERCOMMSCADA_TEST_MYSQL_PORT`、`POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION=1` 后运行 `powercommscada_integration_forward_event_delivery`。
