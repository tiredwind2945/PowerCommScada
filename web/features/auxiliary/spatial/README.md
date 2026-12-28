# 辅控三维示意场景

内置 GLB 来自 EV8000-belta 的 `vobs_qt6/app/graph/graph_studio/assets/spatial/`。Web 只按需加载当前场景，核对 SHA-256 后解析。模型和场景清单不包含现场图纸、设备 ID、测点数据或控制命令。

| 目录 | 场景 | 本地清单版本 | 可关联对象 |
| --- | --- | --- | ---: |
| overview | 全站总览 | 2.0.0 | 仅导航和汇总 |
| environment | 辅控示范间 | 2.1.0 | 5 |
| monitoring | 主变在线监测间 | 1.1.0 | 10 |
| security | 站区安防出入口 | 1.0.0 | 4 |
| fire | 消防设备间 | 1.0.0 | 7 |
| water | 给排水泵房 | 1.0.0 | 5 |
| lighting | 配电室照明 | 1.0.0 | 4 |

环境场景取自源目录根部。环境和在线监测清单分别补充已有的 `cooling_unit`、`transformer` 和 `gas_insulated_bay` 模型节点，版本相应调整，GLB 原样保留。汇聚柜和环境示范间的烟感只用于浏览，消防烟感在消防设备间关联。模型内管线、灯光与仪表仅作示意，现场位置以工程资料为准。

`scene.json` 的 `id`、`version`、`sha256` 标识场景、版本与模型摘要。`instances[].id` 是稳定实例 ID，`node` 是模型根节点，`label` 供显示。坐标以米计，Y 轴向上。保留的源工程 `types` 和 `demo` 不参与匹配。

[关联清单](../../../../contracts/equipment/v1/auxiliary-spatial.json)由 Web 和服务端共用。运行时只叠加已发布目录中同站、可见、模型版本和摘要均匹配的手工关联。站区按业务入口聚合，东西主变共用计数。三维组件复用监控快照、质量和告警规则，工程预览不读取实时值。

替换模型时同步核对本地场景清单、关联清单及目录 schema。几何、节点对应关系或业务含义改变时调整版本，保持旧设备可复核。移除或改名实例前应先安排旧工程的兼容处理。测试入口为 `web/tests/auxiliary-spatial*.test.mjs` 和 `/tests/auxiliary-spatial.html?all`。
