# 固定业务实例启动状态（2026-11-25）

按 [ADR-0012](../../../docs/architecture/ADR-0012-安装确定业务与全量重装.md)，业务在 `install/bin` 安装器中确定并完成存储初始化，替代此前网页选择和空白重选。原生 `--instance` 必须传入安装业务 `--business forward|auxiliary|central`，创建使用显式 `--initialize-instance --initialize-only`。

`instance.sqlite` 记录实例 ID、设置、固定业务、版本 1、安装操作回执和运行阶段。启动核对当前业务、版本和参数；旧控制 schema、不一致业务或未配置状态拒绝启动，无升级或迁移。全新安装不得覆盖已有目录；删除由安装器在明确提示和正常停机后完成。

启动及失败监听器仅提供 GET `/api/v1/instance`、GET `/api/v1/web/business` 和只读状态页面。实例状态返回 `schemaVersion:"1"`、instanceId、business、version、phase、operationId、code；业务状态为 fixed，writable/reselectable/runtimeReady 均为 false，直到业务运行时接管监听器。状态接口不授予认证或设备权限。

不再注册 POST `/api/v1/instance/business`、POST `/api/v1/instance/start`、POST `/api/v1/web/business`、POST `/api/v1/web/business/reselect` 或 GET `/api/v1/web/business/operation`。旧网页或直接请求不能修改实例业务。登录页面只显示固定业务并提交用户名、密码；缺少固定业务时提示执行安装器。

forward 不读取平台 MySQL 配置或凭据，继续启动本机 SQLite 管理和独立执行进程。auxiliary/central 的独立数据库由安装阶段准备；启动只核验 UUID/端口/凭据绑定和实际服务就绪。数据库缺失不会自动新建。管理故障继续保留已应用的采集执行器；正常停止整个实例才停止相应执行进程和专属数据库。

三业务新实例的一致备份恢复、远程引导、Windows 及系统级服务未由本接口声明完成。工程发布、节点实际运行、现场控制与实例启动就绪分别核验。
