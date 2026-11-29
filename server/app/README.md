# 应用装配

公开头文件、命名空间和目标 `powercommscada_app` 保持稳定。实现按职责分组：

- `src/composition`：Application、启动配置、秘密解析、仓储和运行服务装配。
- `src/http`：HTTP / WebSocket API、会话及请求来源适配。
- `src/runtime`：跨领域运行协调、数据/恢复管线及生命周期服务。
- `src/main.cpp`：程序入口。

`BusinessRuntimeProfile` 提供诊断用模块清单。组合根完成实际服务启动后，健康报告中的 `module-lifecycle` 才显示就绪。

实时、历史和告警的路由与健康检查在 `src/composition` 下按领域装配。 `Application::registerRoutes()` 在原有业务条件下调用各领域装配，统一注册健康端点并定义 `data-pipeline` 汇总。启动、停机、队列排空和审计仍由组合根协调。

启动失败与正常停机共用按依赖顺序执行的清理。HTTP 和受管入口先关闭，再排空各队列并收集原有审计缺口。重启会重新建立运行期审计和批次处理对象，HTTP 路由沿用同一份注册。

健康检查随路由注册一次。分区历史检查采集本轮启动创建的指标，启动回退和正常停机均在关闭 Forward 入口后清除健康检查持有的本轮指标引用。

历史读写、检查点和事件恢复共用 MySQL 连接参数与凭据解析。各仓储在所属线程内打开连接，快照、历史写入和告警恢复沿用各自的事务。工程写请求共用 Origin、会话 Cookie 和 CSRF 校验，端点继续处理自身载荷、当前授权与业务提交。

计算运行时通过必需的 Loader 接收配置，MySQL 和秘密解析放在 `CalculationComposition`；点值 JSON 编码共用于 `server/realtime`。本轮没有把全部运行协调器迁出 app，也没有将目录分组变成新进程或独立库。后续拆分应按依赖和生命周期边界推进，避免仅为目录名新增抽象。
