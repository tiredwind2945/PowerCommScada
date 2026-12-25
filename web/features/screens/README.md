# 集控画面编辑器

集控的现行使用流程见[集控组态与报表](../../../docs/modules/集控组态与报表.md)。下面的通用场景和模板格式同时用于维护既有场景资产。

2026-11-26 用户确定唯一监控画面方式：采集转发不提供监控画面；辅控仅使用固定 Web 业务监控页，关闭通用图形组态入口与 `/api/v1/screens/*` HTTP/WebSocket；集控仅使用现有图形组态。辅控楼层底图、设备定位通过受限 `/api/v1/auxiliary/locations/{draft,published,points}` 接口保留，共用场景存储和渲染只作内部实现，不提供自由图元编辑、导航或批量组态。公共采集、转发、告警、历史、报表、权限与维护继续共用。此前“辅控图元备选/按工程方案默认回退”规则由本决定覆盖。

SCADA 工程画面编辑与运行只读展示共用模块。`ScreenEditor.jsx` 处理草稿/场景双版本、属性、图元和点位选择；`ScreenRuntime.jsx` 读取服务端当前已发布修订；`SceneSvg.jsx` 共同渲染二维场景。图形功能只装配到 SCADA，独立 Forward 不引用此业务模块。

## 分层与批量制图

操作见[标准间隔制图步骤](../../../docs/modules/集控组态与报表.md#从一个标准间隔生成-12-回出线)。编辑器使用 `drawing-layers.mjs` 区分可见、可编辑和受保护对象。运行时使用完整场景。编辑命令与拖动在提交历史前检查受保护图元，包括跟随设备变动的导线。临时独显、当前层和智能对齐辅助线不写入工程。

`array-copy.mjs` 预览时建立每个副本独立的图元与分组 ID，保留内部端点关系，按显式选择重接原母线。`bay-bindings.mjs` 使用组 ID 和槽键区分行。每行可以粘贴节点、点 ID，断路器和隔离开关可再填分位值和合位值。只接受当前修订已读取的点目录，确认后每批作为一次历史操作写入编辑区。服务端保存时沿用工程及画面双版本检查、实际点引用和权限校验。

[桌面用例](../../../tests/e2e/central_batch_editor.cjs)在浏览器内隔离草稿和点目录请求。启动 Web 开发服务后，指定 `TEST_ORIGIN` 和 `CHROME_BIN`，从仓库根目录运行 `node tests/e2e/central_batch_editor.cjs`。可选 `BATCH_SCREENSHOTS` 目录保存预览截图和两份测试场景，含模拟点位的 `mapped.json` 仅供测试。

## 组件母版和实例更新

[操作步骤](../../../docs/modules/集控组态与报表.md#组件母版与实例更新)和[快照契约](../../../docs/interfaces/图形场景与画面接口.md#母版快照和实例版本)分别说明用户操作和持久化边界。`master-library.mjs` 创建和保留带稳定成员 ID 的快照，`master-adopt.mjs` 以唯一结构匹配接入旧组。普通跨图剪贴板移除母版引用。引入母版和组件文件导入保留其快照 ID。解组或解除关联后不再接收更新。

`master-merge.mjs` 比较基准、实例和目标值。位置使用多数成员的共同偏移，无法确定原点时拒绝位置相关变更。保留图层、组和业务身份，保护已有插槽及外部接线。已放置成员维持原叠放顺序，新增成员参照相邻成员放置。运行渲染不依赖母版查询。

`master-updates.mjs` 按画面检查基准快照，列出本地保留项与冲突，再校验所选结果。`batch-save.mjs` 接收已有画面的行版本表，沿用原操作号核验机制。新增画面仍按行版本 0 创建。启动 Web 开发服务，指定 `TEST_ORIGIN` 和 `CHROME_BIN`，运行 `node tests/e2e/central_component_masters.cjs`。可选 `MASTER_SCREENSHOTS` 指向已存在的输出目录。测试使用内存草稿，只有 `sample.json` 是去除点位后的导入示例。

## 动态显示和运行面板

[操作步骤](../../../docs/modules/集控组态与报表.md#动态显示与运行面板)和[场景字段](../../../docs/interfaces/图形场景与画面接口.md#多条件动态显示)分别说明使用和兼容性。两项扩展均限普通集控场景，沿用场景草稿、发布和工程包路径。

- `DisplayRulesDialog.jsx` 和 `display-rules.mjs` 共用条件判定逻辑。编辑器模拟值仅在弹窗内存在。运行读取同图已授权的主绑定或附加状态，按原始精度比较。显示结果不参与其他条件的计算。
- `PanelTools.jsx` 创建及编辑历史、告警、嵌入面板。`scene-composition.mjs` 校验依赖和容量，复制时按图元 ID 重映射条件来源。普通跳转不进入嵌入图。
- `useScenePanels.jsx` 按根画面和修订管理子图，重用同一子画面的订阅。草稿只取布局，发布视图在首次同步后启用动态子图。子图加载、超时、失联或撤权时不显示旧内容。
- `panel-data.mjs` 复用历史和告警客户端。同一逻辑点和时段只查一次聚合，最多两个并发查询。跨面板共用一次活动告警读取，分别应用筛选。`DataPanels.jsx` 和 `SceneOverlays.jsx` 在场景内绘制只读 SVG。

回归用例见 `web/tests/screens-{display-rules,panel-data,scene-composition}.test.mjs` 和 `tests/e2e/central_dynamic_panels.cjs`。桌面用例使用本机 Vite 测试入口（默认端口 5191），画面、目录、历史、告警和订阅均用模拟响应。

## 电气分析、跨图接线与旧图转换

- `electrical-model.mjs` 校验电源、节点和端口的图元类型、端子与字段。`electrical-edit.mjs` 从同一工程修订构造两张新的草稿，通过既有批次客户端和版本检查原子保存。普通编辑动作不能单独移除跨图端口。
- `scene-composition.mjs` 先遍历可见嵌入图，再去重访问互相引用的电气对端。纯电气对端不展开其他面板。`useScenePanels.jsx` 只向计算传入从根图可达且已同步的授权读数。
- `electrical-graph.mjs` 分别维护设计连接、确定导通、可能导通和电压区，按端子给出来源、推算状态与诊断。`ElectricalTools.jsx` 的手工试算值只存放在弹窗中。`TopologyView.jsx` 绘制状态标记和图例。
- `legacy-import.mjs` 在浏览器本地把三类文件转为普通场景及 JSON 损失报告。只解析数据，不挂载原始标记，不加载脚本及外部资源。[格式范围](../../../docs/modules/集控旧图转换.md)和[双图练习](../../../docs/modules/集控组态与报表.md#跨图接线)包含样例。

运行 `node tests/e2e/central_topology.cjs` 可联调编辑器和运行视图。测试入口默认使用本地 Vite 的 5191 端口，可用 `TEST_ORIGIN` 指定测试服务器，设置 `TOPOLOGY_SCREENSHOTS` 到已有目录可保存截图和双图草稿。

## 设备模型与图模校验

[组态流程](../../../docs/modules/集控组态与报表.md#图模校验与设备模型成图)和[标记契约](../../../docs/interfaces/图形场景与画面接口.md#设备模型成图与图模校验)共用现有画面草稿、设备目录和授权点目录。设备槽与组件槽使用各自的标识。仅 `modelRef` 标记的成员参加自动更新，普通 `equipmentId` 关联和集电组仍可核对引用。

- `equipment-audit.mjs` 以稳定点 ID 查询并逐页检查工程版本，限制为 4 个并发请求。查询超过本图来源点预算加 256 个新点，或请求次数超过该上限再加 64 时，停止并提示分批选择。多来源点只沿用该槽已经有效的节点或显式选择。
- `equipment-drawing.mjs` 生成普通图元和设备组。按角色比较受管字段、基线与模型内容，位置和接线独立保留。选定增量后再按实际空位排布新增设备，保护隐藏和锁定成员。校验冲突单独列出。
- `EquipmentModelDialog.jsx` 在授权失效时清空目录和预览，应用前复查目录及点位。变更复用编辑器单步历史。保存、发布、工程包恢复继续由服务端核验。

[浏览器回归](../../../tests/e2e/central_equipment_model.cjs)使用内存草稿和模拟设备目录，覆盖多来源选择、手工修改、版本变化、授权失效和从 G 图转换后建立手工关联。设置 `MODEL_SCREENSHOTS` 为已有本地目录可保存截图和三份场景用于契约检查。

## 一次接线与单线图

[`PrimaryWiringDialog`](PrimaryWiringDialog.jsx) 分开处理目录模型保存和画面应用。[`primary-draft`](primary-draft.mjs) 管理目录编辑和原操作核查，设备类型与端子定义见 [primary-wiring](../equipment/primary-wiring.mjs)。[`primary-layout`](primary-layout.mjs) 从显式的端子与连接节点生成带锚点的图元，[`primary-update`](primary-update.mjs) 按站点生成可撤销的差异，[`primary-references`](primary-references.mjs) 核对画面标记与目录引用。手绘线、设备监视图和一次接线分别维护。

参见[使用步骤](../../../docs/modules/集控组态与报表.md#一次接线模型与单线图)、[引用契约](../../../docs/interfaces/图形场景与画面接口.md#一次接线模型与单线图引用)与[桌面用例](../../../tests/e2e/central_primary_wiring.cjs)。在仓库根目录运行 `node --test web/tests/screens-primary-*.test.mjs`。

### 标准化成图

`PrimaryWiringDialog` 使用同一草稿和站点打开 `StandardSchemeDialog`。`standard-editor.mjs` 维护方案参数、编号、已有设备选择和两类差异清单。`standard-schemes.mjs` 按真实端子关系识别 10 kV 单母线和分段，按站点唯一编码建议空项。编译只补充确认范围内缺少的节点、一次设备及端子连接，原设备、槽、绑定、其他站点和已接端子保持原样。

`standard-layout.mjs` 计算水平母线、分段和整列间隔，调用共用的标签、端子锚点与正交路由。`standard-update.mjs` 根据稳定引用匹配图元，处理原位补缺、向外扩建、按断路器 ID 选择局部重排或显式方案重排，核对图层、外部接线、分组、抽头、碰撞和画布边界。图面更新作为单次编辑应用。模型有变化时 `prepareStation` 接收 `kind: 'standard'` 和已确认的 `merged`，当前图不重算布局和卡片，其他图按原范围预览，用户显式选择后参与联合保存。

运行 `node --test web/tests/screens-standard-*.test.mjs` 验证方案、布局、增量和联合提交。桌面流程见 [central_standard_schemes.cjs](../../../tests/e2e/central_standard_schemes.cjs)，设置 `TEST_ORIGIN` 指向本地 Web 测试入口，`STANDARD_SCREENSHOTS` 可指定截图目录。

#### 方案版本与复杂接线

`SchemeManagerDialog` 与普通模板共用接线审阅、量测、预览和提交逻辑。`scheme-compiler.mjs` 按模板生成节点和设备角色，检查站点、设备归属、端子方向与电压，再生成候选目录。`scheme-layout.mjs` 布置双母线、内外桥及主变、PT 和接地支路。`scheme-crossings.mjs` 只根据母联、平行母线和有端点依据的引线绘制跨线标记。

`scheme-versions.mjs` 维护旧版识别、实际接点偏差、v1 至 v2 出线升级与槽角色。`scheme-review.mjs` 把目录、方案、已确认画面和差异合成同一次预览。基础接线与方案基线分离，只有用户核对后才通过全站联合保存写入。按设备和槽核查授权点，既有方案槽可以区分多个同名槽，但不能跳过来源和分合语义确认。

运行 `node --test web/tests/screens-scheme-*.test.mjs`。桌面回归使用 `node tests/e2e/central_standard_schemes.cjs --versions`。隔离 MySQL 脚本 `tests/acceptance/run_screen_scene_mysql.py` 的 `--standard-versions` 包含三组复杂接线、读回和回滚用例。

#### 整站拆图与复用

`StationBookDialog` 从已保存的目录和完整画面清单开始。浏览器本地的 `station-template.mjs` 只交换[站型结构和显示需求](../../../contracts/screens/v1/station-template.schema.json)，按目标站设备编译接线，保留共享节点，拒绝覆盖冲突端子。`station-split.mjs` 先按间隔拆分再排版，分别生成导航和互指端口，核对设备、节点、引线和电气连通分组。

`station-book.mjs` 汇总配点范围，跨站时排除其他站设备槽引用的点。逐图布置量测后复用全站校验，虚拟空图只参与本地比对。`station-data.mjs` 和 `batch-save.mjs` 区分已有图更新、新图创建和移除回执，沿用原操作号核查并读回完整清单。联合新建只提交新图和目标目录，禁止混合更新。

在仓库根目录运行 `node --test web/tests/screens-station-{book,template,split}.test.mjs`。桌面回归为 `node tests/e2e/central_standard_schemes.cjs --station-split`，追加 `--empty-station` 覆盖从零张画面开始并回滚。隔离 MySQL 为 `python3 tests/acceptance/run_screen_scene_mysql.py --build-dir <构建目录> --station-split`。两者共用 `tests/acceptance/generate_station_split.mjs` 的双母线示例。

#### 智能测点与量测

`StandardPointsDialog` 在接线预览内按需读取一次设备槽关联的授权点。`standard-points.mjs` 从已确认的间隔和局部范围生成需求，保存显式选择和变更预览。`standard-matching.mjs` 优先识别设备模板的槽角色，其次使用槽标识和槽名的精确别名，检查类型、单位、来源、重复及已有状态含义。`standard-point-review.mjs` 在应用和联合提交时复核已选点的授权与来源集合。设备槽只给出关联关系，不能据此推定点位主归属。

`standard-measurements.mjs` 为一次开关增加位置绑定，按间隔给模拟量查找连续空位。已生成的读数对随对应的线路末端、进线或分段设备一起重排。`standard-markers.mjs` 与服务端 `StandardMeasurement.h` 同步识别[标准显示项](../../../contracts/screens/v1/standard-measurements.md)。图元仍使用原有运行订阅、品质和时间戳语义。

运行 `node tests/e2e/central_standard_schemes.cjs --measurements` 验证配点与扩建，设置 `COMPACT_DESKTOP=1` 切换到 1366 × 768。隔离仓储验收使用 `python3 tests/acceptance/run_screen_scene_mysql.py --build-dir .build/linux --standard-measurements`，构建路径按实际情况替换。

### 反向建模与图模同步

[`PrimarySyncDialog`](PrimarySyncDialog.jsx) 展示反向建模、接线差异与同步预览。[`primary-direct`](primary-direct.mjs) 按选择拆分直连线，[`primary-reverse`](primary-reverse.mjs) 仅提取明确设备关联与真实锚点。[`primary-compare`](primary-compare.mjs) 按已保存画面、当前画面、目录模型生成逐项决定，缺少引线不会直接清空模型。[`primary-sync`](primary-sync.mjs) 校验完整目录并按所选范围调用正向布局，保存前复查画面行版本、工程修订和目录。同步选择与候选 ID 只在窗口内使用，重新比对后失效。详见[接线差异处理](../../../docs/modules/集控组态与报表.md#一次接线图反向建模与图模同步)。

## 全站图模校验与联合批次

[`StationDialog`](StationDialog.jsx) 从已保存的普通画面、一次接线模型或双向合并预览进入。[`station-audit`](station-audit.mjs) 使用稳定标识统计全站覆盖，按变更前后的端口和子画面关系追踪影响。[`station-plan`](station-plan.mjs) 复用单图增量更新，保留局部图范围，按所选画面重算最终错误。[`station-data`](station-data.mjs) 以完整授权列表、目录和画面版本为基线，并行读取最多四张画面，提交前重查，保存后读回。[`batch-save`](batch-save.mjs) 复用画面批次待核验记录，浏览器仅保存用于恢复核验的标识、摘要和版本。回滚内容由服务端保管。

参见[使用步骤](../../../docs/modules/集控组态与报表.md#全站图模校验与联合保存)、[联合保存与回滚契约](../../../docs/interfaces/图形场景与画面接口.md#全站校验与图模联合批次)。站级测试由 `powercommscada_web_screens_station_wiring` 注册，桌面回归入口为 [central_station_wiring.cjs](../../../tests/e2e/central_station_wiring.cjs)。

## 全站电气分析与运行追踪

[`PowerAnalysisDialog`](PowerAnalysisDialog.jsx) 调用 `loadStationSnapshot` 读取同版草稿，在内存中分别维护基准和试算状态。[`power-network`](power-network.mjs) 按一次设备、节点及端子合并相同对象的重复图示，保留仅在目录中的接线。图上接线与模型冲突时隔离不一致的图示并给出错误。普通图只使用明确的端点和互指同压端口。

[`power-analysis`](power-analysis.mjs) 区分设计网络、确定导通区、可能导通区、同压区和固定导体。逐端子比较供电变化，按电源各取一条最短路径，优先确定通路。变压器作为连接各绕组的独立节点，使用非递归深度优先遍历与低点值判断移除该变压器后每个绕组能否独立受电。接线资料不足时保留不确定性。电气结果与 `auditGraphRecords` 的图模检查合并展示，模拟结果不进入发布凭据。

[`LivePowerTrace`](LivePowerTrace.jsx) 复用运行拓扑已同步的画面和触点状态。只有位置或供电状态变化才重算相同接线的路径网络。运行追踪不会请求草稿目录。操作见[全站电气分析与供电路径追踪](../../../docs/modules/集控组态与报表.md#全站电气分析与供电路径追踪)。单元测试注册为 `powercommscada_web_screens_power_analysis`，桌面回归见[全站试算](../../../tests/e2e/central_power_analysis.cjs)与[运行拓扑](../../../tests/e2e/central_topology.cjs)。

## 图模版本、比对与发布

集控 `ScreenEditor` 从有草稿和无草稿两种入口打开 `GraphVersionDialog`。版本来自工程修订，`graph-versions.mjs` 核对完整目录、画面列表、行版本与工程生效基线。历史恢复只提交版本标识和说明，服务端构造独立草稿。结果未知时锁定写入，使用用户和工程隔离的原号记录查证。

`graph-compare.mjs` 按稳定 ID 比对目录、端子、连接节点及图元。仅画面内图元顺序参与叠放比对。`graph-preflight.mjs` 合并全站检查、普通图及未上图设备的检查，并要求 `checkPublication=true` 的同版服务端校验结果。发布前重新读取并交给工程工作区核对完整发布影响，继续使用已有单节点或分区发布。功能层不直接派发任务。

使用 `node --test web/tests/screens-graph-versions.test.mjs web/tests/bundle-workflow.test.mjs` 检查版本和分区保护。构建正式 Web 后从仓库根目录运行 `node tests/e2e/central_graph_versions.cjs <构建输出目录>`，目录内应有 `scada/web-build.json`。该流程使用本机临时端口、桌面浏览器和隔离接口数据，不接入运行工程。

## 连线与集电清单

分支节点 `junction` 有独立图元 ID 和共享中心端子 T1。现有端子目录覆盖 46 种图元、102 个固定端子，另支持母线任意比例接点。操作入口见[线路编辑](../../../docs/modules/集控组态与报表.md#编辑分支设备和导线路径)。`wire-operations.mjs` 负责分段、插入和同类换型，`wire-editing.mjs` 负责画布落点、拖动后重排与可取消的整批预览。手动应用和拖动都保留现有撤销边界。运行渲染只使用已保存的坐标。

`wire-routing.mjs` 以旋转后的图元外接框加净距作为障碍，始末设备只允许从端子引出。隐藏和锁定层仍参与碰撞检查，普通导线可交叉，大背景和部分装饰边框不作为障碍。正交路径按距离与转弯成本搜索，每轴最多 160 个候选坐标，每条线最多展开 60,000 个状态，沿用 128 点上限。密集画面可能因搜索预算或保守的外接框判断而拒绝布线，失败时不写入直穿障碍的替代路径。

[桌面用例](../../../tests/e2e/central_line_tools.cjs)复用内存草稿接口，启动开发服务后指定 `TEST_ORIGIN` 和 `CHROME_BIN`，执行 `node tests/e2e/central_line_tools.cjs`。可选 `LINE_SCREENSHOTS` 保存过程截图及带模拟点位的测试场景。

`drawicon-geometry.mjs` 和服务端共用[端子清单](../../../contracts/screens/v1/terminals.json)。`wire-anchors.mjs` 按场景或模板独立核对 `startAnchor`、`endAnchor`，线端与端子或母线接点的逐轴误差最多 1e-5 个场景单位。复制和组件实例化只重写选区内的图元引用。旧图按已存坐标显示，图形关联不推断电气拓扑。详见[端点契约](../../../docs/interfaces/图形场景与画面接口.md#连线端点与母线接点)。

`collector-generator.mjs` 使用[十列 CSV](../../../docs/interfaces/集控高密度接线图.md#制图与身份)。未绑定槽位保留占位，不占订阅点数。标注为不适用的角色不生成槽位。分合含义由采集点状态配置提供。

## 工程 DXF 底图与目录设备定位（2026-10-16）

“工程资料 → 生成预览 → CAD 底图与设备定位”复用 `cad-layout-worker.mjs`，从工程保存的原件直接读取，按图层/范围及确认单位转换为嵌入式底图。该路径上传原件到受控工程存储，预算为 2 MiB/份、全部原始输入合计 8 MiB，与下述本地 2.5D 工具分开。`CadEngineeringPanel.jsx` 从真实目录选择设备，`cad-engineering.mjs` 生成普通关联图元和真实点绑定；不按 CAD 符号猜设备身份。

`cadBackground` 与图元 `equipmentId` 的版本化结构见 [工作流](../../../contracts/screens/v1/CAD工作流.md)。背景在编辑、预览和运行共用渲染；画面保存使用双 CAS、提交前当前授权和目录引用校验，仍只修改草稿。原图更新默认保留位置与绑定，显式适配保持 CAD 坐标锚点。点表再次生成保留这些人工画面；静态底图或装饰图元不会把原始辅控数值的图例改成电气分合状态。

## 2.5D 区域监控图生成（2026-10-13）

在“工程配置 → 画面 → 生成 2.5D 子页面”创建动环等区域分图。该工具生成单张子页面，不替换工程首页。没有 CAD 时选择动环、电源或排水布局，调整房间名称、平面坐标、宽深与设备类型/位置；有 CAD 时导入 ASCII DXF，选择图层与源坐标范围，读取底图后框选房间或填写数值。附近 CAD 文字只作名称候选，设备由工程人员补录与核对。

DWG 可先使用单独安装的 ODA File Converter 转换。本仓提供 `python3 tools/ops/convert_cad_for_screens.py input.dwg --output output.dxf`（无桌面的 Linux 可加 `--headless`）；在临时副本上转换，原图和已有输出不覆盖。浏览器导入和处理在本机 Worker 内完成，不上传原 CAD 或调用设备服务。ASCII DXF 不等于所有实体都支持：常用线、折线、圆弧、圆、文字和二维块展开可读，代理、填充等未支持实体明确报告；外部参照和阵列块需在 CAD 中处理后再导入。

正式 SCADA 构建将 CAD Worker 及其依赖合并为独立 ES module `assets/cad-layout-worker.js`，与主 bundle 一起声明为 CMake 构建输出并编入 Qt Resource。服务只注册固定同源路径 `/assets/cad-layout-worker.js`，按 JavaScript MIME 返回并保留 `no-store`、`nosniff` 与 `same-origin` 头；页面 CSP 限制 `worker-src 'self'`。静态资源不是业务 API，不读取请求指定的文件路径。该交付路径需由 Application 资源集成测试和正式 Qt 页面的 DXF 读取共同验证，预览服务能读取产物不代表 Qt 已正确装配。

`layout-25d.mjs` 严格校验本地布局 v1（[schema](../../../contracts/screens/layout/v1/layout.schema.json)），投影成普通 Scene v1 的地坪/墙面/文字和已有设备图元；局部比例保留，墙体及设备高度为示意。最多 24 房间、28 设备、96 墙段，绑定槽预算最多 32；最终仍受 2000 图元和 2 MiB 场景限制。布局可单独导出/导入 JSON，示例见 [动环布局](../../../config/screens/layout-25d.environment.example.json)。布局文件不是新的服务端实体；保存到工程的只有既有场景。

生成回到编辑器时仍未保存，不自动发布或绑定真实点位。已有画面 ID、未保存编辑、只读上下文及画面数量上限均阻止覆盖/生成；保存继续复用现有当前授权、Origin/CSRF 和双 CAS。实际验证及未支持范围见 [生成实施记录](../../../docs/verification/2.5D区域监控图生成实施记录.md)。

`model.mjs` 冻结场景 v1 的基础/电气图元、空白/接线/监控模板与纯编辑动作。`client.mjs` 访问 `/api/v1/screens`，校验返回工程/修订/场景范围，不把版本转换为浮点数。`live.mjs` 按节点和点去重，通过 `/api/v1/screens/subscribe` 订阅服务端逐次授权的完整快照与增量。普通集控画面最多 256 个不同来源点，集电总览加当前设备详情最多 288 点。后台恢复、断线与 `ResyncRequired` 后重新同步。

所有模板默认静态且未绑定；绑定经工程内逻辑点选择器完成。运行保留质量、陈旧/待同步状态、双点四态、精确 64 位值与源/接收时标，不从画面产生设备控制或执行表达式。图片仅接收内嵌 PNG/JPEG，压缩文件至多 512 KiB，声明宽高至多 4096、像素总量至多 16 Mi；外部 URL、HTML、SVG 文件导入和任意脚本不属于本版本。

模型测试：`node --test web/tests/screens-model.test.mjs`。正式构建与统一外壳沿 `web/package.json`；实际验证与剩余边界见 [图形功能实现记录](../../../docs/verification/图形功能实现记录.md)，接口见 [场景与画面接口](../../../docs/interfaces/图形场景与画面接口.md)。


2026-10-13 增加 `station/catalog.mjs` 与 `StationGraphic.jsx`：61 种原创二维站用图元，按环境、消防、安防、多状态电气、交直流、设备状态监测、二次通信、辅控工艺分类。加入分支节点后，图库合计 171 种类型，内置组件合计 20 个；新增十个组件均提供独立命名槽和中性占位，厂站告警计数须绑定权威来源点，不在浏览器统计。

设备实例支持至多八个 `statusBindings`，与主绑定一起计入普通集控画面 256 个不同来源点的限额，并进入相同的授权、发布引用检查和工程包重写。`StatusBindingPanel.jsx` 配置附加点与显式含义；枚举开关需映射 `meaning`，单点和原生双点保留类型语义。旧接点有显式含义时优先使用该含义，旧无含义映射保持兼容；原生中间／矛盾位不能被映射伪装成正常分合。

`equipment-status.mjs` 同时保留所有质量标志，状态徽标在图元边界内布置；运行点值明细包含仅附加绑定的图元及各自时标。复制／组件捕获清除全部真实绑定。详见 [变电站图元与多状态显示](../../../docs/interfaces/变电站图元与多状态显示.md)。


消防八类设备外观由 `station/FireDevices.jsx` 独立绘制，`fire-style.mjs` 提供逐设备配色。图形采用平视圆角、轻轮廓和简洁双色细节；烟感、温感、火焰光学探头、采样装置、手报、声光、主机与分区保持独立轮廓。固定配色用于区分设备，不表示运行正常或告警；当前值沿既有映射文字／质量徽标显示，失效数据使主体灰化。新实例预填相应主体及轮廓色，旧统一粉底及上一版设备默认色自动采用现代版外观，其他用户配色保留；编辑器缩略图使用相同静态 SVG。

`symbol-capabilities.mjs` 统一声明外观编辑能力：40 种 2.5D、8 种消防与图片类型为复杂图元，共 49 种；其余 122 种为简单图元。复杂图元锁定配色、线宽、透明填充及新旋转，尺寸调整保持当前比例；数值尺寸输入保留 X/Y，拖动控制点保持对边或对角锚点。旧配色和旋转继续读取，旧旋转可显式恢复为 0°。能力不写入场景，不改变类型白名单与服务端兼容校验。

`property-editing.mjs` 为属性面板提供原子修改，混选含复杂图元时关闭颜色、线宽及旋转；正常组选区包含全部成员，Alt 可单独编辑组内简单成员。等宽／等高排列遇到复杂成员时整组等比缩放，等尺寸比例不匹配则整次拒绝。点位绑定、状态映射、标签和仪表业务参数保持独立。图库按业务分类及搜索筛选，外观编辑能力在选中图元的属性面板中展示。

40 种 2.5D 图元的设备主体、金属框架、陶瓷绝缘、铜导体、功能面板、玻璃和混凝土由 `isometric/materials.mjs` 提供独立材质配色；`PrimaryDevices.jsx`、`StationDevices.jsx` 将它们应用到各自实际部件。此前统一灰蓝默认及旧消防柜默认在渲染时采用新版外观，其他已存主体／透明／轮廓设置保持兼容，不修改场景坐标或绑定。分类配色不表示运行正常；实时徽标和开合继续沿原语义处理。目录缩略图固定为静态模板，不接受实时值和开合状态污染。

## 可编辑画面模板套包（2026-10-13 增量）

环境、安防、辅控工艺与交直流电源的 32 种二维图元使用 `station/device-style.mjs` 的设备材质配色：探头、门禁面板、摄像机镜头、风机叶片、水泵、铜阀手轮、过滤器、换热片、电池和转换模块分别绘制。首页、各分图、监视组件与图库缩略图共用渲染器。配色表示设备外观，状态文字、接点姿态与质量提示仍由实际绑定决定；真实绑定未确认或质量失效时主体灰化。

旧模板的中性默认填充和轮廓在显示时采用新版材质，不改写已保存场景。其他显式自定义主体色、透明填充、轮廓和线宽继续保留；新实例预填设备配色。没有新增类型、场景字段、资源或接口。

在“工程配置 → 画面 → 新建画面”选择“辅控”或“集控”，逐页预览后点击“添加整套草稿”。辅控提供八页：首页、环境监测、消防监视、安防监视、通风空调、排水监控、交直流电源、设备监控；集控提供四页：首页、110kV 一次图、10kV 配电图、站点监控。两套模板共用画面编辑器和运行画面导航，不增加辅控／集控业务入口或工作区；同一工程可以添加两套画面。

辅控八页使用统一的深靛背景、亮蓝顶光面板与青色细线，编辑画布为1600×1056。首页上方集中四类计数、温湿度和重点告警，主体为六类子系统与三类主设备的九张卡片，窄裁角标题片置顶，左侧使用已有2.5D设备及层叠菱形展台，右侧配置小状态徽标和关键指标；下方以紧凑横条显示通信、事件、品质和计算摘要。设备保留各自原生材质，分类配色不表示实时运行状态。点击卡片直接进入对应分图，不另设进入按钮。卡片使用独立的最上层纯导航命中面，摘要与指标绑定后仍保持整卡跳转；全站摘要值继续沿已有点值详情交互。

标题区保持56高的深蓝裁角，站名、当前画面名与待绑定提示同排；长站名按可读字号拆为两行，完整保留名称，标题与画布增加24高度并同步下移正文。底部八页快捷导航固定在相同位置，并标识当前页；宿主根据导航组原有矩形与文字配色渲染按钮，画布和底栏背景跟随场景背景，不按画面名称或模板ID推断主题。新建辅控套包时填写“站名”，该名称用于八页的可编辑站名文字；当前画面名也为独立可编辑文字。底层生成器收到默认套包名称时，仍显示“站名待填写”。站名文字仅用于画面展示，不读取或查询实际站点。集控模板保持既有标题、浅色画面及顶部导航。

首页保留原23个摘要槽，九张卡片各新增一个关键指标槽：重点区域温度、消防分区告警、周界告警、送风温度、集水井液位、直流母线电压、主变顶层油温、线路电流与二次时间同步状态，共32个独立命名槽。数值与状态分别使用类型化槽，不在浏览器推算聚合；继续满足单场景32点、2000图元与2MiB预算。状态显示“待绑定”、量测及计数显示“—”；摘要须显式绑定服务端权威来源，不生成实时事件列表或联动执行。额外附加状态需复用现有来源或替换槽，不能超过32个唯一点位。仅影响新生成的辅控套包，已保存画面不会自动改写。

内置 `createScreenTemplatePack` 输出普通场景 v1，套包只是生成多页可编辑画面的方式，不新增持久化实体或 HTTP 路由。生成内容使用现有图元、命名绑定槽和包内 `linkScreenId`；没有真实点位绑定或现场数值，也不创建消防、安防、告警、控制等业务。保存后可以修改布局、文字和画面跳转，再通过已有点位选择器配置实际绑定。

Scene v1 可选 `navigation: {placement: 'bottom', groupId}` 显式引用现有纯导航图形组，目标仍由组内 `linkScreenId` 保存。声明组仅允许无点位绑定或绑定槽的矩形与文字；每个目标有唯一非空文字标签，最多 32 个目标。辅控套包的八页导航均使用该声明，编辑画布保留原图元供调整；预览与运行使用共用 `SceneNavigation` 在画布外显示常驻底栏，画布滚动或缩放不会带走底栏，画布中隐藏同一组以避免重复显示。未声明的旧场景继续沿画布内跳转，不自动推断导航组。

新模板的静态说明位于摘要与导航之间。`scene-viewport.mjs` 在导航移到画布外时，只裁去导航以下没有实际内容的保留区；忽略无语义无边框的全画布背景矩形，保留旋转边界、外部质量提示和描边空间。旧画面或自定义画面在导航以下仍有内容时保持原高度，编辑器始终保留原坐标与完整画布。

简单矩形、圆角矩形、多边形及椭圆支持可选 `fillGradient`，仅包含纵向／横向／斜向与两种HEX6颜色，`fill`保留纯色回退。属性面板可配置渐变、恢复纯色或改为透明，复制、撤销和工程包继续使用场景JSON；宿主底栏也读取导航矩形的渐变。真实绑定的状态及质量颜色优先，渐变仅用于静态外观，不接受外部地址或脚本。字段与校验见 [场景与画面接口](../../../docs/interfaces/图形场景与画面接口.md)。

辅控套包预览通过常驻底栏切换预览页，省去重复的顶部分页导航，且不读取现场数据。正式运行导航只请求目标已发布画面，仍逐次鉴权；当前页点击不重载，加载中禁用跳转。普通画布内没有 `binding` 或 `statusBindings` 的纯导航图元点击即读取目标画面；带点位绑定的图元优先显示点值详情，通过侧栏“打开关联画面”跳转。

“添加整套草稿”分两遍逐页保存：先去掉画面跳转引用及导航声明创建全部画面，再补存包内跳转和原导航声明，避免引用尚未创建的目标或留下失效组。每次请求仍经当前授权、Origin/CSRF 和工程修订／画面双 CAS 核验；这是连续的单场景保存，不是多场景原子事务。任一步失败即停止，已保存的草稿保留；重新读取并核验各页与版本后，可手工补齐缺页或跳转。提交结果未知时不自动重试。

保存不发布，也不改变运行工作区当前已发布画面。正式生效继续通过工程检查与发布流程。本增量不增加真实数据库、真实设备或现场验收结论，既有验证边界继续适用；保存细节见 [模板套包接口说明](../../../docs/interfaces/图形场景与画面接口.md#内置画面模板套包2026-10-13-增量)。

## 编辑器交互优化（2026-10-13）

数字属性使用 `NumericField.jsx` 的本地输入草稿。空值、负号和小数中间态不修改场景；Enter／失焦校验并提交，Escape 恢复，错误显示在字段旁。位置、尺寸、量程、阈值、圆弧、顶点、网格和绑定／插槽精度共用此规则。快捷保存和组件弹窗先同步提交活动字段；非法输入阻止保存。开始画布拖动前提交字段并使用最新场景，避免第一次拖动丢失。

多选属性由 `commonSelectionValue` 计算共有值，不同值显示“多个值”。统一坐标、尺寸、文字和样式修改明确作用于选区；“整体平移”以偏移量保留各对象相对位置。不同绑定的详细映射不使用首对象覆盖其它对象，需单选配置；量程修改只改变对应端点。简单／复杂图元的既有保护保持生效。

`saved-history.mjs` 更新保存基线及双版本，保留本地撤销／重做时间线；服务端返回的场景校准产生独立历史记录。撤销后再次保存仍须经过当前授权与双 CAS，不能撤销已发布运行工程。

点位输入在授权工程目录按名称／ID 搜索，分页只返回可见点；请求使用独立取消与加载状态，不冻结画布。条件变化立即禁用旧结果，350ms 后检索；尚未读取时 Enter 或刷新开始查询。目录修订变化拒绝继续绑定。组件批量绑定只缓存各插槽已选的点，跨搜索保留选择，版本变化清空，不拉取完整工程点表。端点与字符集／授权边界见 [点目录接口](../../../docs/interfaces/图形场景与画面接口.md)。

设备组合状态默认按类型展示相关角色，已配置角色始终保留，“添加状态”可配置其它合法角色。属性页只显示绑定摘要，完整检索和映射位于绑定页。左右面板可独立收起及拖动／方向键调整宽度；标签页支持方向键、Home／End 和单一 Tab 入口。新建画面优先填写名称，自动 ID 在高级设置内；所有模板都有完整预览，内容独立滚动，底部操作始终可见。

## DWG 服务器转换（2026-10-16）

工程资料和 2.5D 弹窗均可选择 DWG（最多 2 MiB），需当前工程导入复合权限及部署启用的 ODA/bubblewrap 宿主。DWG 发送到本机 SCADA 转换服务，不发送至 ODA 云端；DXF/JSON 仍使用既有本地 Worker。原始工程 DWG 与转换出的底图同时保留各自含义，替换不重建设备/点身份。具体配置、预算、错误码和平台范围见 [DWG 转换](../../../contracts/project/engineering/v1/DWG转换.md)。上文“DWG 须先手工转换”为此次增量前的使用方式。
