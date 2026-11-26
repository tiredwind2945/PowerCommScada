# 辅控位置底图与设备定位

2026-11-26。仅安装固定 `auxiliary` 业务装配；集控和采集转发不装配此接口。通用图形接口 `/api/v1/screens/*`（含批次与 WebSocket）仅集控装配。浏览器业务字段、工程方案及管理员角色不能改变这一边界。

| 方法与路径 | 用途 | 当前工程范围权限 |
| --- | --- | --- |
| GET `/api/v1/auxiliary/locations/draft` | 草稿位置图目录；带 `screenId` 读取详情 | `equipment.read` |
| GET `/api/v1/auxiliary/locations/published` | 当前已发布位置图目录/详情 | `equipment.read` |
| PUT `/api/v1/auxiliary/locations/draft` | 保存底图与整台设备位置 | 同条绑定 `equipment.edit` 和 `equipment.read` |
| GET `/api/v1/auxiliary/locations/points` | 有界查询设备定位所需点元数据 | `equipment.edit`，逐点 `point.read` |

读写载荷复用 [Scene v1](../../../screens/v1/openapi.json) 的单画面、目录和点列表结构。读取已发布版本由服务端选择 activeRevision；草稿必须基于当前已发布修订。列表最多100张/16MiB，单图最多2MiB；点查询每页50条、并发与扫描上限沿原实现。读回与保存均复核当前授权，已发布读取沿安全图打开和最终出站屏障，质量和时标语义沿既有点服务。

位置图只包括CAD背景、设备定位或工程生成的栅格参考底图；不返回接线图 collector、画面跳转、组件模板或绑定槽。PUT拒绝自由图元、装饰修改、画布尺寸/样式修改和局部设备图元拆改；已有设备图元只可整体移动或整台移除，新定位只可添加工作台固定的设备卡片行，设备与点位必须属于当前修订。新底图必须含有效CAD背景，栅格/轮廓由原工程规划生成。底图转换、站点和区域选择仍受原场景校验与仓储引用核对约束。

保存要求Origin/CSRF、`expectedRevisionRowVersion` 与 `expectedScreenRowVersion` 双CAS；仅写草稿，经统一工程发布后生效。结果未知保持原版本读回核验，不自动重发。沿现有仓储与包参与器保留位置资料，没有新增实体、数据库迁移、独立发布或设备操作能力。已有通用图形数据不自动删除或转换；辅控没有通用图形读取/编辑备选入口。旧通用画面批次未知记录仍阻止编辑，不自动当作完成或清除。

辅控的 `/api/v1/history/selection` 继续可用，要求同条工程范围绑定具备 `project.edit`、`point.edit`、`point.read`，不要求 `screen.edit`；集控保留原图形留史授权。
