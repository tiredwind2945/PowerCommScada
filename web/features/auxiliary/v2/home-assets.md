# 主页图标来源

七份 `../assets/home-*.png` 原字节复制自 powercommassets 的辅控原型所用设备图标。未修改原资源，图片仅作设备类别识别，不代表实时状态。

| 本项目文件 | powercommassets/icons/equipment 下原路径 |
| --- | --- |
| home-security.png | scada-inventory/electronic-fence/electronic-fence-512.png |
| home-environment.png | scada-inventory/environment-monitor-terminal/environment-monitor-terminal-512.png |
| home-lighting.png | scada-inventory/lighting-controller/lighting-controller-512.png |
| home-equipment.png | scada-common/water-pump/water-pump-512.png |
| home-fire.png | scada-common/fire-suppression-unit/fire-suppression-unit-512.png |
| home-monitoring.png | scada-common/multifunction-power-meter/multifunction-power-meter-512.png |
| home-inspection.png | scada-inventory/fixed-network-camera/fixed-network-camera-512.png |

布局参照 `prototypes/powercomm-scada/auxiliary-control-center/src/App.jsx` 的主页；主页不带入原型中的模拟实例、读数和事件；新增只读参考图见下节。使用范围继承原资源的元数据与内部使用限制，不推定新增的公开分发授权。

## 架构图与原理图

导航的两级结构及只读参考图依据 `powercommassets/prototypes/powercomm-scada/auxiliary-control-center/src/App.jsx`、`src/diagrams.jsx` 适配至 `home-diagrams.mjs`；图形以本项目原主题变量和原生SVG呈现。设备监控合并展示给排水、电源及其他设备的概念关系。图纸不读取或推断工程实际网络、端子、电缆、采控绑定与运行状态；不装配操作动作。界面以“参考示意”短标识及悬停说明区分，未复制原型的固定读数、演示站名或模拟控制。

## 2026-11-26 科技蓝主页

选定视觉为本轮第2方向的最终调淡版本：`docs/verification/evidence/home-tech-20261126/selected-reference.png`。用户明确去除左上角 PowerComm 字样。

- `home-tech-masthead.png`：1717×916，ImageGen 从选定稿生成的无文字标题底纹；自然比例居中裁显，标题、时钟和按钮均为真实 DOM。
- `station-overview-tech.png`：1536×1024 透明 PNG，ImageGen 生成的冷蓝站区概念示意；保留概念说明及真实工程区域入口，不能代表真实设备位置或运行状态。
- `home-tech-stage.png`：ImageGen 生成的空科技蓝网格背景，仅作背景装饰。
- 导航和操作图标使用现有 Phosphor 图标资源，不将整张设计稿作为页面背景，也未复制图中的固定读数。

范围仅为辅控主页；原分类图片继续用于分系统总览。原三个主题及公共工程、告警、日志等业务实现保留。

## 辅控位置图的固定陈设

育仁变 1F、2F 分别使用 `../assets/floors/1F.png` 和 `../assets/floors/2F.png`，尺寸均为 1816 × 866。ImageGen 以施工图对应的空楼层模型为底图，参照用户选定的控制楼交互原型添加固定陈设。正式 Web 自带无字底图，不访问原型服务，也不加载演示点表。

仅对匹配的育仁变图纸使用这两张底图。`floor-art-regions.mjs` 按房间成对维护图纸坐标范围与插图热区、标签位置。插图像素只参与点击与显示。B1 和 SF₆ 详图保留各自的独立底图与标定。两张旧版内置 SVG 按原墙线和房间名称划分。其他图纸可识别的矩形房间按类型使用 `../assets/interiors/` 中的固定陈设，无适用素材时不添加设备。

底图和房间内的桌椅、机柜、电脑等陈设固定。房间只叠加名称和告警设备数，点击房间可在右侧查看当前有权访问的设备和状态。

B1、1F、1F·SF₆ 和 2F 按控制楼样稿统一使用浅灰设备区、浅暖色楼梯间和走廊。配色限定在示意底图内，暖色范围由 `floor-art-regions.mjs` 按插图坐标指定。各层共用房名和告警样式，按插图房间宽度调整字号和告警位置。

`../assets/floors/cables.png` 和 `../assets/floors/detail.png` 是根据育仁变施工图修订的固定陈设示意图。B1 用楼梯下方的两处格栅表示集水坑。SF₆ 专项图右上为 2 号楼梯间，厅内的简化陈设不代表监测设备数。图中区域和工程坐标分别维护在 `floor-art-regions.mjs` 和 `floor-relief.mjs`，授权设备的跨图显示由 `sf6-reference.mjs` 处理。
