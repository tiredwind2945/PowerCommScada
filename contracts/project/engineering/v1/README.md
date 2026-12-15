# 工程初始化、点表导入与自动组态 v1

辅控备份还原的 `/api/v1/engineering/auxiliary-backup/preview` 和 `/import` 可在工程尚未发布时传空字符串 `revisionId`。预览返回工程版本及值为字符串 `"0"` 的修订和输入版本。确认还原时提交这三个预期版本，并按原操作号核查结果。预览只读，确认后才在同一事务内生成待发布配置。已有发布配置时以当前发布修订为还原基线。

2026-11-28：点表存在“序号”或“点号”列时，同一工作表导入范围内的非空数据行必须按原顺序逐条加 1；首条允许从 0 起步，各工作表独立检查，两列同时存在时分别检查。Excel 原编号 `0、1、2` 使用系统顺序编号 `1、2、3`，遥测等类型仍沿用各自地址基址，原编号不隐式作为协议地址。断号、重复或倒序返回阻断问题 `POINT_NUMBER_SEQUENCE_GAP`，说明工作表、实际行、前后编号及缺失范围，要求补全顺序后重新导入；空白或非法编号同样阻断。自动识别、手工映射、显式 IOA、默认地址及批量地址核对均不能跳过编号校验。无编号列的点表及实际协议地址的不连续保持原规则。无状态检查返回 `valid=false`，完整规划 `ready=false`，不能生成或继续发布；辅控结构和分批资料检查共用此规则。此要求覆盖下方历史记录中“断号仅提示仍允许导入”的行为，响应字段结构不变。

2026-11-27：公共自动导入新增“监控量名称”“转发点名称”“监控量类型”和明确的信息对象地址列。已知遥信、遥测工作表的默认 IEC104 类型只用于相容的点类型。识别到“设备名称、监控量名称、监控量类型、104 信息对象/信息体地址”整套表头时，缺显式设备编码才使用源设备名称作为同通道设备组依据。名称简称“上报名称”仅供核对。新增协议地址列逐行检查，空白不回落顺序。转发点号只在无显式地址时提示核对。表头探测只读候选行，实际公式、行宽和文件解析错误使用原错误码。未加密的 BIFF8 读取支持有界的 LABEL 普通文本。详见[验证记录](../../../../docs/verification/点表检查支持杨家变与四川时代-2026-11-27.md)。

2026-11-27：公共自动表头识别不再要求“序号”，支持已有名称列及“遥信描述／遥测描述／测点描述／点位名称／点位描述”，单位支持“工程单位／备注(单位)”；表头匹配兼容空白换行和全半角括号。仍限定原有遥信/遥测工作表及前五行，重复列需手工映射。`点号`不隐式映射为 IOA 或点身份；原顺序地址和显式地址优先规则保持，源点号与行序号不一致时以现有 `warnings` 结构返回 `POINT_NUMBER_SEQUENCE_DIFFERENCE` 及源行/点号/生成地址说明。原件、单位数值、绑定、权限、输入/响应 schema 和发布边界保持，详见[接口增量](../../../../docs/interfaces/工程初始化与自动组态接口.md)。

2026-11-26：固定辅控/采集转发工程操作不要求 `screen.edit`；集控图形工程保留该要求。同一条绑定的其他工程权限、提交前及返回前复核保持。辅控普通点表导入不再生成分类图元总览，已有场景资料和位置图仍保留。

2026-11-05：采集转发 `scheme=forward` 接入与集控相同的100来源/200份点表、分批检查、候选准备核验、原子提交及逐点来源基线。固定业务HTTP门禁同步开放，原权限、预算及未知结果保护保持；辅控仍为16来源/32份。详见[接口与边界](../../../../docs/interfaces/采集转发80路采集.md)。

本契约定义真实工程草稿链路，不使用原型 localStorage、示例设备或模拟启用。安装引导已创建带工程范围授权的待启用工程；首次用户创建初始化该工程的名称、方案与首个草稿，保留预分配 projectId，不复制身份或生成第二套工程。无可读工程不能解释为可创建新授权范围。辅控、集控使用相同模型；forward 是工程用途，不是第三种产品 profile。

## HTTP

所有请求同源、Cookie 会话、无缓存，schemaVersion 为字符串 `1`；所有写请求要求 Origin 与 CSRF。版本均为十进制字符串。未知字段、重复查询参数、超限与不支持的版本拒绝。文件正文只在明确保存输入时上传，来源文件始终不可信。

写请求的查询串亦必须有唯一 projectId，并与正文相同；服务端在任务池解析大 JSON/附件前按该工程复核当前会话。计划返回 planCreatedAtUtc、planSha256 与服务端 HMAC planToken，绑定会话/操作者/授权版本/当前输入和草稿，120 秒有效；生成前重新解析和核验，重启后旧计划失效。令牌不替代任何当前授权。

一键连续发布可在 `plan` 请求中显式传入 `detail: "automatic"`。普通点表计划检查通过且顺序地址样例完整时，响应的 `candidates` 为空数组，不包含逐点预览；`files` 地址样例（包括生成地址）、`warnings`、`issues`、`identityReviews` 和计数仍返回。检查阻断或顺序地址样例不完整时，服务端重新生成完整报告；辅控结构专用规划也保持完整报告。省略该字段始终返回原有完整报告，人工预览不能把精简报告当作完整点表。请求此模式时，`planDetail` 明确返回实际的 `automatic` 或 `full`。精简报告仍返回与原计划同样绑定规则的令牌，可传给既有 `generate`，该接口仍独立重算并执行原授权、版本、来源和事务检查。

| 方法与路径 | 用途 |
| --- | --- |
| GET `/api/v1/engineering/setup?projectId&revisionId` | 当前草稿输入摘要、来源清单、生成状态与能力范围；不返回文件正文 |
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

新表 `project_engineering_setups` 存输入、附件和生成来源，`project_engineering_operations` 存不可复用授权的幂等查证凭证；使用 MySQL 仓储和版本化迁移。草稿复制、完整工程包/完整备份、校验与引用重写同步参加。初始化、输入保存、生成及审计分别在自身事务中提交；提交结果未知按 operationId 查证，不自动重复写。

生成后仍为草稿，不修改 activeRevision、不连接现场。实际配置校验、工件生成、待授权激活/发布任务、显式派发与节点实际生效继续使用既有接口。只有持久任务完成且当前生效版本核验一致后，才进入真实运行工作区；多节点分别核验，部分失败或 actual_unknown 不报告工程已启用。原型中的“模拟启用”不进入正式代码。

当前文件为实施契约，完成和实测范围以后续验证记录为准。

## 已发布配置只读浏览

已发布配置只读浏览只保留分页接口 `GET /api/v1/engineering/published/page`（见下节），旧 `/api/v1/engineering/published` 全量快照接口及 `published-configuration-response.schema.json` 已删除，不再读取或兼容全量快照。分页接口按同一条当前工程范围角色绑定核验 `project.read`、`project.edit`、`channel.edit`、`point.edit`、`point.read`、`equipment.read`，返回前再次核验，不合并多条绑定；Cookie、参数严格校验与无缓存规则沿用本接口族。

通道中显式填写的 nodeId、remoteAddress、port、commonAddress 优先于点表的同名连接字段；空字符串或 0 表示从点表读取。文件级 defaults 仍只填补空单元格。所有生效候选连接参数在计划和发布确认中列出，便于核对；原文件不改写。稳定来源键必须明确提供，不以 IOA 或名称推断身份。
字段 mapping 为 0～63 的列下标；显式 `-1` 表示忽略该列并使用文件 defaults / 来源默认值，缺少字段则尝试自动识别。忽略不会改写原文件，也不能绕过必填语义、来源键和类型校验。

2026-10-16 DWG 增量：原件格式新增 `dwg`，复用既有输入实体与包参与器；新增无持久副作用的授权转换接口，详见 [DWG 转换](DWG转换.md)。

2026-10-16 辅控呈现调整：正式辅控工程预览和运行默认使用设备目录与槽绑定驱动的固定业务页面，既有生成的监视场景及辅控套包保留为图元备选。导入显式设备类别新增 `monitoring/在线监测`，生成基线 `screenKeys` 的类别集合相应兼容扩展；无新增字段或实体。预览只读草稿，运行通过设备 published 响应的 `projectScheme` 选择默认入口，完整包与克隆继续携带原设备/点/工程资料及画面。模块不会根据点名猜测，未知手工设备类别在固定页面归入其他设备。

## 已发布配置分页（2026-11-02）

新增只读 `GET /api/v1/engineering/published/page`，响应见 `published-configuration-page.schema.json`。必填 `projectId/revisionId`；可选 `limit`（1～100，默认50）、`afterPointId`、`channelId`、`equipmentId`、`text`（最多128字符，点ID/点名不区分大小写的字面包含）、`expectedRevisionRowVersion`。游标请求必须携带原页修订行版本；过滤条件共同生效。按稳定 pointId 排序，读取 limit+1 行前探，nextAfterPointId 为最后返回的点ID或 null，不把本页当作完整目录。

编号分页请求可带 `kind=signal|measurement|other`，分别匹配单点或双点遥信、模拟量遥测以及其余采集点类型。 同时指定通道和类别的编号分页按点位创建时间、点位 ID 排序，新点追加到末尾；游标模式仍按点位 ID 排序。点表顺序不改变已存的设备点号。

读取同一数据库快照中的工程、已发布修订、通道、设备目录、总点数和本页点。上限10万配置点、256通道、既有2MiB设备目录；响应总预算4MiB。设备过滤只使用该修订目录中的实际绑定，未知设备/通道返回不存在，不退回全工程。状态含义随点返回，源值类型保持。拒绝草稿、旧已发布版本和行版本变化，逐请求同一角色绑定授权及最终出站重查与旧接口相同。不读取工程原文件、生成来源或画面正文；不全量装载逻辑点再做分页。

分页能力不改变导入、生成、转发、运行分区预算，不构成10万点采集转发容量验收。

2026-11-02 集控资料暂存增量：`scheme=central` 接受至多100来源、200份点表（每来源32份上限仍在）；其他业务保持16来源/32份。单份2MiB、全部非PDF原件8MiB、PDF总128MiB及原件摘要校验保持，跨来源文件总数由服务端校验。GET setup、POST setup 和附件下载使用独立的输入/版本读取，不装载逻辑点、通道、设备目录或画面；计数来自同一数据库快照。保存仍只变更资料、草稿版本和操作凭证，保持CAS、原件引用、生成基线只读及未知结果核查。自动组态仍限2000行，100来源资料可保存不代表10万点可生成或发布。持久格式与工程包参与器不变。

## 持久分批资料检查（schema47）

- POST `inspection/start?projectId=…`：`schemaVersion:"1",projectId,revisionId,taskId,expectedSetupRowVersion,expectedRevisionRowVersion`。任务ID由客户端生成并保留；相同ID、主体及输入版本可读回，其他复用409。
- GET `inspection?projectId=…&taskId=…`：返回原任务；仅创建者且当前同条工程角色具备工程导入/结构编辑等原组态权限可读取。
- POST `inspection/step?projectId=…` 或 `inspection/cancel?projectId=…`：`schemaVersion:"1",projectId,taskId,expectedTaskRowVersion`。step最多检查一份原件；CAS竞争409；未知结果先GET原任务，不自动重提写入。
- 响应 `{schemaVersion:"1",projectId,task:<inspection-task.schema.json>}`，任务永久明确 `generationEligible:false`。completed仅表示所有文件均检查过，须结合errorCount和每文件complete判断结构问题。检查编码、表头、记录列宽/格式及总行数，不验证104类型/地址/全局来源唯一性，不生成点或发布。多工作表须选择；autoRecognize多表模式本阶段明确拒绝，不悄悄少读工作表。
- 每工程最多32任务，每任务至多200份报告、每报告20条问题、持久正文512KiB；原件沿现有2MiB/8MiB预算，单次扫描最多11000记录、任务最多100000数据行。持久任务包含版本/摘要绑定和检查结果，不重复存原件或全部行。每步重核当前输入与草稿基线，变更返回409；GET仍可查旧证据。客户端暂停只停止请求下一步，已完成一步保留；服务端无后台自动执行。
- 新表由 MySQL 迁移 47 创建，FullBackup参与器 `project.engineeringInspections` 保留任务证据；FullProject/克隆不导入旧主体任务，不赋予继续执行资格。新增动作使用既有 `project.import` 等同条绑定权限，不新增权限或现场能力。


### 104输入语义检查增量

新建任务可选附带`validation:{profile:"iec104-input-v1",completed:false}`；当前服务新建时总是附带。缺少该字段的历史任务继续按原结构检查执行，不自动升级证据。逐文件检查完后，新任务仍为pending；下一次step执行有界的全输入语义检查，成功提交后validation.completed=true且state=completed。语义阶段为一个可重做的检查步骤，没有持久化全部解析行；中断/未知结果仍核查原号。rowVersion等于报告数+1+（语义完成为1，否则0）+（取消为1，否则0）。

复用组态字段映射/默认值与逻辑点绑定校验，检查稳定来源键、点名、IOA、类型标识与点类型、IP/端口/公共地址/节点格式和通道参数一致性；在当前输入内检查同通道跨文件来源键重复、同物理端点/公共地址/IOA/类型重复以及跨通道重复采集端点。源键不能由IOA或名称推断，来源键最长256字符；不检查节点实际登记/在线、现有草稿冲突、输出映射或现场协议互操作。规范化IP用于比较，不做DNS查询；IPv4映射IPv6按IPv4比较。全输入至多10万行、来源键、输入地址和端点归属索引各至多10万项，索引用SHA256固定长度键，不保留整行；原件预算保持。语义完成不代表无错误，须结合errorCount与complete；generationEligible仍为false。

新任务要求每个采集来源至少有一份点表；非104来源报告不支持，不按104解释。带CP56时标的类型要求明确装置时区。解析期间每256次检查回调或100毫秒重新核查授权，提交和最终出站仍无条件重新授权；未授权解析结果不会提交或返回。

### 解析候选持久暂存与差异分页（schema49）

完成当前版本的零问题104输入检查后，可按[暂存接口约定](staging.md)创建候选任务。正式页面每步最多500行、每页50行，刷新后核查原号续跑。对应契约为[任务](staging-task.schema.json)、[候选行](staged-row.schema.json)与[分页响应](staging-page.schema.json)。状态计数守恒、行号顺序、主体与版本一致性由领域编解码及Repository再次验证；JSON Schema不替代这些约束。

候选始终generationEligible=false；来源移除和冲突不自动执行删除或覆盖。未知结果先查原号。页面清理当前候选后才新建任务，完整任务凭证仍保留；每工程最多4个保留数据任务和32个凭证，清理候选不释放32个凭证预算。

### 候选处理决定与变更计划（2026-11-03）

在既有schema49记录上新增可选[decision](staging-decision.schema.json)与[reviewPlan](staging-review-plan.schema.json)，接口和预算见[审阅契约](review.md)。正式工程页可逐点保留现状、采用来源或申请删除来源已移除点，选择现有设备主归属，并重新核对全局输入及现有引用。默认不删除；计划预检通过不授予生成、发布或控制。含候选工作流的修订不能绕过决定调用旧整体生成接口。

### 分批草稿准备（2026-11-03）

新增 POST `staging/prepare`、可选任务 `preparation` 和行 `prepared`；冻结计划、每批500行、原号核查和完整备份语义见[准备契约](preparation.md)。准备结果不修改工程模型；整套提交和大容量来源基线尚未接通。

### 2026-11-03 整套准备核验

新增 POST `staging/verify` 和任务可选 `verification`，有界重读并核对点策略、摘要、主归属和引用。回执明确未提交，不改变生成或发布权限；见[核验契约](verification.md)。

- [代表装置候选整套提交](commit.md)：2000候选行预算、原任务核查与原子草稿写入。


`POST /api/v1/engineering/check-point-file?projectId=…` 按 `point-file-check.schema.json` 对刚选择的单份原始点表做无状态检查。使用与快捷生成相同的 CSV/TSV/TXT/XLS/XLSX 解析、自动识别和逐行规则；连接参数使用检查专用值，不要求先填写装置地址，也不读取或写入草稿、不生成正式点位、不发布。请求携带当前会话、精确 Origin 和 CSRF，同一绑定需具备工程导入/编辑权限，结果返回前再次授权；正文最多约 2.8 MiB，原件仍限 2 MiB，沿用工程单任务入场。响应绑定通道、文件 ID 和 SHA-256，最多返回 20 条问题及受限样例，`generationEligible=false`，不提供 planToken。此检查不代替保存/发布时对全部通道、累计点数及现有工程引用的核验。

2026-11-25：普通采集点表的无状态检查在采集转发、辅控、集控间统一调用 `planEngineeringPointFile` 和同一有界回执投影。辅控不再在此入口合成 `auxiliaryDraft` 或调用结构生成；设备布局、运行映射和跨文件/工程检查保留在显式结构和保存/生成阶段。本机采集页直接传递相同 `file` 对象并保留相同诊断，旧本机列映射 API 继续兼容。

### 2026-11-27 点表单位与地址批量核对

普通点表文件可带 `sheetReviews`（最多32表），每项绑定 `sheetName`、识别 `ruleVersion`；`units` 最多64项 `{signalId,unit}`，只补原表/明确点名单位均缺失且唯一识别的模拟量，人工单位优先。单位选择不转换点值或倍率，也不把建议值视为现场确认。

可选 `address` 为 `{mode:"column",column,offset}` 或 `{mode:"sequence",start}`；列号0～63，偏移量为±16777215内整数，结果地址0～16777215。省略表示保持原有规则，空白/非法原地址不得回退默认编号。重复地址及已有点地址变化复用原完整校验和逐点决定。不同工作表独立设置；旧输入无此字段行为保持。

原检查和规划响应的文件证据增加可选 `review`（规则版本、行数、按角色统计的缺单位数和最多3个原表样例、当前设置）；地址样例新增 `column_offset`、`sequence_review`，单位来源新增 `reviewed_missing`。页面按文件SHA和全部映射设置绑定证据，应用后重新检查；清除设置及取消通道编辑均可恢复。三业务共用原检查/保存通道和授权，未新增写接口、数据库表或自动发布。

### IEC 61850 MMS 采集

转发、辅控、集控的受管工程在「采集配置」中新增通道时可选 IEC 61850 MMS。填写装置 IP，导入 SCD、CID 或 ICD。模型只有一个 IED / 接入点组合时自动选中，有多个时手动选择。订阅报告并选择测点。通道名称默认取 IED 名称，MMS 端口默认 102，两者可展开「高级设置」修改。工程有多个采集节点时需选择负责节点。对配置多个客户端实例的报告，须填写分配给当前客户端的实例号。保存通道后，沿用工程检查、生成和发布流程。IEC 104 和 MMS 通道可以由同一节点采集。

`POST /api/v1/engineering/scl-upload` 使用 1 MiB 以内的顺序分块和原文件 SHA-256。`POST /api/v1/engineering/scl-catalog` 读取当前会话的上传件，或按工程修订复查已保存原件。目录按 100 项分页，返回装置或指定接入点的报告与候选测点。请求和响应分别定义在 `engineering-api.schema.json` 的 `sclUpload`、`sclUploaded`、`sclCatalogRequest`、`sclCatalogResponse`。两个入口沿用工程编辑授权和 CSRF 校验。

工程保存原件及摘要，单份文件和单修订所有原件合计上限均为 128 MiB。运行包只携带所选接入点及其类型模板。点身份由通道、IED、接入点、域和对象引用确定。替换原件后，相同引用沿用原点 ID；类型变更进入工程检查。ST 支持布尔和 Dbpos，MX 支持选定整数类型和 FLOAT32。报告覆盖相应属性时采集设备品质和源时标。报告须提供可核验的 RptID、DataSet、ConfRev；省略 DataRef 的报告还须能读取与 SCL 成员顺序一致的在线数据集目录。

本功能依赖匹配版本的 PowerCommFramework Core 和 App。配套框架提交为 `49faf5da31f6`，补丁和验证步骤见[接入记录](../../../../docs/verification/IEC61850采集接入-2026-11-27.md)。
