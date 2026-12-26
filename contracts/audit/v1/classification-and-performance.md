# 日志分类与 HTTP 性能观测 v1

`classification.json` 是审计分类的唯一规则来源。按动作代码前缀和精确动作匹配，可同时属于多类；未匹配记录归系统类。列表不复制记录，过滤在服务端、原范围授权及分页之前执行。`category` 为 operation/event/security/performance/network/system；`level` 为 info/warning/error。等级依次判定：conflict 为 error；failed 为 error（任务池拒绝除外）；denied 或已登记警示动作为 warning；其他 info。分类和等级是查询时派生的视图，不属于旧记录规范字节，不改写旧摘要。

读取/CSV 原权限、实例范围权限与撤权栅栏保持。事件视图只包含已记录的领域审计，不开启或代替 SOE/点值历史。未知动作始终能在全部或系统视图读取。

HTTP 观测从已注册 API 路由处理器进入至同步返回或异步最终响应完成，用单调时钟计时，包含排队及业务处理，不含客户端网络传输。只使用注册的固定路由、方法、规范 UUID 请求关联及状态码，不读取查询、请求体、Cookie、令牌或响应内容。健康轮询和静态资源排除；不观测 WebSocket 消息或未注册路径。

全局窗口每 60 秒生成一条 `performance.http.window`，停止时刷新非空窗口；当次窗口只保存有界计数、均值、最大值及直方图分位上界。桶界限为 1/5/10/25/50/100/250/500/1000/2500/5000/10000/30000/86400000 ms。P50/P95/P99 为桶上界，不能称精确分位值。单窗口最多统计 1000000 个样本，超出计入 excludedCount；单耗时与窗口时长按 24 小时上限报告；单耗时触及上限的截取计数公开，原始窗口起止 UTC 另行保留。不同窗口的分位上界不可直接平均。

耗时至少 1000 ms 的请求进入 `performance.http.slow`，每窗口最多留存 20 条，其余计入 suppressedCount；慢请求队列与统计都在内存中。主线程每秒将已完成慢请求送到独立性能记录器，每 60 秒将汇总送入同一记录器，不在请求回调中执行文件/SQL。该记录器有独立 1024 条内存、4096 文件和配置字节预算，持久配置使用 performance 子目录；不足时拒绝并降级。未刷新窗口或未落盘数据不保证崩溃恢复。

性能事件为实例范围，actor=scada-runtime、module=performance，窗口 outcome=success 表示统计窗口完成；慢请求 outcome 按 HTTP 状态记录，不能证明设备动作结果。两类都沿用安全字段白名单、稳定 ID、可靠投递、实例审计授权及离线备份，不能把性能记录器积压误作业务审计缺口。

## Web 传输层统计

`performance.network.window` 由 SCADA 实例性能记录器每 60 秒和停止时采样，只写入有变化的快照。记录沿用实例性能事件的身份、权限与投递策略，`subjectId` 为 `web-network`，`context.sourceId` 标识一次成功监听。各字段均为十进制无符号 64 位整数字符串，快照不携带地址、请求正文、路由、查询参数、Cookie 或令牌。

| details 字段 | 含义 |
|---|---|
| `networkActiveHttp`、`networkActiveWebSockets`、`networkInFlightBytes`、`networkQueuedBytes` | 当前连接数、已预留的正文预算和已提交但未写完的有效载荷字节 |
| `networkPeakHttp`、`networkPeakWebSockets`、`networkPeakQueuedBytes` | 本次监听的各项峰值 |
| `networkRequests`、`networkBytesRead`、`networkBytesWritten` | 已分派请求数和网络层收发字节计数，含健康检查、静态资源和订阅相关流量 |
| `networkRejected`、`networkTimeouts`、`networkDisconnected` | 传输层拒绝、超时和断开累计次数，业务授权拒绝另按原 HTTP 窗口统计 |
| `networkResyncRequired` | 单点、点集和计算点订阅要求重新同步的累计次数，含排队空间不足而未送达的提示 |
| `networkIoWaitUs`、`networkApplicationWaitUs` | I/O 唤醒调度和应用线程投递的累计平均等待微秒数 |
| `networkP50Ms`、`networkP95Ms`、`networkP99Ms` | 从收齐 HTTP 头到应答写完或 WebSocket 握手完成的服务端耗时直方图分位桶上界，单位毫秒 |

连接峰值包括已预留的升级名额。统计以监听代次为界。相邻记录计数可求差，峰值、均值及分位值不可相减或跨窗口直接平均。分位桶在一秒内按毫秒划分，之后按两倍扩大。此数据不衡量浏览器渲染或设备执行时延。
