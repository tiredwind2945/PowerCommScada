# 配置生命周期 v1

配置编辑与运行配置分离。持久草稿绑定基础运行版本与规范内容摘要；发布只接受该不可变草稿身份，不能提交另一份配置。保存草稿不调用运行进程。发布后分别核验数据库发布版本和节点实际运行版本，已发布不等于运行成功。

本机 SQLite 适配沿用 `/api/forward-local/v1` 会话、Origin、CSRF 和固定管理员范围，新增：

- `POST draft`：`{schemaVersion:1,draftId:"<UUID>",expectedGeneration:"0",configuration:{...}}`，幂等保存不可变草稿。相同身份不同内容拒绝。
- `GET draft?draftId=<UUID>`：读取原草稿及状态，包含 `draftId`、`baseGeneration`、`sha256`、`state`、`publishedGeneration`；默认只返回元数据；`includeConfiguration=true` 显式读取完整不可变候选。
- `POST publish`：`{schemaVersion:1,draftId:"<UUID>"}`，发布指定草稿。重复调用只查询已有发布；进入 publishing 后不重发。中断且未提交的发布保持 unknown，先核查原号，不自动重建或再次下发。

状态为 draft / publishing / published / failed。`publishing` 不表示数据库已提交；`publishedGeneration` 仅在配置与草稿发布记录同一 SQLite 事务提交后赋值。已发布记录的运行状态由当前运行进程核验；旧记录不得冒充当前版本。旧库 v1 原位迁移至 v2，现有配置及 generation 不变，不自动生成或发布草稿。

最多保存 16 个草稿/回执，配置载荷合计 128 MiB，单份仍为 64 MiB。达到预算时按创建顺序清理 published / failed 终态回执；不得清理 draft / publishing，无法释放预算时拒绝新草稿。已清理的旧身份返回 DRAFT_NOT_FOUND，不能作为重发依据。配置 ZIP 是当前发布配置的导出，不包含未发布编辑及操作回执；导入作为新草稿，须经发布才生效。

兼容 apply、备份恢复入口在服务端组合保存草稿和发布，不保留直接写运行配置的第二条管理路径。工程服务沿用现有修订/工件/发布任务及授权；两适配遵循同一生命周期，但本机配置格式与完整工程格式尚不互换。

## 共用网页配置用例（2026-11-25）

正式采集页和本机配置客户端通过同一个配置编排边界执行：保存草稿 → 准备草稿 → 发布该草稿。准备允许工程检查与生成推进草稿行版本，发布只接收准备返回的草稿引用。准备失败不得下发；只保存时不得发布；同一个编排器拒绝重叠操作。每一步完成后复核当前工程/会话代次，写入结果未知由存储适配读取原任务，不由编排器重发。

本机适配明确提供 `saveDraft(configuration, baseGeneration)` 与 `publishDraft(draft)`。前者仅持久保存不可变草稿，后者携带前者回执中的 UUID、基础版本和摘要；已发布回执只核验实际版本，发布中与失败回执不再次下发。“保存并生效”是两步的组合操作，不增加第二套直接改运行配置的模型。

平台适配保留工程初始化、双版本保存、检查令牌、原子生成及单节点/分区发布。向原控制器交接发布表示已开始处理，不能作为发布完成或节点就绪回执。后续仍由原任务、当前授权与实际运行目录确认完成。本次不改变 HTTP URL、载荷、权限字典或 SQLite/工程包格式。


2026-11-25 补充：`GET drafts` 返回最多16条、按创建顺序倒序的完整性已核验元数据；`POST draft/discard` 携带 `schemaVersion`、`draftId`、`expectedGeneration`（草稿基础版本）及 `sha256`，只允许按原回执丢弃 draft / failed，publishing / published 拒绝。所有本机 JSON 成功回执携带 `instanceId`，v4 使用实例 UUID；旧独立模式使用目录摘要作命名空间，原号不存在时仍保持待核查，不自动重发。

本机采集通道可携带可选 `pointTable:{schemaVersion:1,file,generated,resolutions}`，直接保存工程文件、来源基线和处理选择。配置格式版本及 SQLite 表版本保持，原草稿/配置 ZIP 自动保留此资料；旧配置没有此字段时继续读取为 normalized 来源。替换旧点表必须先逐项匹配并明确确认建立来源，不按行号或地址猜测改名；不一致时拒绝。`point-table/parse` 的共享文件载荷可带 `reimport:true,resolutions:{...}`，委托工程规划器三方合并，返回 `reimportReport`；不会保存或发布。

大规模 IEC 104 点表：容量按工程累计，多通道仍各自导入（单份不超过 2 MiB、10,000 数据行）。大来源基线可写为 `pointTable.schemaVersion=2`，`file` 和 `resolutions` 原样保留，`generated` 保存 `{bytes,packed,sha256}`。`packed` 为 Base64 编码的 Qt zlib 数据，`bytes` 是原 JSON 大小；读取须核对规范 Base64、压缩头、精确解压长度、完整输入、SHA-256、工程语义及通道/文件归属。每通道压缩基线展开上限 32 MiB。旧版基线可继续使用且摘要不变，新基线不可回退给只认识 v1 的程序。

本机运行配置的规范 JSON 仍限 128 MiB（不计 IEC 104 点表来源）；独立的 IEC 104 原件与重导资料预算 64 MiB，总配置 192 MiB。原先整体不超过 128 MiB 的历史配置仍兼容。SQLite 和 ZIP 顶层格式未变。本机采集页只重新解析发生变动的通道，发送该通道的点和映射引用，保留其他通道原件、点 ID 和转发映射；合并结果仍整体校验并使用既有配置代次提交。

`GET directory` 去除来源基线和原文件；`includeSourceFiles=true` 仅对采集编辑返回 `sourceFile` / `sourceResolutions`，仍不传逐点基线。浏览器在首次写入前持久保存原标识，跨标签 Web Lock 保护同一实例/工程；刷新只查原回执，未知发布不重发。恢复入口可显式继续发布已保存草稿、恢复编辑或丢弃已知未发布草稿；恢复编辑先核对基础版本，再按原摘要取回候选，保留候选中的点和转发关系。恢复编辑期间原草稿继续保留，只有替换草稿确认保存后才按原摘要清理；恢复编辑后刷新仍可重新找回原草稿。内存中的未保存输入不自动保存。

本机 Codex MCP 保存的草稿额外返回 `source: "codexMcp"`。只有持久操作回执与草稿 ID 对应时才标记来源。发布仍使用同一不可变草稿和明确的网页确认。见 [MCP v1](../forward/mcp/v1/README.md)。
