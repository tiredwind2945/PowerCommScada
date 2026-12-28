# 辅控现场模型 v1

工程资料新增可选的 `auxiliarySites: {schemaVersion:1,models:[…]}`，仅用于 auxiliary。每站一个 [模型](model.schema.json)，最多 8 站，GLB 原始数据合计最多 128 MiB，每个最多 100 MiB，与其他资料共享工程输入 192 MiB 序列化上限。普通工程资料载荷不含该字段。现场模型跟随工程修订保存、发布、备份及恢复。模型、标定和锚点一起替换，模型摘要变化时编辑器清空标定和锚点。

GLB 2.0 单场景、单内嵌 BIN、静态三角形，仅允许无贴图材质和可选 KHR_materials_emissive_strength。禁止 URI、外部资源、动画、蒙皮、变形和稀疏访问器。JSON 块至多 2 MiB，节点最多 2048，深度 32，材质最多 128，按实例展开后图元最多 2048、顶点 400 万、三角形 200 万。模型摘要为原始字节的 SHA-256 小写十六进制。

每站主模型及最多 12 个可选分区 zones 分别提供精细 GLB 和可选远景 far GLB。分区 ID 在站内唯一。每个分区是可独立显示的场景，所有文件须共用原点、轴向和单位。监控只请求所选场景，具备远景时按相机距离切换精度。标定和设备锚点为整站共享。

锚点与基准点均为 GLB 场景原始坐标 [x,y,z]，Y 向上。origin 对应现场东、北、高（米），axis 指定水平参考方向。两点水平投影距离至少 0.000001 模型单位。distance 为实测水平距离（米），bearing 为从正北顺时针量起的方位角（度）。按比例统一变换三轴。同一设备只可有一个锚点，锚点仅绑定本站稳定设备 ID。

## 接口

仅在辅控业务装配，沿用工程级设备配置权限。同一条角色绑定须满足操作要求，每次请求和返回前复核。局部设备权限不会取得整站模型。

| 方法 | 路径 | 同一工程范围的权限 |
| --- | --- | --- |
| GET | /api/v1/auxiliary/site-models/published | equipment.read、point.read |
| GET | /api/v1/auxiliary/site-models/draft | equipment.read、project.edit、point.edit |
| POST | /api/v1/auxiliary/site-models/upload | 同保存 |
| PUT | /api/v1/auxiliary/site-models/draft | equipment.read、equipment.edit、project.edit、project.structure.edit、point.edit |
| GET | /api/v1/auxiliary/site-models/operation | 同保存，仅本人保存回执 |

读取参数 projectId、revisionId、stationId。published 必须与当前发布版本一致。返回 schemaVersion（字符串 1）、projectId、revisionId、stationId、revisionRowVersion、setupRowVersion 和 model（未设置为 null）。版本计数使用十进制字符串。

保存参数 projectId。JSON 请求含 schemaVersion（字符串 1）、projectId、revisionId、stationId、expectedRevisionRowVersion、expectedSetupRowVersion、operationId 和 model（null 为移除）。校验来源和 CSRF，仅保存基于当前发布版本的草稿。返回工程保存凭证（action 为 save），结果未知时按 projectId 和 operationId 查原凭证，再读取模型核对。保存不自动发布。

## 分块传输

GET draft / published 追加 view=manifest 返回清单，主模型、分区及各自的远景中以 bytes（原始字节数）代替 glbBase64。改为追加 sha256 和 setupRowVersion 时，仅返回同站同版本清单中的单个文件，类型 model/gltf-binary。旧的无额外参数读取仅用于 12 MiB 以内的单文件模型。

POST upload 参数 projectId、revisionId、stationId，使用同保存的来源和 CSRF 保护。请求 schemaVersion（字符串 1）、projectId、uploadId、fileId（与 sha256 相同）、sha256、totalBytes、offset、contentBase64。按顺序每块 1 MiB，末块可更小。上传绑定会话、授权版本、工程、修订及站点，5 分钟无活动失效，可重传同一块。响应包含 schemaVersion、projectId、uploadId、fileId、sha256、nextOffset、complete、activeRevisionChanged（false）。

PUT draft 的 model 可使用清单格式，新文件附 uploadId，未改变的文件仅能引用本站本修订中已有的摘要和字节数。提交时校验每个 GLB 并持久化为上述自包含格式，临时上传标识不进入工程包。清单和旧内嵌格式不混用。
