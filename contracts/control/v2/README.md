# 辅控设备操作 v2

本版本扩展既有 `transport → control → integration/forward` 控制链路。
契约不代表运行能力已经开放；只有正式装配、持久化和联合验收通过后才能协商。
宿主控制开关仍默认关闭，旧 v1 请求不能执行 v2 目标。

2026-11-20 收尾状态：已落地配置领域、精确值编码、逐项存储、分页/局部保存 HTTP 及配置包适配。
场景仅保留[内部领域模型](scene-runs.md)，以下执行、反馈、场景运行与恢复条款是未开放能力的契约要求，
不能作为已实现清单。按用户要求暂停其余实施，不生成正式候选包或开展联合验收。

随后用户要求继续单设备闭环：已有类型化执行和反馈证据的内部增量，但生产路径仍关闭，详细进度和未完成项见[续作记录](../../../docs/verification/辅控单设备操作续作进度-2026-11-20.md)。场景继续不开放。

## 配置

目标集 schemaVersion=2，每工程最多1000个可控设备、10000目标、100场景，每场景16步。
配置保留 projectId/revisionId、目标集及工程修订双CAS、原 operationId 查证。
分页默认100项。配置完整载荷预算64MiB，单命令仍32KiB，未终结命令仍16个。
保存、预览、导入、发布不发送设备命令。
照明、风机、水泵、空调和通用预设只生成停用草稿，不带推断的命令或反馈地址。
停用 v2 草稿可缺少来源、协议、反馈和模式选项；启用前必须补齐。数值预设范围只是可编辑草稿值。

v2目标沿用原稳定身份，新增必填 operation：name、unit、step、choices、maximumAgeMillis。
name为1～80字符；unit至多32字符；step为空或正精确十进制；choices最多32个
{code,label,wireValue}，code唯一，只有mode/enum动作使用；maximumAgeMillis为0或
100～3600000整数，0使用可信来源连续性，不把没有变化当作超时。
动作 open/close/start/stop/raise/lower 不接受参数；setpoint 使用boolean/int64/decimal；
mode仅接受已发布的enum代码。全部数值以字符串保存，禁止经double比较整数边界。

protocolControl schemaVersion=2、kind=iec104Typed，显式channelId/commonAddress/ioa、
typeId(45～50)、selectBeforeExecute（布尔值；托管链路保持 true）、valueSource(fixed/parameter/choice)、
value、scale、offset。工程值按精确十进制 value*scale+offset 转换后再检查协议范围：
45为0/1、46/47为1/2、48为[-1,1]、49为int16、50为有限float32。
fixed用于无参数动作，parameter用于设定值，choice用于模式。编码后的数值与工程值
同时呈现并纳入执行摘要；选择与执行必须使用完全一致的编码，旧节点不得降级发送。

许可项保留role/pointId/bindingId/sourceGeneration，v2增加nodeId、maximumAgeMillis和
predicate，替代旧expectedValue。predicate为{kind,value,minimum,maximum}：
kind为boolean/doublePoint/enum/range；前三者明确value，range明确闭区间。
同一逻辑点至多出现一次，全部许可必须满足，最多16项。跨设备引用仍限制在同工程。

反馈保留pointId/bindingId/sourceGeneration/timeoutMillis，v2增加predicate及
expectedSource(fixed/parameter)。必须使用独立点；timeoutMillis为100～60000，默认5000。
parameter反馈以请求的工程值为中心，range的minimum/maximum表示非负左右容差；
fixed按predicate判定。快照、补发及预置期间的值不作为执行反馈。

## 场景与授权

v2场景增加durationSeconds，默认300、范围1～900。手动运行冻结完整配置、顺序、参数、
依赖和摘要；任一步要求审批即由另一当前人类身份审批整份运行，待审批300秒有效。
审批后开始执行计时。每步重新校验原双方会话、同条角色绑定、版本、许可、来源及能力。
启动预留全部设备资源，冲突拒绝。步骤命令引用运行和审批摘要，不能由客户端伪造批准。

后台运行不依赖浏览器存活。停止只阻止未发送步骤；发送与停止通过持久CAS互斥。
已发送步骤保留查证，未知资源持续占用。重启中断运行，不恢复执行资格。
自动触发复用实时边沿与已提交告警，内部主体不借用人类会话，不能执行需人工审批目标。

## 兼容、恢复及验收

v1字节、摘要及旧数据范围保持；v2以新版本及独立能力显式协商。旧读取接口不得截断或
剥离新字段后显示为可执行。配置与运行证据进入既有工程包体系；运行恢复仅归档。
原始有序覆盖证据、发布应用证明与局部依赖失效必须贯通后，才允许按点隔离执行。
协议确认与独立反馈满足分别记录，均不宣称物理动作因果已证明。

辅控建站的自动关联沿用 v2 禁用目标。设备和采集来源绑定表示动作所关联的测点，不替代独立反馈。operation.name 保留表别、原点号、动作和取值提示，choices 与上下限仅来自明确的表内说明。普通点号不作 IOA，缺少显式命令地址、类型或编码时不写 protocolControl。生成不声明来源代次，不自动启用、授权或发送命令。核对使用带工程、修订和可选设备范围的目标分页接口。
