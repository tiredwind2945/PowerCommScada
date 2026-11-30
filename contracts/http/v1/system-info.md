# 系统信息（Linux 首版）

`GET /api/v1/system/info` 与 `GET /api/v1/system/metrics?window=5m|15m` 是只读、实例级的浏览器会话接口，均返回 `Cache-Control: no-store`。metrics 缺省使用 15m；不接受其他参数、重复参数、请求体、客户端路径或 PID。无效参数 400，无会话/过期会话 401，无权限 403，身份后端不可用/租约失效/超过 8 项在途请求 503。错误不返回主机资料。

权限 `system.info.read` 与 `workspace.engineering.enter` 或 `workspace.diagnostics.enter` 必须在**同一条有效的工程级完整范围绑定**上；设备或点级绑定不授权查看实例。沿用现有实例日志权限的工程绑定容器，不新增 ScopeType。每次请求通过认证工作线程重新读取 SQL 中的当前身份、角色和会话，并核验授权租约。Web context 的可选布尔值 `systemInfoReadable` 仅控制入口，不能替代接口授权。

迁移 58 仅为仍持有 `deployment.manage` 的 `builtin-administrator` 角色补齐执行及委派动作，并递增相关账号授权版本。恢复后已缩减为身份管理的管理员和普通角色均不自动扩权。新实例内置管理员由既有 bootstrap 的完整权限目录获得该动作。

## 响应

公共字段：`schemaVersion: "1"`、`generation`（本次采集运行 UUID）、`status: pending|ok|unavailable`。首次采样前 `latest` 为 null，不能按 0 显示。探测失败时 status 为 unavailable 并携带中文 reason，已采样的数值保留其原始时间和年龄。

info：

- `sampledAt` 为 UTC ISO 时间；`system` 包含 hostname、os、kernel、architecture、environment（physical/virtual/container/unknown）、observationScope（os-visible/container-visible）、开机时间与运行秒数、可读取的 cgroup v2 配额。
- `cpu` 包含型号、插槽/核心/逻辑处理器数和系统 1/5/15 分钟负载；没有可靠拓扑时为 null，不推断核心数。
- `memory` 包含总量、可用、已用和交换空间；占用口径为 MemTotal − MemAvailable。
- `temperature` 为可用温度列表，或 `status: unavailable` 和中文 reason。
- `dataDirectory`、`logDirectory` 取服务端已配置目录；无配置时不把程序安装分区假冒成数据分区。

metrics：

- `sampleIntervalSeconds: 5`、`windowMinutes: 5|15`、`startedAt`、`observationScope`、`sampleAgeSeconds`。
- `latest`：最新 CPU 百分比、内存、文件系统、块设备、网卡与本部署进程。各读取项携带状态/原因；文件系统含实际挂载点、设备、用途（data/logs），同设备绑定挂载合并为一行。`dataFilesystemId` 指向数据目录实际所在的文件系统。
- `samples`：最多 180 条，仅保存趋势数值：sampledAt、ageSeconds、cpuPercent、memoryPercent、diskReadBytesPerSecond、diskWriteBytesPerSecond、networkRxBytesPerSecond、networkTxBytesPerSecond。窗口和 ageSeconds 按单调时钟计算。
- 容量和累计计数使用十进制 uint64 **字符串**；速率与百分比为 JSON number 或 null。CPU 整机百分比 0..100；进程 CPU 以一个逻辑处理器为 100%，多线程可超过 100%。网络总计排除回环，磁盘总计排除具有下层设备的聚合设备，以免叠加计算。
- 首次采样、计数回退、设备/进程身份变更、超过 15 秒的采样间隔均不计算速率，返回 null。缺口不连线、不补零。超过设备/文件大小上限设置 `truncated: true`。

## 采集与生命周期

每个服务实例一个五秒调度器、180 点内存缓存；请求只鉴权并读缓存。探测使用当前服务二进制的内部只读模式，无 root、shell 或额外安装依赖。普通采样和文件系统容量各一个独立子进程槽，单轮上限两秒、512 KiB 输出；未回收的超时子进程占用原槽，不能继续堆积。容量超时不会阻止 CPU/内存快照更新；停止后终止探测，重新启动使用新 generation 清空趋势。

文件读取每项不超过 1 MiB，文件系统最多 32、块设备/网卡各 64、温度 32、服务进程 16、进程身份扫描最多 4096。只读取固定的 proc/sys 源与服务配置目录。Forward 必须是本机、与 Scada 同一已安装二进制目录的可核验可执行文件，并且 `--data-dir` 精确匹配标准部署中 Scada 数据目录旁的 forward 目录；无法证明同一部署时不列出，不枚举其他应用进程详情；PID 启动计数用于隔离复用。

容器明确展示当前命名空间可见视图，系统计数可能仍为宿主机计数；可识别的 cgroup v2 限额单列，不将其冒充物理硬件或自动归一化占用率。虚拟化无法可靠识别时保留 unknown。第一版不提供 Windows、长期历史、告警阈值、主机操作、SMART、硬件控制或导出。


辅控和集控的 `GET /api/v1/system/metrics` 可附带 `historyCleanup`。字段包括 `state`（`disabled|idle|running|blocked|reconciling`）、`reason`、`sampledAt`、可选 `lastSuccessAt` 和十进制字符串 `overdueSeconds`。逾期时长按最近的后台扫描报告。可选 `mysqlDisk` 包含 `state`（`ok|warning|critical|unobservable`）、可观测时的 `availablePercent` 和十进制字符串 `availableBytes`。本机托管 MySQL 的实际数据卷可用空间低于 15% 时预警，低于 5% 时标严重。
