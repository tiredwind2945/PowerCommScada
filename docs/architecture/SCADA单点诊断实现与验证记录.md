# SCADA 单点诊断实现与验证记录

日期：2026-10-13。对应需求 REQ-DIAG-01/02/05/06 的受限只读部分及 P6。
本增量沿当前控制、告警和正式采集转发链路继续建设，不关闭完整 P6/M2，
`diagnostics` 模块成熟度继续为 `Skeleton`。

## 已实施

- `server/diagnostics` 新增单点诊断领域服务，注入已发布配置和运行观测，核对稳定点、
  来源绑定、通道、节点、版本、来源/会话代次。唯一启用来源才读取节点；来源缺失、
  全禁用和多启用来源明确返回，不猜测归属。
- `GET /api/v1/diagnostics/point` 复用运行目录的一致性已发布快照及基线核验，按
  同一角色绑定同时满足维护工作区、诊断读取和点范围。配置读取后与最终基线检查后
  重读当前会话；读取/观测/基线检查期间撤权或失效不返回原结果。
- 中心已发布、Welcome 期望、Hello 本次连接声明和可信点快照四种版本分别呈现。
  失联可保留陈旧观测，未完整同步或身份/版本/代次不符不标当前；连接声明不等于
  最新实际配置状态核查，也不等于物理设备反馈。
- 响应只含查询点及其已发布来源的诊断元数据，没有点值、其他点、设备地址、凭据或
  全节点统计。品质、源时间与接收时间分开保存/显示，缺失源时间保持 null；64 位
  代次/序号/原始品质位和秒数使用十进制字符串。
- 正式 `/diagnostics` 在原工程范围审计前装配手动查询页。条件、工作区、会话代次
  变化清空旧结果并取消在途请求；晚到响应不能恢复旧结果或退出新的会话。
- 新诊断目录纳入 Qt Web 资源构建依赖，变更模块实现会重新构建并内嵌最新资源。

没有新增持久实体、库表、迁移、工程包记录、工作区或产品 profile。Repository 的
创建/查询/基线检查/销毁同属任务线程，Forward 连接和分区在 owner 线程读取，
只向 worker 交付领域观测及不可变快照，不透出协议对象或数据库连接。

## 预算与语义

HTTP 至多 16 在途、2 个工作线程，20 秒协作式响应预算；数据库查询保留既有运行
目录行数及语句预算，不能把 deadline 描述为强制中断驱动内 SQL。运行观测等待
最多 2 秒，适配失败/超时返回 503，不假报离线。配置来源最多 64 个，响应最多
128 KiB。所有成功/失败响应禁止缓存。

`current` 只说明此次点分区观测在来源/版本/会话上下文中同步且 Fresh；有效性为
Bad、测试/替代标记或不可信/缺失源时间仍独立显示。它不声明设备此刻在线、周期
更新、可控制、持续订阅或容量保证。页面没有自动重试、轮询或节点本地管理入口。

## 实际验证

环境：Ubuntu 24.04 x86_64、GCC、Qt 6.10.0、CMake/Ninja、MySQL 8.0.46、
真实 Chrome。使用新建临时 MySQL datadir/业务库、独立 SCADA/Forward 和回环
IEC104 模拟器，未联系既有业务数据库或现场设备。

```sh
QT_ROOT=/home/epacs/Qt/6.10.0/gcc_64 cmake --preset linux-scada
cmake --build --preset linux-scada --parallel 3 --target \
  powercommscada_unit_point_diagnostics powercommscada_unit_point_diagnostics_http_api \
  powercommscada_minimal_loop_fixture powercommscada-server
ctest --preset linux-scada --output-on-failure -R point_diagnostics
python3 tests/tools/run_point_diagnostics_loop.py --build-dir .build/linux-scada --browser /usr/bin/google-chrome
python3 tests/contracts/validate_point_diagnostics.py /tmp/powercommscada-diagnostics-browser/evidence.json
python3 tests/contracts/test_product_profiles.py --build-dir .build/linux-forward --source-dir . --profile FORWARD
cd web
npm test
npm run build
```

| 验证 | 结果与范围 |
| --- | --- |
| 实际配置/编译、Qt 内嵌 Web | 通过，服务与正式测试夹具使用新诊断资源 |
| 精选 CTest | 3/3 通过；领域 Qt 26 passed、HTTP Qt 43 passed（均含前后置），Web 20 项 |
| 领域 | 源时间缺失/精度、完整 64 位元数据、无点值/其他点、禁用/歧义、离线/待同步、九种上下文差异及九种非法元数据拒绝 |
| HTTP | 同绑定动作/工作区/范围、15 项畸形请求/凭据条目、读取/观测/基线三阶段撤权与会话失效、换版 409、失败 503/离线 200、16 在途、停止/恢复和连接线程归属 |
| 全量 Web | 505/505 测试通过，生产 Vite 构建通过；诊断取消/epoch/401/403/范围/当前声明/精确元数据/文本转义专项通过 |
| 临时实库及真实浏览器 | 正式页面受权读取中心来源与四种版本，缺点清旧结果；Forward 断线保留陈旧观测；二次发布跟随新基线，两服务重启后退出会话拒绝诊断读取 |
| 生产响应契约 | 当前、离线、换版三份实际响应通过本地 v1 schema，范围与无点值检查通过；原始响应未存凭据 |
| FORWARD 依赖闭包 | 现有实际配置目标图与未知 profile 拒绝检查通过，不链接 SCADA 诊断/身份/业务目标；未重做完整 FORWARD 运行验收 |
| 格式 | `git diff --check` 通过 |

浏览器同时重新跑通既有最小链路：登录/草稿、首次授权发布、采集/HTTP/WS/历史/
检查点、失败替换回滚、成功二次发布、双方重启和退出会话影响存量订阅。资料写入
`/tmp/powercommscada-diagnostics-browser`，测试结束关闭进程并删除临时数据库。

## 尚未交付的范围

统一 SCADA/Forward/数据库/资源健康与容量汇总，设备入口及告警/历史/画面/转发
去向全链路，日志与有限报文窗口，白名单网络测试/通道动作、诊断任务中心及诊断包
仍需后续切片。真实现场、KingbaseES/达梦、性能/72 小时长稳未在本轮验收。
没有把只读来源核对当作完整诊断、完整控制、工程包/备份或产品 Web 统一裁剪完成。

本轮只读审查另发现既有 `server/app/src/HistoryQueryHttpApi.cpp` 的普通/事件查询及
多点趋势在后台读取结束后直接返回，缺少本诊断入口采用的返回前当前会话重核。
此为既有历史模块独立待修项；应补读取期间撤权回归，再统一修复该读边界，本轮
诊断测试不能替代历史查询的授权验收。

后续同日增量已修复该历史读边界并完成专项验证，见[历史读取授权修复记录](SCADA历史读取授权修复与验证记录.md)。上段保留发现时的语境；新记录另列独立 SOE 故障专项本次未通过的范围。
