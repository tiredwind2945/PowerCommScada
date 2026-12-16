# 控制 v1

2026-10-23 当前增量为[有限协议场景](protocol-scenes.md)及[原日志查证与双人解除](../../forward/v1/protocol-control-recovery.md)，控制能力响应使用envelope v4，既有命令/目标/场景请求仍为v1。下文首切片限制按当时语境保留；当前实现与隔离实测范围见[第二批记录](../../../docs/verification/第二批受控执行实施记录-2026-10-23.md)，不据此声明现场或完整恢复已验收。

本切片只执行显式启用的 Forward 模拟执行器。`protocol` 目标被拒绝为
`CONTROL_PROTOCOL_UNSUPPORTED`，不会访问设备或改写实时点值。中心默认关闭。
工程预览、补发、导入和配置发布均不能产生控制命令。

目标属于工程修订：草稿目标双 CAS 保存，不修改运行目标；只有当前 activeRevision
的目标可以发起命令。每工程至多 64 个目标，配置载荷至多 128 KiB；命令载荷至多
32 KiB，未终结命令至多 16 个。所有标识使用 1～64 位 ASCII 稳定标识。

动作为 `open|close|start|stop|setpoint`。前四项参数必须为 `none`，空字符串值。
设定值参数为 `boolean|int64|decimal`；值统一用规范字符串，保留整数精度。
`int64` 使用有符号 64 位规范十进制；`decimal` 用精确十进制比较范围，至多64字符，
显式科学记数指数限定 -308～308，拒绝 NaN/Infinity，不转为浮点后比较。
声明上下界只作用于数值参数。

请求携带 `commandId`、`idempotencyKey`、`projectId`、`targetId`、类型化参数、
`configRevision`、`sourceGeneration`、UTC `deadline`。主体、会话、授权版本、
审批、派发代次与实际时间由中心生成，不接受客户端 `approved` 或授权上下文。
来源代次使用正十进制整数字符串。读取控制目录/命令要求 `control.read`，草稿目标
编辑要求 `control.edit`；请求/审批/撤销分别使用 `control.request/approve/cancel`，
均另验对应工作区和同一条角色绑定的目标范围。
`http-response.schema.json` 定义目标、单命令与命令列表响应。HTTP 命令视图删除
actor/approver 的稳定 sessionId；可用动作由本次授权产生，不表示稍后派发仍获授权。
内部命令与完整备份使用 `command.schema.json` 保留原会话关联。
幂等范围为工程 + 发起者 + 幂等键；相同输入返回已有命令，改变输入返回冲突。
已存命令固定完整目标、参数、发起者、期限的 SHA-256 摘要。审批必须绑定该
摘要且审批者与发起者不同；发送前重新核验两者当前会话、权限、范围、版本及期限。

状态为 `awaiting_approval|ready|dispatching|sent|protocol_completed|feedback_verified|
rejected|expired|cancelled|result_unknown`。派发意图和审计须在发送前原子持久化；
持久提交未知时不得发送。进入 dispatching 后不能取消，断线/超时/重启只转
result_unknown，不自动重发。只有带匹配 commandId、请求摘要、会话代次的认证
回执可推进结果。模拟执行器最多声明 protocol_completed，不生成反馈验证。
feedback_verified 仅接受另外提供的独立读回证据。本切片不提供这种读回门面。

执行互斥按工程 + 节点 + 来源绑定计算，不同动作或目标 ID 不能绕过。同绑定已有
dispatching、sent 或 result_unknown 时拒绝新的派发，返回 CONTROL_TARGET_BUSY。
结果未知不自动解锁；本切片尚无人工核查解除接口，因此该绑定持续拒绝新命令。

审计与每次命令状态、审批改变在同一 Repository 事务提交；审计不可持久化则
拒绝高风险动作。完整备份保留命令历史，但导入命令须 archived=true，永不恢复
执行资格；普通工程导出只携带目标配置。系统主体控制、现场协议执行和互锁表达式
尚不装配，明确拒绝，不借模拟能力宣称现场控制。

Forward 任务在执行前与提交前各通过 [ControlAuthorizationCheck/Result](forward-control.schema.json) 向中心重新核验双方当前授权。挑战绑定原命令摘要及当前 TLS 代次，超时或拒绝回滚未提交模拟动作；原两秒 grant 不续期。SQL仍只在拥有连接的控制工作线程运行，网络回调只传递有界请求。

首片目标引用限定为既有 IEC104 输入点的唯一采集来源绑定。`targetBindingId` 在本切片用于版本、来源代次与质量资格核验，不作为设备命令地址；现场控制需要另行冻结类型化命令绑定并接入外部 Framework 的版本化设备命令门面。

2026-10-18：目标集增加可选 scenes，见[指定设备与手动场景](scenes.md)。新增 `/api/v1/control/scene-step` 复用 control.request 逐设备授权，不扩大系统主体或现场执行范围；无场景旧配置保持原编码。

自动场景的 trigger、内部 system actor 及新 Forward 能力见[自动场景接口](../../../docs/interfaces/指定设备自动场景联动.md)，既有手动载荷保持兼容。

2026-10-18 新增可选[设备控制许可条件](permissives.md)，纳入命令摘要和最终授权；仍仅模拟执行。

2026-10-18 后续增量：可选独立反馈绑定及证据见[feedback](feedback.md)，协议回执后保持等待，匹配仍为模拟协议完成。

2026-10-18 运行可申请状态：published-targets.runtime.current 表示当前主体通过申请前检查（包括部署开关、目标投退、执行模式、当前授权、已发布配置、节点/来源、许可及反馈可用性）；不表示已经审批或发送。原因码与服务端申请路径一致，只读预检不产生命令或审计写入。提交及最终执行仍重新核验。

协议控制的独立选择/执行挑战格式见 [protocol-authorization.schema.json](protocol-authorization.schema.json)，处理约束见[分阶段授权](../../../docs/interfaces/协议控制分阶段授权.md)。当前为内部授权组件，未注册生产 TLS 能力；不得按已开放协议执行理解。

只读运行上下文消息见[protocol-context.schema.json](protocol-context.schema.json)，通过 `controlContextV1` 协商，中心核对已发布归属、会话与当前点流；见[接口](../../../docs/interfaces/协议控制运行上下文查询.md)。该能力不启用协议设备控制。

协议请求与结果见[protocol-command.schema.json](protocol-command.schema.json)。中心 TLS 会话已有严格上下文、阶段及结果关联；`controlProtocolV1` 尚未由普通应用/CLI 宣告，完整派发仍未开放。见[中心会话接口](../../../docs/interfaces/协议控制中心TLS会话.md)。


## 2026-10-18 能力响应 envelope v2

目标读取/保存/操作查证/已发布目录的响应在中心显式开启 protocolEnabled 时使用 schemaVersion=2、simulationOnly=false；未开启继续返回 schemaVersion=1、simulationOnly=true。http-response.schema.json 同时描述两个 envelope，v1 不接受 false；目标集、命令、请求与动作 schemaVersion 继续为1，URL不变。旧客户端必须拒绝未知 envelope，不得将协议执行显示为模拟。新客户端兼容v1/v2并逐目标核对运行状态和权限。

开关为宿主配置，不属于浏览器请求。协议仅人类离散目标，自动主体、设定值及独立反馈暂不接入；消息与逐阶段授权仍用原 protocol-command/authorization/context 契约。部署与验证见[显式启用](../../../docs/interfaces/协议控制显式启用.md)。

## 2026-10-23 人工协议独立反馈 envelope v3

新版本显式协议宿主返回目标能力 envelope v3，兼容原v1/v2读取。`controlProtocolFeedbackV1` 与原协议/上下文能力共同协商后，人工协议命令可等待独立反馈；协议回执和反馈满足仍分开持久化，完成原因按执行模式严格区分。见[协议反馈首范围](protocol-feedback.md)。旧版本范围描述保留当时语境，自动主体/设定值/协议场景仍未开放。

2026-10-23 第二批续增量：有限手动协议场景与内部主体协议场景分别协商 `controlProtocolSceneV1`、`controlAutomaticProtocolV1`；v1场景/命令格式保留，执行限制、完整前缀与连续性见[有限协议场景](protocol-scenes.md)。默认开关及实测范围以本轮实施记录为准。

`GET /api/v1/control/published-targets` 保持外层 schema 4；已发布目标集可为 schema 2，草稿保存仍走原有各版本接口。可传 `equipmentId` 只核对指定设备经授权的发布目标。高级控制目标一页最多核对 32 个；超限明确报 `CONTROL_PUBLISHED_RUNTIME_PAGE_REQUIRED`，不截断。高级页的 `typedProtocol`、`managedDirect` 能力取自可见目标的当前运行配置、实际节点及协商结果，而不是部署开关；不等同于操作者的申请权限。每个目标仍采用独立的 `runtime.current` 与 `availableActions`。仅有审批权限的人可核对并审批原命令，但不能发起。工程单位来自已发布目标，沿用现有申请接口；服务端重新核对单位、范围、步长、权限及代次。
