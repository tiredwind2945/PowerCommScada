# SCADA 恢复能力协商修复与验证记录

日期：2026-10-13。关联 D3、C-FWD-06/07、T24/T59/T60，接续
[历史读取修复记录](SCADA历史读取授权修复与验证记录.md)中独立 SOE 专项失败。
本轮修复宿主协商，不关闭完整恢复、消费者 targetCommitted、P4/M2 或现场验收。

## 原因与修复

旧 ForwardSessionGuard 只看 Hello 是否声明协商标记，直接回显四项扩展能力，
没有核对中心是否装配宿主。独立事件验收只装配 ForwardIngress 与原始事件
inbox，没有告警边界持久器；重连后节点发送完整快照及已协商的 anchor，入口
拒绝并撤销会话，反复打断下一批事件和持久确认。50 条批大小不能证明数据丢失。

用未修复生产代码和仅增加安全计数输出的原故障测试复现：前两轮 200/400，
第三轮最终 **500/600**，128 次持久尝试、63 次 rejectedAlarmAnchors、
failed/pending 都为 0，最终无会话；Qt 2 passed / 1 failed，约 87 秒。
旧记录中的 450/600 保留当次结果，批次调度改变最终计数，不改写历史证据。

现在宿主扩展默认空，Welcome 仅返回 Hello 与实际支持集合的交集：

- IEC61850 资源/数据由身份服务与 Framework 运行模型适配可用性装配。
- 告警恢复由真实持久器和捕获管线装配；没有持久器即使声明也不协商。
- 模拟控制由显式开关与身份/控制服务装配；默认关闭。
- 非空扩展含双方协商标记；必需扩展在会话准入及双方准备前都核当前 Welcome。
- 停服和拥有线程中才能重配宿主，当前会话冻结，重新认证握手才换代。

未知中心扩展拒绝，未知 Hello 扩展不回显。未协商扩展消息仍拒绝；已协商的
真实持久失败仍关闭会话，不使用成功假回执跳过数据。旧九字段欢迎保持兼容，
基础 configFirstApply 沿原 Hello 准入；没有新增字段、协议版本、实体、迁移、
工程包记录或用户动作。控制仍走中心授权路径。契约见
[实际宿主能力协商](../../contracts/forward/v1/capability-negotiation.md)。

## 实际验证

环境：Ubuntu 24.04 x86_64、GCC、Qt 6.10.0、CMake/Ninja、真实 MySQL 8.0.46、
Chrome。所有数据库由脚本创建空临时目录/库，设备为回环 IEC104/MMS 模拟器。
SCADA 和 Forward 为独立进程，未访问既有业务库或现场设备。

```sh
cmake --build --preset linux-scada --parallel 3 --target \
  powercommscada_unit_forward_session_guard powercommscada_unit_forward_host_capabilities \
  powercommscada_unit_forward_tls_session powercommscada_unit_forward_iec61850 \
  powercommscada_unit_alarm_recovery_anchor powercommforwarder_capability_negotiation_tests \
  powercommforwarder_runtime_tests powercommforwarder_durable_event_queue_tests \
  powercommscada_integration_forward_event_delivery powercommscada_minimal_loop_fixture powercommscada-server
ctest --preset linux-scada --output-on-failure \
  -R '^(powercommscada_unit_forward_(session_guard|host_capabilities|tls_session|iec61850)|powercommscada_unit_alarm_recovery_anchor|powercommforwarder_(capability_negotiation|runtime|durable_event_queue)_tests)$'
python3 tests/tools/run_forward_event_delivery_mysql.py --build-dir .build/linux-scada
POWERCOMMSCADA_LOOP_EVENTS=1 python3 tests/tools/run_minimal_loop.py \
  --build-dir .build/linux-scada --browser /usr/bin/google-chrome --only-browser --alarms
python3 tests/tools/run_control_loop.py --build-dir .build/linux-scada --browser /usr/bin/google-chrome
python3 tests/tools/run_managed_iec61850.py --scada-build-dir .build/linux-scada
QT_ROOT=/home/epacs/Qt/6.10.0/gcc_64 cmake --preset linux-forward
cmake --build --preset linux-forward --parallel 3 --target powercommforwarder \
  powercommforwarder_capability_negotiation_tests powercommforwarder_runtime_tests powercommforwarder_durable_event_queue_tests
ctest --preset linux-forward --output-on-failure \
  -R '^powercommforwarder_(capability_negotiation|runtime|durable_event_queue)_tests$'
python3 tests/contracts/test_product_profiles.py --build-dir .build/linux-forward --source-dir . --profile FORWARD
python3 tests/contracts/test_product_profiles.py --build-dir .build/linux-scada --source-dir . --profile SCADA
python3 contracts/compatibility/verify_compatibility.py --framework-dir ../powercommframework
```

| 检查 | 本轮已取得结果 |
| --- | --- |
| SCADA 配置、选定目标构建 | 上述能力/事件/两服务目标通过；最终重新生成 Vite/Qt 内嵌资源、编译和链接同批目标通过 |
| SCADA 相关 CTest | 初次 8/8 通过，约 15.72 秒；最终正式重构建后 8/8 通过，约 16.25 秒 |
| 宿主与握手 | 默认空、双方交集、四扩展必需能力阴性矩阵、marker/旧欢迎、未知能力、停服换代和拥有线程；持久器有/无、未协商消息关闭、真实 TLS 快照后回执 |
| Forward 准备兼容 | 45 个测试调用及前后置通过；四扩展仅 Hello 声明但 Welcome 空/仅 marker 时 UNSUPPORTED_OPERATION，无实际版本或端点；基础首次准备保持 Ready 未生效 |
| 独立真实事件故障专项 | 初次及最终清理/析构顺序改动后均 3 passed / 0 failed / 0 skipped，约 23.99/23.90 秒；丢提交回执重试、提交前失败时强杀 Forward、中心离线后快照重连，原三轮 200/400/600 和 20 秒等待保持 |
| 600 条全量语义 | 序号 1～600、600 唯一 ID、200 点各三轮、原 bool/质量/绑定/修订与可信 UTC 毫秒 1/2/3；源时间与接收时间分别核验 |
| 事件确认与队列 | Welcome 仅 marker，rejected/failed/pending anchor 全 0；只读 SQLite 观察 queue=0、nextSequence=ackNextSequence=601，存在持久 checkpoint；78 次持久尝试为当次调度计数 |
| 生产告警装配/Chrome | 锚点真实持久化、原规则证据与输入/消费水位分开、双边界只读核对及两服务重启保留通过；7 条原事件历史、9 条唯一 SOE、Forward 队列空；撤销会话后四历史入口及恢复查询拒绝 |
| 显式模拟控制/Chrome | 正式草稿发布、认证协议完成、不同主体审批、自批拒绝、待发取消与重启通过；实时点未改变，缺少实际宿主时不协商控制 |
| IEC61850 生产装配 | 夹具适配随机引导口令/强制改密后真实 MySQL 与回环 MMS 通过，53 个 API 响应；HTTP 模型/SCL、授权发布、认证 TLS、current 点值及 SOE 持久确认、替换失败恢复与双方重启补发 |
| FORWARD 构建与专项 | 独立服务和三个专项构建通过，3/3 CTest 通过，约 12.80 秒 |
| 两产品依赖边界 | 实际 codemodel 传递依赖检查通过；Forward 不链接 SCADA 业务目标，非法第三 profile 拒绝 |
| 兼容摘要 | 初检发现旧工程 compact/advancedOnly 组件及新增两份 anchor JSON 的两项锁摘要过期；逐提交核对、两服务及浏览器回归后同步开发摘要，真实仓库锁检查通过 |

兼容同步只改 forwardContractSha256 与 sharedChannelUiSha256，另外三组原摘要
相符。`releaseBaseline=development-migration`、矩阵/包/协议版本不变，不能据此
宣称正式发布或独立滚动升级。夹具兼容测试和 Web 通道客户端另 2/2 CTest 通过；
真实锁检查单独执行，未把临时锁测试作为当前摘要证据。

独立 runner 固定回环/root、清除继承口令、限制运行时间并清理故障进程组；
SQLite 只读连接在测试线程创建/释放，不修改队列。提前失败时 Forward 保证停止，
入口线程池先等待再释放被捕获状态；completed 后显式 stop 的无会话不是故障。
最终复验还设置无效的继承 MYSQL_PWD，脚本清除后初始化、测试和停库均通过。

## 范围限制

SOE 仍仅 locallyPersisted，点值仍 received。600 条短测不证明全协议、完整告警
恢复、targetCommitted、国产数据库、断电/磁盘耗尽、现场互操作、容量或长稳。
单节点与模拟控制范围不扩展为生产控制许可，模块仍 Skeleton。

本轮后续验证中 MMS 隔离夹具首先因缺少管理员引导 SecretRef 失败，发生在
SCADA 启动、握手前，不能当作 MMS 能力通过。已按当前身份夹具补生成口令及
首次改密流程后重新验收通过，初次受限登录零工作区、改密后重登解除限制也有
断言；未打印口令。测试声明析构顺序调整后，并行 ScreenEditor 改动曾引用尚未
落盘的 Layout25dDialog.jsx，导致一次 Vite 重编译失败；对应文件写入完成后，
上述所选正式目标重新构建全部通过。期间最终事件测试源单独编译、链接和真实
600 条复验通过；最终正式构建也重新编译该测试。图形新功能另行验收，本记录
只覆盖宿主能力、原事件交接、模拟控制与 MMS 的明确范围。
