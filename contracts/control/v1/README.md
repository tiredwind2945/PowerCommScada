# 控制 v1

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
