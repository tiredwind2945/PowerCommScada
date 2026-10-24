# 工程内设备模板库 v1

2026-10-24。复用设备目录 v1 的可选 `projectTemplates` 与设备可选 `projectTemplate`，不增加第二个配置权威、SQL 实体或自动生效入口。目录仍有 2 MiB、2000 节点、10000 关系预算。

`projectTemplates={schemaVersion:1,versions:[{templateId,versionId,disabled,definition}]}`，最多128个版本。`definition={schemaVersion:1,name,category,attributeDefinitions,slots,roles,suggestions,cardTemplate?}`；属性和槽沿已有类型化定义，roles为`{roleId,slotId,activeValue?}`，单点角色必须显式极性。建议为`{slotId,alarm?,history?}`，只允许有界普通告警参数及现有历史策略，不携带实际点ID、命令、凭据或授权。

`versionId` 为 definition 的规范类型编码 v1 的 SHA256 十六进制摘要，服务端重算验证；同一身份不能变内容。版本只能追加，停用只阻止新采用，已有设备继续锁定原版本；当前草稿中不能移除已有版本，避免保留修订的引用被改写。保存新版本、停用及删除库字段均要求同条工程绑定额外具备 `equipment.template.edit`；含库草稿读取额外具备 `equipment.template.read`。无库旧目录不增加权限。运行读取不返回库，只返回设备冻结的属性/槽/显示映射，继续原设备读取权限。

`projectTemplate={schemaVersion:1,templateId,versionId,slots:[{definitionId,slotId}],attributes:[{definitionId,attributeId}]}`。采用/升级先生成最多10设备的固定预览，以稳定定义ID映射已有实例ID；保留原属性值、槽、逻辑点及绑定。类型/单位变化、缺失旧定义等冲突拒绝预览，须显式另行处理。新增定义只创建空槽或无值属性。解除模板保留全部实例配置。采用不改变点主归属，不授控制资格，不追随最新版本。

模板建议需读取同版本真实点/通道并明确预览确认。原设备草稿保存可选templateApplications，每项仅携equipmentId、实例slotId、mode、targetId、expectedPointRowVersion、replaceHistory；服务端从锁定固定版本重建策略，不接受客户端可执行规则或授权。每次最多16项、仅一台设备，与目录、修订CAS、原operationId回执及共享审计在同一SQL事务提交；任一失败全部回滚。普通告警只新建并默认停用，历史默认保持，替换需明确选项及真实点CAS。应用同时要求同条绑定的equipment.template.read及相应rule.edit/point.edit。

正式多设备采用/升级入口最多10台，从已保存目录建立120秒固定清单，每台冻结目标配置、策略建议及独立operationId。按顺序逐设备调用原目录保存，每次同事务提交该设备目录变更与其选定策略；仅确认的自身提交推进下一项双CAS。每次发送前重读并核对完整目录及版本，外部改动、撤权、取消或超时立即停止后续项。首次失败停止、已成功项保留；网络/提交未知只保留并查询原设备operationId，不重发、不继续下一项。刷新丢弃未执行计划，不自动续跑。相同固定版本的共享逻辑点建议在批次内只提交一次，后续项保持已有策略，不互相覆盖。兼容旧API接受的纯目录多设备保存，但正式批次使用上述逐设备语义。

完整工程/备份通过现有 equipment.directory 保存库与实例闭包；克隆重写工程内templateId及实例本地映射，内容定义ID在版本内部保持，摘要不变。导出可复用模板仅含白名单定义；导入显式复制新templateId且不带实例绑定、现场值、操作回执或执行资格。未知版本、坏摘要、缺定义、悬空实例映射、未知字段整次拒绝。

摘要编码v1：对象键按UTF16排序，编码`{`后逐键编码键、冒号、值、逗号，再`}`；数组`[`后逐值编码值和逗号再`]`；字符串`s`+UTF8字节长度十进制+冒号+原UTF8；数字`d`+IEEE754 binary64大端位模式16位小写十六进制（负零规范为正零）；布尔true/false，空值null。最终对完整UTF8字节SHA256。该编码避免Qt/JavaScript指数与小数格式差异，不作为执行格式。
