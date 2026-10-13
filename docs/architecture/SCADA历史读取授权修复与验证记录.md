# SCADA 历史读取授权修复与验证记录

日期：2026-10-13。负责人：待分配。对应同绑定授权、逐次 API 核权及撤权边界，
关联 T50 和既有历史查询切片。修复上一轮[单点诊断记录](SCADA单点诊断实现与验证记录.md)
中发现的读库后授权窗口，不关闭完整历史、P4/P6 或 M2，不提高模块成熟度。

## 改动与原因

旧 `HistoryQueryHttpApi` 仅在查询入队前认证，后台读取完成后直接返回普通样本、
事件样本或多点趋势。查询期间退出会话或撤权不能影响该在途结果；初次认证的
主线程 continuation 也未计入查询容量，reader 异常可能使 Future/名额无法结束。

现在普通历史、事件历史、raw 趋势和 preserveBreaks 趋势都进入同一个有界任务：

- 受理起占用名额，读库前与返回前独立重读当前会话、用户和授权，按当前 UTC
  检查有效期。每点要求同一角色绑定同时具备 `history.read` 及工程/点范围。
- 多点的每个后续点读取前再核完整请求点集；任一点失权不继续读取其他点，
  整次拒绝，不返回已读点的部分样本、series、游标或扫描计数。
- 最终授权覆盖成功、空页、存储错误、无效行、reader/序列化异常以及缩减预算
  的 409/422，不回退到初始授权。会话失效/过期 401，活动会话失权 403，认证
  不可用/超时/过旧/内部版本不一致 503。
- 认证 Future 在工作线程直接有界等待，不依赖回 HTTP/主线程；RAII 擦除令牌和
  归还名额，停止、失败与异常均结束请求。
- 高级单点/事件历史“下一页”先捕获请求游标，再清可见旧样本/续读位置。403、
  503、网络及响应异常不保留上一页表格/图表或旧游标；generation 仍拒绝迟到结果。

正式 DataBrowser 历史侧栏已有取消/序号、会话代次与失权清理，成功响应格式未改，
无需新页面或字段。历史查询/分页/类型、独立源与接收时间、旧修订 provenance、
稳定事件游标及两种趋势缩减规则继续使用现有 v1 schema。

契约见[历史读取授权边界](../../contracts/http/v1/history-query-authorization.md)。
共用 16 在途、2 工作线程，每次认证等待最多 2 秒，总响应预算 20 秒包含排队；
预算不强制中断驱动内 SQL，语句/连接超时仍沿部署配置。没有新增持久实体、迁移、
包记录、权限、用户写动作或控制路径。Repository 仍在读取线程创建/使用/释放。

## 实际验证

环境：Ubuntu 24.04 x86_64、GCC、Qt 6.10.0、CMake/Ninja、MySQL 8.0.46 和
真实 Chrome。临时 MySQL 与回环 IEC104 模拟器，未访问现有业务库或现场设备。

```sh
cmake --build --preset linux-scada --parallel 3 --target \
  powercommscada_unit_history_query_http_api powercommscada_unit_authentication_http_api \
  powercommscada_unit_history_trend_reducer powercommscada_minimal_loop_fixture \
  powercommscada_integration_forward_event_delivery powercommscada-server
ctest --preset linux-scada --output-on-failure \
  -R 'unit_history_query_http_api|unit_authentication_http_api|unit_history_trend_reducer|web_ops_monitor|web_data_(client|live|poll|model)'
POWERCOMMSCADA_LOOP_EVENTS=1 python3 tests/tools/run_minimal_loop.py \
  --build-dir .build/linux-scada --browser /usr/bin/google-chrome --only-browser
```

| 检查 | 本轮结果 |
| --- | --- |
| 配置/编译与 Qt 正式内嵌资源 | 通过 |
| 精选 CTest | 8/8 通过；新历史 HTTP Qt 138 passed、既有认证/HTTP Qt 18 passed、趋势缩减 Qt 9 passed，均含前后置 |
| 读中授权回归 | 四入口的撤权、失效/过期、权限版本、认证失败/过旧/未来/缺失时间；空结果/存储失败/无效行/异常与失权组合，原409/422被最终403覆盖；多点失权不继续下一读取 |
| 生命周期/容量 | 认证超时拒绝、16在途、异常释放、停止/恢复、初认证等待中不泵主线程仍能停止，连接/读作用域同线程创建销毁 |
| 历史兼容 | 普通/事件分页，完整64位字段，原类型/品质、独立时标/原修订，raw和preserveBreaks正常及预算错误 |
| Web | 数据浏览4组共26项通过；高级普通/事件共8种下一页失败及迟到响应清理回归通过 |
| 临时 MySQL＋Chrome＋两个独立服务 | 正式登录/草稿/发布、HTTP/WS/事件历史/检查点、替换失败回滚、二次发布、双方重启及存量订阅撤销通过；5条原事件历史无重复实时历史，7条唯一SOE及空Forward队列 |
| 真实会话退出 | 普通/事件历史、raw/preserveBreaks趋势均401，无samples/series/cursor/scannedCount |
| 格式 | `git diff --check` 通过 |

读取期间撤权的可控时序验证使用注入仓储和身份后端及真实授权内核，不能冒充真实
数据库强制延迟下的并发撤权验收。真实浏览器验证正常链路与退出后拒绝；未覆盖
现场、国产库、长稳/容量或所有模块的返回前授权。

## 独立 SOE 专项失败与后续复核

额外执行 `run_minimal_loop.py --only-browser --events` 会先运行独立
`EventDeliveryTest::durableEventsAcrossTlsLossAndProcessRestart`。该用例前两轮已达
200/400，第三轮离线恢复最终观察为 **450/600**，在
`tests/integration/test_forward_event_delivery.cpp:142` 失败（Qt 2 passed / 1 failed，
约87秒，浏览器尚未启动）。这次结果单独登记，不宣称所有事件专项通过。

该测试只装配 ForwardIngress、原始事件 inbox、模拟设备及独立 Forward，未启动
Application/身份/历史 HTTP，不调用本轮 `HistoryQueryHttpApi`。50 条正好是
ManagedEventSender 单批大小，不能仅据450断定另外150条丢失或SQLite已清理。

静态审查发现测试没有装配 AlarmAnchorPersister，但当前握手会协商
`alarmRecoveryAnchorV1`；完整快照后的 anchor 可触发入口撤销会话。这是待运行
确认的候选原因，尚未证明根因或修复。后续优先捕获 rejectedAlarmAnchors、Forward
输出、SQLite剩余事件、ACK/下一批水位，再核对按实际宿主能力协商；不改写旧的
600条历史验收记录，也不由正常浏览器7条SOE替代该故障专项。

2026-10-13 后续已用未修复生产代码复现反复拒绝锚点，修复实际宿主协商后取得
独立 600/600 及 SQLite 空队列/确认水位 601 的新证据，详见
[恢复能力修复记录](SCADA恢复能力协商修复与验证记录.md)。本节 450/600 保留
当次事实；后续通过不回写本轮原失败，也不关闭完整 D3。
