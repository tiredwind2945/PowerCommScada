# 工程初始化、点表导入与自动组态 v1

本契约定义真实工程草稿链路，不使用原型 localStorage、示例设备或模拟启用。安装引导已创建带工程范围授权的待启用工程；首次用户创建初始化该工程的名称、方案与首个草稿，保留预分配 projectId，不复制身份或生成第二套工程。无可读工程不能解释为可创建新授权范围。辅控、集控使用相同模型；forward 是工程用途，不是第三种产品 profile。

## HTTP

所有请求同源、Cookie 会话、无缓存，schemaVersion 为字符串 `1`；所有写请求要求 Origin 与 CSRF。版本均为十进制字符串。未知字段、重复查询参数、超限与不支持的版本拒绝。文件正文只在明确保存输入时上传，来源文件始终不可信。

写请求的查询串亦必须有唯一 projectId，并与正文相同；服务端在任务池解析大 JSON/附件前按该工程复核当前会话。计划返回 planCreatedAtUtc、planSha256 与服务端 HMAC planToken，绑定会话/操作者/授权版本/当前输入和草稿，120 秒有效；生成前重新解析和核验，重启后旧计划失效。令牌不替代任何当前授权。

| 方法与路径 | 用途 |
| --- | --- |
| GET `/api/v1/engineering/setup?projectId&revisionId` | 当前草稿输入摘要、来源清单、生成状态与能力范围；不返回文件正文 |
| GET `/api/v1/engineering/published?projectId&revisionId` | 已发布配置只读快照：通道连接、逻辑点及输入绑定、站点设备目录；revisionId 必须等于同一快照中的 activeRevisionId，不创建或选择草稿 |
| POST `/api/v1/engineering/initialize` | 以 projectId、operationId、revisionId、expectedProjectRowVersion、name、scheme 初始化尚未配置且无生效版本的授权工程；原子保存名称、初始草稿及输入记录 |
| POST `/api/v1/engineering/setup` | 保存来源和文件、字段映射、人工修正；expectedRevisionRowVersion 与 expectedSetupRowVersion 双 CAS；不生成点、设备或运行连接 |
| POST `/api/v1/engineering/plan` | 基于已保存输入与一致性草稿，生成有界导入/组态差异计划；不修改工程 |
| POST `/api/v1/engineering/generate` | operationId、双 CAS、planSha256；重新解析、重新计算计划、复核当前授权后原子提交通道、点、设备、画面及生成来源；有阻断项拒绝 |
| GET `/api/v1/engineering/operation?projectId&operationId` | 当前同一操作者按稳定操作 ID 查证提交结果，不能据此重复授予执行资格 |
| GET `/api/v1/engineering/file?projectId&revisionId&fileId` | 授权导出原始附件；固定文件 ID 查找，不接受磁盘路径 |

初始化/保存/计划/生成要求同一条当前有效工程范围绑定同时具有 `project.read`、`project.edit`、`project.import`、`project.structure.edit`、`channel.edit`、`point.edit`、`point.read`、`equipment.read`、`equipment.edit`、`screen.edit`；这些既有权限的动作映射覆盖本链路，不拼接多条绑定。下载额外要求同条绑定 `project.export`。只读摘要要求同条工程绑定 `project.read` 与 `project.edit`。每次返回前重核；事务提交前重核操作者与当前会话。初始化不修改 IAM 或扩大数据范围。

## 输入与范围

2026-10-30 采集转发快捷配置可启用 `autoRecognize`：识别特定遥信/遥测工作表，缺类型时使用类型 1/13，生成仅供草稿使用的稳定身份及顺序地址。文件变更后禁止按行号自动继承身份；完整规则与局限见 [工程初始化接口](../../../../docs/interfaces/工程初始化与自动组态接口.md)。以下旧的明确工作表及来源键规则仍适用于未启用自动识别的文件。

输入记录按修订保存：`schemaVersion:1`、`projectId`、`scheme:forward|auxiliary|central`、`sources`、`drawings`、`resolutions` 与服务端拥有的 `generated` 来源清单。来源含稳定 channelId、名称、厂家、协议、节点、IEC104 参数及多份文件。文件含稳定 fileId、名称、显式格式 csv/tsv/txt/xlsx/xls/dxf/dwg/pdf、原始字节 base64 与 SHA-256。保存可以不完整；生成计划定位缺项。

有界支持 UTF-8 CSV/TSV、使用逗号或制表符分列的 UTF-8 TXT、无公式执行的 XLSX 工作表，以及未加密的 OLE v3 / BIFF8 XLS 子集；TXT 按所选表头行检测分隔符，含混、非 UTF-8 或不是分隔表的内容明确拒绝。XLS 不支持迷你工作簿流和公式；XLSX 与 XLS 明确选择工作表和表头。每份最多 2 MiB，总原始文件最多 8 MiB，16 条来源、32 份点表、8 份 CAD，总行数最多 2000。格式由内容解析验证，扩展名不构成支持证明。CAD 为可选原始附件；未转换/定位时仍可生成卡片监控，底图使用既有 CAD 编辑器显式核对单位和范围，不谎称附件已转换。

DXF 现可在工程预览内直接从受控原件读取到可终止 Worker，核对图层/范围/单位后转换为正式画面底图，并从同工程设备目录拖放或按坐标定位。无需下载后再次上传；原件读取沿既有 `project.export` 权限。`generationInputCurrent` 表示来源输入与生成基线仍一致，区别于同时比较草稿行版本的 `generationCurrent`；画面人工编辑后可以继续预览，不因此被迫重复生成点表。CAD 场景及更新/克隆规则见 [DXF 工作流](../../../screens/v1/CAD工作流.md)。

自动运行模型首范围与现有生成器一致：IEC104 Client 的 single_point、double_point、analog 输入。其他源语义保留在原始文件和错误报告中，不能强制转 bool/double 或伪造可运行。节点来自显式配置；仅部署明确配置唯一节点时可作为候选默认值，网络地址不得猜测。

字段映射按列号保存，精确的中英文列名可产生默认映射；歧义、缺失、类型冲突、重复来源或地址必须处理。识别字段包括 sourcePointId/pointId、name、type、ioa、typeId、unit、equipmentCode、equipmentName、category、propertyCode、stationCode、stationName、remoteAddress、port、commonAddress、nodeId。名称只供显示，稳定逻辑点优先按显式来源键关联，设备按显式站点/来源/设备编码归组。缺少编码可用用户明确指定的来源默认设备信息；不能按相似名称静默合并。

每份点表可保存上述字段的显式 defaults（文本常量），只在所映射单元格为空时使用。原始设备编码保留在文件和来源说明；目录中的唯一 code 使用 `channelId:equipmentCode` 命名空间，不把不同厂家的同号装置合并。超出设备编码预算时报告缺项，不截断编码。

模板固定为 `auxiliary-monitor.v1`：按确认的设备类别/槽和实际逻辑点装配同一设备目录及场景模型。生成的是监视页面，不自动生成告警阈值、控制许可或联动动作。状态与质量由实际点流提供，未同步不能显示正常。

## 并发、重复导入和启用

计划摘要绑定整个输入、模板版本、当前草稿与所有已有目标内容，版本变化即失效。生成必须服务器重新计算，不相信客户端传入的“检查通过”。稳定来源映射及上一生成基线随工程保存；再次导入先作三方差异检查，保留人工修改，冲突定位到对象/字段。移除源点须显式选择保留，默认不删除点、绑定、设备或画面；不能按名称重新生成 ID。

首次生成遇到同 ID 的已有人工通道、点、设备或画面时，报告 `UNOWNED_COLLISION`，其 `resolutionKey` 为 `对象类型.对象ID`（类型为 channel / point / equipment / screen）。必须明确选择 `keep_manual` 保留当前对象，或 `use_source` 采用本次来源对象；未选择或使用其他处理值仍阻断生成。选择仅处理对应对象，不放宽类型、来源唯一性、引用和当前授权校验。生成成功后仍以本次来源候选作为生成基线，使保留的人工值在后续重导入中继续受三方差异检查保护。

新表 `project_engineering_setups` 存输入、附件和生成来源，`project_engineering_operations` 存不可复用授权的幂等查证凭证；MySQL 真实仓储，三库迁移输入。草稿复制、完整工程包/完整备份、校验与引用重写同步参加。初始化、输入保存、生成及审计分别在自身事务中提交；提交结果未知按 operationId 查证，不自动重复写。

生成后仍为草稿，不修改 activeRevision、不连接现场。实际配置校验、工件生成、待授权激活/发布任务、显式派发与节点实际生效继续使用既有接口。只有持久任务完成且当前生效版本核验一致后，才进入真实运行工作区；多节点分别核验，部分失败或 actual_unknown 不报告工程已启用。原型中的“模拟启用”不进入正式代码。

当前文件为实施契约，完成和实测范围以后续验证记录为准。

## 已发布配置只读浏览

`published` 复用既有工程快照 Repository，按同一条当前工程范围角色绑定同时核验 `project.read`、`project.edit`、`channel.edit`、`point.edit`、`point.read`、`equipment.read`；返回前再次核验，不合并多条绑定。既有配置权限覆盖读取配置参数与绑定的动作，不要求导入、发布或设备控制权限。Cookie、参数严格校验与无缓存规则沿用本接口族。

响应见 `published-configuration-response.schema.json`。只返回同一已发布修订的实际配置，不以原点表输入摘要代替配置；没有设备目录时 directory 为 null。节点列表仅表示配置归属，nodeActualStatus 固定为 `not_verified`，不推断在线或实际生效。旧修订、草稿或发布基线变化返回409 `ENGINEERING_PUBLISHED_CHANGED`。沿用当前快照预算（256通道、2000逻辑点及既有设备/画面读取预算），序列化响应最多4MiB，超限显式拒绝，不能截断后报告完整。没有新增持久实体或修改运行配置。

通道中显式填写的 nodeId、remoteAddress、port、commonAddress 优先于点表的同名连接字段；空字符串或 0 表示从点表读取。文件级 defaults 仍只填补空单元格。所有生效候选连接参数在计划和发布确认中列出，便于核对；原文件不改写。稳定来源键必须明确提供，不以 IOA 或名称推断身份。
字段 mapping 为 0～63 的列下标；显式 `-1` 表示忽略该列并使用文件 defaults / 来源默认值，缺少字段则尝试自动识别。忽略不会改写原文件，也不能绕过必填语义、来源键和类型校验。

2026-10-16 DWG 增量：原件格式新增 `dwg`，复用既有输入实体与包参与器；新增无持久副作用的授权转换接口，详见 [DWG 转换](DWG转换.md)。

2026-10-16 辅控呈现调整：正式辅控工程预览和运行默认使用设备目录与槽绑定驱动的固定业务页面，既有生成的监视场景及辅控套包保留为图元备选。导入显式设备类别新增 `monitoring/在线监测`，生成基线 `screenKeys` 的类别集合相应兼容扩展；无新增字段或实体。预览只读草稿，运行通过设备 published 响应的 `projectScheme` 选择默认入口，完整包与克隆继续携带原设备/点/工程资料及画面。模块不会根据点名猜测，未知手工设备类别在固定页面归入其他设备。
