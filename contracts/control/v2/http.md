# Control HTTP v2

已实现目标分页、局部草稿保存及原操作回执查询。配置保存不会开启执行能力；分页仍返回 `capabilities.deviceOperations=false`。命令、场景运行和界面尚未完成时不得对外声明完整 v2 能力。

查询参数：

| 参数 | 语义 |
| --- | --- |
| `projectId` | 必填，当前授权工程 |
| `schemaVersion` | 可省略；提供时只能是 `2` |
| `revisionId` | 省略时读取当前已发布修订；提供时需要工程编辑授权 |
| `equipmentId` | 可选，精确设备 ID |
| `limit` | 默认 100，范围 1～100 |
| `afterTargetId` | 后续页游标；必须同时提供 `expectedRowVersion` |
| `expectedRowVersion` | 十进制字符串；与目标集版本不符返回 409 |

重复、未知、空参数、客户端审批字段均拒绝。服务端逐目标核验控制读取权限及所有许可、反馈点的读取权限，授权过滤后分页；返回前再次核验。不能通过设备祖先或可见性扩大控制范围。游标不暴露被过滤目标，也不能沿用到新配置版本。

响应：`schemaVersion=2`，包含 `projectId/revisionId/rowVersion/revisionRowVersion/targets/nextAfter/capabilities`。版本均为字符串；`nextAfter` 为空表示已到授权结果末页。草稿、发布修订与节点实际生效状态不能互相替代，本接口只证明读取的配置修订。

v1 目标集读取和保存不接受 v2 目标集。v1 执行服务对带 `operation` 的目标明确返回 `CONTROL_DEVICE_OPERATIONS_UNAVAILABLE`，不转换为布尔单点命令。

## 局部保存与回执

`POST /api/v2/control/targets/patch` 接受 `configuration-patch.schema.json`：
工程、修订、操作 ID，目标集及修订双 CAS，`upsertTargets/removeTargetIds/upsertScenes/removeSceneIds`。
每次最多改变 100 个动作和 100 个场景，正文上限 4 MiB；不允许空变更、重复 ID、同项同时增删。
场景包含完整步骤，删除仍被场景引用的动作整体拒绝。当前草稿必须基于当前活动修订。

同事务读取并检查既有配置索引摘要、变更前后资源权限、引用、容量、操作幂等和审计。
只写改变的条目；未变更的动作 JSON 不读取或重写（场景引用核验涉及的动作除外）。
最终提交再次检查当前会话及变更前后资源，删除资源不能跳过复核。任何失败回滚条目、版本、回执及审计。

响应是 `configuration-receipt.schema.json`：新双版本、全工程动作/场景/设备计数、改变的 ID 和配置摘要。
回执不重复返回全量动作，也不表明配置已发布或节点已应用。
网络结果未知时使用原操作 ID 查询 `GET /api/v2/control/target-operations?projectId=…&operationId=…`；
可带 `schemaVersion=2`，只向原操作者且仍有工程编辑权限的当前会话返回。相同操作 ID 和内容重复提交返回原回执，内容变化返回 409。
写入要求既有 Origin、CSRF、`control.edit`、`project.edit`、工作区及逐点读取授权。

## 存储与工程包

迁移 64 新增修订内 `project_control_items`，目标与场景分行保存，设备索引用于分页。
目标集头保存双版本、计数及摘要；摘要绑定按类型/序号排列的条目 ID、设备和内容摘要。
旧 JSON 在首次 v2 局部修改时于同一事务转换；旧 API 明确拒绝新配置。

完整工程/备份导出重建领域目标集，不暴露数据库内部头格式；克隆/导入继续清除节点绑定并停用动作。
`control.targetOperations` 兼容旧完整结果和显式 `controlConfigurationReceipt` v2 紧凑结果；未知结果种类拒绝。
紧凑回执仅作历史保存证据，没有命令或执行资格，普通导入和克隆舍弃历史回执。

GET /api/v1/control/published-targets 可附加 scenesOnly=1，只核对场景引用的目标，不能与 equipmentId 同用。场景执行前仍检查完整步骤和权限，保留原单次实时核对上限。设备操作列表使用 v2 分页，不拼接多个实时核对结果。
