# 站点与设备公共组件

2026-10-25 跨业务编辑组合已移至 `web/workspaces/engineering/EquipmentWorkspace.jsx`，组件名为 `EquipmentWorkspace`；本目录保留公共设备模型、客户端、模板编辑/迁移及兼容校验。专属监视投影和页面归辅控模块，公共设备不反向导入它们。下列 `EquipmentEditor` 记录为迁移前名称，接口上下文与行为保持。

`EquipmentEditor({context})` 为同工程授权的手工设备首切片。上下文复用工程编辑器的 `epoch`、`visible`、`projectId`、`revisionId`、`csrfToken`、`actorUserId`、`editable`、`refreshVersion`、`onPendingChange`、`onChanged` 和 `onSessionExpired`。保存全目录同时提交工程修订版本、目录版本和稳定操作 ID；发送前只在 sessionStorage 保存 `{projectId,revisionId,operationId,actorUserId}` 待查证引用，不保存目录或凭据；同一操作者、工程和修订重进时恢复保存锁，保存结果未知时只查询原操作凭证，不自动重发或替换版本覆盖。保存成功后重新读取真实目录，草稿不会改运行配置。

属性表单保存布尔和精确字符串值；整数、定点和累计量不经 JavaScript 浮点转换。槽选择器读取现有 `/api/v1/draft-points/list` 分页，并匹配类型、单位及草稿版本。槽引用不迁移逻辑点主归属，不创建新采集源。内置模板版本/升级增量见末段；当前仍没有点主归属或设备范围授权传播入口。

`EquipmentRuntime({context})` 只读取 `/api/v1/equipment/published` 生效目录，并在可见期间每 15 秒重新核验目录授权。工作区隐藏、页面隐藏、切换工程或失权清除旧运行目录。`onOpenPoint({projectId,pointId,history})` 交给外壳定位已有真实 DataBrowser，按当前点范围权限读取实时 HTTP/WebSocket 或历史；设备可见不授予点读取/控制权限。首切片不将静态属性或组态 ready 当作设备整体健康状态，也未实现同时订阅所有槽的状态卡片。

旧修订的 `rowVersion=0` 表示没有持久目录记录，包导出明确拒绝虚拟空实体。目录工程包参与器支持 FullProject 与 FullBackup，克隆时重写层级、设备、实例内定义和值/槽引用、关系和逻辑点 ID；实例内属性及槽重写按设备 ID 加局部定义 ID 定位。设备脱敏模板导出当前明确拒绝，待形成敏感属性与现场关联清除策略后实现。不可变保存操作凭证仅参与 FullBackup，普通导入/克隆不会恢复旧成功凭证为目标工程操作。

2026-10-18：设备详情增加专用监视配置，消防主机/回路/业务区域、安防防区、视频/巡视设备关联和专业角色以可选 `auxiliaryMonitoring` v1 随原目录保存。角色映射本设备稳定槽，单点极性必须显式确认；专业类型决定模块。新角色槽不自动绑定旧点，不改控制路径。见[接口与边界](../../../docs/interfaces/辅控专用监视与子系统关联.md)。

2026-10-18：正式编辑器新增专用监视接入核对与逐角色来源明细，复用原点表/通道/设备目录读取授权、同版本复核、每类2,000条/30秒预算。缺项可定位修正，保存后证据失效，选配未配与来源待核验分开。核验不修改组态状态或运行资格，IEC104之外的来源及实际平台/现场互操作仍待验证，见[验证记录](../../../docs/architecture/第三批专用监视接入核对验证-2026-10-18.md)。

2026-10-18：新增专用监视接入清单JSON文件/文本导入、当前配置填入、全目录候选校验和10台分页差异预览。仅应用到本地pending，原槽/绑定/属性保留，已有槽改绑/解绑拒绝；与当前目录、操作者/授权上下文和核验证据绑定。无新写API或持久字段，沿原保存/发布和包参与器；[输入格式](../../../contracts/equipment/v1/auxiliary-monitoring-import.md)、[验证](../../../docs/architecture/第三批专用监视接入清单导入验证-2026-10-18.md)。

2026-10-21：`CardTemplateEditor` 接入正式设备工程页，采用/升级/补配角色均先固定预览再应用本地pending，原槽/绑定/属性保持；版本和显式极性随原目录保存，槽改名不丢角色。原15类v1冻结，共用JSON增加v2；[契约](../../../contracts/equipment/v1/card-template-lifecycle.md)、[接口](../../../docs/interfaces/设备模板版本与迁移.md)。不提供自定义模板库或告警/历史/控制策略自动迁移。

2026-10-22：`TemplatePolicyEditor` 接入正式设备页，已保存模板角色按同版本实际点/IEC104来源预览并分别保存单条告警或历史策略；保留其他策略、身份与完整输入，保存前重读、120秒预览和未知结果只读核验。`onPolicyChanged(revisionId,kind)` 刷新告警/点表，`onPolicyRefreshed(revisionId)` 仅接受当前草稿并废弃旧发布检查，不记原保存成功。未知引用即使未预选设备也可恢复核验。见[接口](../../../docs/interfaces/模板角色告警与历史策略配置.md)及[验证](../../../docs/architecture/模板角色策略配置实现与验证-2026-10-22.md)。不提供自定义模板库或多条自动策略迁移。

2026-10-23：新增`template-policy-reuse.mjs`，同模板版本、同角色的另一台设备可提供单条策略候选。双方同版本实际点/通道及类型单位重读，目标极性转换明确展示，新建分配独立ID、显式替换保留目标ID/ruleVersion、重复保护及历史空值保护；保存结果未知仍只核验原目标。沿原rule.edit/point.edit，无新权限键或持久实体；[接口](../../../docs/interfaces/同模板角色策略复用.md)、[验证](../../../docs/architecture/同模板角色策略复用实现与验证-2026-10-23.md)。

2026-10-23续增量：`TemplatePolicyDistribution` 由已读取的来源角色进入，1～10台同模板目标先核对整批差异，告警新建/重复跳过、历史默认保持/逐项明确替换；`template-policy-distribution.mjs` 只按精确已知成功推进修订和计数，私有单次预览、原整批单调期限和首错停止。未知目标只读核验，刷新不续跑旧批次；`TemplatePolicySummary` 共用原中文摘要。沿原rule.edit/point.edit/API与包实体；[接口](../../../docs/interfaces/模板角色策略批量分发.md)、[验证](../../../docs/architecture/模板角色策略批量分发实现与验证-2026-10-23.md)。
