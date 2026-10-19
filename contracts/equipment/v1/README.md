# 设备目录契约 v1

首个切片提供同工程修订内的站点、有限区域树和手工设备目录，包含实例内静态属性定义、属性值、点位槽和既有逻辑点引用。载荷使用 `schemaVersion: 1`，完整配置以一个有界快照原子保存；旧工程没有记录时返回空目录及 `rowVersion: "0"`。本契约不建立点位主归属、不产生采集来源、不授予祖先范围权限、不包含模板或控制。

## 接口

| 方法与路径 | 输入 | 授权及结果 |
| --- | --- | --- |
| `GET /api/v1/equipment/draft` | `projectId`, `revisionId` 查询参数 | 同条工程范围绑定核验 `equipment.read`、`project.edit`、`point.edit`；返回目录及修订/目录版本 |
| `PUT /api/v1/equipment/draft` | `schemaVersion`, `projectId`, `revisionId`, `expectedRevisionRowVersion`, `expectedDirectoryRowVersion`, `operationId`, `directory` | 当前会话、Origin/CSRF；同条工程范围绑定核验 `project.edit`、`project.structure.edit`、`equipment.edit`、`point.edit`；只写草稿，提交前再次核验当前会话授权 |
| `GET /api/v1/equipment/published` | `projectId` 查询参数 | 同条工程范围绑定核验 `equipment.read`、`point.read`；服务端选择已发布修订，点值沿既有实时接口逐次授权 |
| `GET /api/v1/equipment/operations` | `projectId`, `operationId` 查询参数 | 同条工程范围绑定满足上述全部写权限且为原操作主体；读取持久操作回执，不能恢复旧授权 |

接口定义见 `openapi.json`，目录 schema 见 `equipment-directory.schema.json`，写入与读响应/回执 schema 见 `equipment-api.schema.json`。版本及所有 64 位整数使用十进制字符串；属性 `bool` 是 JSON 布尔，`int64`/`decimal`、日期、UTC 日期时间及其他属性值是字符串。未知字段、未知类型、类型错误和无效引用拒绝。

2026-10-16 兼容新增：published 响应携带可选 `projectScheme: auxiliary|central|forward|custom`，从相同已发布修订的既有工程资料读取，无资料的旧工程为 `custom`；草稿响应不增加此字段。方案仅决定默认呈现，不是产品能力或授权。正式客户端接受旧响应，缺省保持图元画面；`auxiliary` 默认固定辅控业务页面，可显式切换原图元画面。模块按已发布设备类别装配，点值经现有运行目录解析可信来源并逐点授权，未映射类别放入“其他设备”，不按名称猜分类。本增量不新增实体、迁移、点表或执行权限。

记录级工程包载荷见 `equipment-package.schema.json`。目录参与 `FullProject` / `FullBackup`，本切片明确拒绝 `SanitizedTemplate`；操作证据仅参与 `FullBackup`，普通导入及克隆不安装原成功操作回执。记录编解码不代表完整工程包执行任务已经完成。

保存同时校验修订和目录版本。`operationId` 在工程内唯一，相同身份及完整输入摘要重放返回原回执；同 ID 不同输入拒绝。回执包含工程、修订、操作 ID、目录/修订版本、内容摘要及 `replayed`，不返回重复全目录。客户端重新读取目录核验。提交不确定时以原操作 ID 查询，不能换 ID 自动重放。

## 领域约束

- 目录最多 2 MiB；站点、区域、设备合计最多 2000 个。区域深度最多 8，同站树，禁止孤儿和环。
- 每设备属性定义、属性值、槽和绑定分别最多 128 项；所有定义、值、槽和关系合计最多 10000 项。一个槽最多一个点，同一实际点可被多个槽引用。
- 稳定 ID 为 1～64 个 ASCII 字符，首字符字母或数字，其余可用字母、数字、`_ . : -`，禁止末尾换行。名称 1～128 字符；类别 1～64 字符；编码最多 128、说明最多 2048、单位最多 64。
- 编码保留原展示文本，以 Unicode NFC、去首尾空白、大小写折叠计算唯一性：站点工程内、区域同站同父下、设备同站下唯一。空编码不参加唯一性。
- `parentAreaId`、`areaId` 空字符串分别表示站点下一级区域、直接挂站设备。区域类型为 `general/voltageLevel/bay/building/floor/room`。
- 属性定义类型为 `bool/int64/decimal/text/enum/date/datetime`。整数必须是 canonical int64 字符串。十进制数最多 38 位数字、不用指数、精度 0～18，使用字符串精确比较上下界；不经浮点转换。文本长度默认 256、最大 4096；枚举最多 128 个稳定键/标签。日期为 `YYYY-MM-DD`；日期时间为 UTC `YYYY-MM-DDTHH:mm:ss.sssZ`。
- 点位槽允许 `single_point/double_point/analog/counter/enumeration/text` 中非空类型集合；仓储在同修订逻辑点上核验类型与精确单位。改变单位标签不执行换算。
- `pending` 设备可以缺必填属性/槽；`ready` 必须满足全部必填定义。任何已填内容始终严格校验；pending 不伪造实时读数、不停用逻辑点、不授予控制资格。

公开错误复用参数无效、无权限、版本冲突、容量超限、存储不可用和提交结果未知分类，不返回 SQL、内部路径或凭据。本切片只允许工程范围操作；站点/区域/设备范围授权、主归属与安全图安装留待后续契约，不通过目录引用扩大点权限。


辅控显示类别与角色的兼容约定见[专属卡片显示约定 v1](auxiliary-cards.md)。它使用现有字段，不新增模板实体、跨进程字段或采集/控制权限。

## 辅控固定页面配置（2026-10-16）

目录新增可选 `auxiliaryPresentation: {schemaVersion: 1, enabledModules: [...]}`。模块稳定键为 `fire/security/monitoring/environment/lighting/water/power/general`，最多8项且不可重复。缺省沿用旧工程按设备类别推导；显式空数组表示不展示业务模块。配置作用于工程内所有站点，启用但尚无设备的模块保留空入口。隐藏模块仅改变固定页面导航和总览，不删除设备/逻辑点、不停止采集或告警；告警中心仍保留全站相关告警和设备详情。

该字段属于既有设备目录 JSON，同目录 CAS、审计、授权、草稿继承及发布；不新增表或列。三库既有目录 JSON 存储无需 DDL 变更。完整工程/完整备份记录包含此字段，克隆保留模块稳定键（无工程或设备引用需重写），缺省字段的旧记录规范字节不变。旧读取器遇到新字段应拒绝，不得忽略后覆盖丢失。

设备卡片类别显式固定为 `aux.<type>.v1`；调整类型先展示角色与绑定差异，再由工程人员应用到本地草稿。保留既有槽、绑定和人工属性，不按名称自动绑定逻辑点；角色重复、类型/单位不符、必选角色缺少或未绑定均逐项显示。绑定点须从同修订授权点表核对，未读全时标记未核验。当前词典只有v1，无可升级版本时不伪造升级。预览不读取现场值、不生成告警/控制，也不保存或发布。

## 辅控专用监视（2026-10-18）

设备可选新增 `auxiliaryMonitoring` v1，配置消防拓扑、安防防区、视频/巡视目录关联与专业量测角色。字段、极性、引用、预算及克隆语义见[专用监视契约](auxiliary-monitoring.md)，实际范围见[接口说明](../../../docs/interfaces/辅控专用监视与子系统关联.md)。复用现有目录存储/授权/发布与包参与器，不新增DDL、控制或外部网络入口。

正式设备工程页支持有界的[专用监视接入清单](auxiliary-monitoring-import.md)JSON输入，先预览完整差异，再应用到本地pending目录，已有槽改绑/解绑整批拒绝。此输入不是HTTP消息或工程包；产生的设备目录仍沿原双CAS、权限、审计、包参与器和授权发布。
